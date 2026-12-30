#include "presence.h"

#include <picojson.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <xmllite.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <future>
#include <string>
#include <string_view>
#include <vector>

#include "artwork.h"
#include "detection.h"

namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

fs::path moduleDir(HMODULE module) {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(module, path.data(),
                                   static_cast<DWORD>(path.size())));
    return fs::path(path).parent_path();
}

std::wstring setting(const fs::path& file, const wchar_t* section,
                     const wchar_t* name) {
    std::array<wchar_t, 32768> value;
    auto size = GetPrivateProfileStringW(section, name, L"", value.data(),
                                         static_cast<DWORD>(value.size()),
                                         file.c_str());
    return {value.data(), size};
}

std::string utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const auto n = static_cast<int>(text.size());
    const auto size = WideCharToMultiByte(CP_UTF8, 0, text.data(), n, nullptr,
                                          0, nullptr, nullptr);
    std::string result(size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), n, result.data(), size,
                        nullptr, nullptr);
    return result;
}

std::string json(std::string_view text) {
    std::string out = "\"";
    for (const unsigned char ch : text) {
        if (ch == '"' || ch == '\\') {
            out += '\\';
            out += static_cast<char>(ch);
        } else if (ch < 32) {
            constexpr char hex[] = "0123456789abcdef";
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else
            out += static_cast<char>(ch);
    }
    return out + '"';
}

void truncateLabel(std::string& value) {
    if (value.size() > 128) {
        size_t end = 128;
        while ((static_cast<unsigned char>(value[end]) & 0xc0) == 0x80) --end;
        value.resize(end);
    }
}

std::wstring padded(unsigned id) {
    auto name = std::to_wstring(id);
    if (name.size() < 4) name.insert(0, 4 - name.size(), L'0');
    return name;
}

std::string resolveJacket(std::wstring_view pattern, unsigned id) {
    std::wstring resolved;
    while (!pattern.empty()) {
        if (pattern.starts_with(L"{song_id}")) {
            resolved += std::to_wstring(id);
            pattern.remove_prefix(9);
        } else {
            resolved += pattern.front();
            pattern.remove_prefix(1);
        }
    }
    return utf8(resolved);
}

std::wstring songField(const fs::path& file, std::wstring_view section,
                       std::wstring_view field, unsigned chart = 0) {
    ComPtr<IStream> stream;
    ComPtr<IXmlReader> xml;
    if (FAILED(SHCreateStreamOnFileEx(file.c_str(),
                                      STGM_READ | STGM_SHARE_DENY_NONE, 0,
                                      FALSE, nullptr, stream.GetAddressOf())) ||
        FAILED(CreateXmlReader(__uuidof(IXmlReader),
                               reinterpret_cast<void**>(xml.GetAddressOf()),
                               nullptr)) ||
        FAILED(xml->SetInput(stream.Get())))
        return {};
    XmlNodeType type;
    bool name = false;
    const auto targetDepth = chart ? 3u : 2u;
    while (xml->Read(&type) == S_OK) {
        UINT depth;
        if (FAILED(xml->GetDepth(&depth))) break;
        if (type == XmlNodeType_Element &&
            (depth == 1 || (name && (depth == targetDepth ||
                                     (targetDepth == 3 && depth == 2))))) {
            const wchar_t* element;
            if (FAILED(xml->GetLocalName(&element, nullptr))) break;
            if (depth == 1)
                name = std::wstring_view(element) == section;
            else if (targetDepth == 3 && depth == 2) {
                if (std::wstring_view(element) == L"MusicFumenData") {
                    if (!chart) return {};
                    --chart;
                }
            } else if (!chart && std::wstring_view(element) == field) {
                if (xml->IsEmptyElement()) return {};
                std::wstring result;
                while (xml->Read(&type) == S_OK) {
                    if (type == XmlNodeType_EndElement) return result;
                    if (type == XmlNodeType_Text || type == XmlNodeType_CDATA) {
                        const wchar_t* text;
                        UINT size;
                        if (FAILED(xml->GetValue(&text, &size))) break;
                        result.append(text, size);
                    }
                }
                break;
            }
        }
    }
    return {};
}

std::vector<fs::path> catalogRoots(const fs::path& bin) {
    std::vector<fs::path> roots;
    const auto add = [&roots](const fs::path& path) {
        std::error_code error;
        std::vector<fs::path> packs;
        for (fs::directory_iterator it(path, error), end; !error && it != end;
             it.increment(error)) {
            std::error_code existsError;
            if (fs::is_directory(it->path() / L"music", existsError))
                packs.push_back(it->path());
        }
        std::sort(packs.rbegin(), packs.rend());
        roots.insert(roots.end(), packs.begin(), packs.end());
        if (fs::is_directory(path / L"music", error)) roots.push_back(path);
    };
    const auto option = setting(bin / L"segatools.ini", L"vfs", L"option");
    if (!option.empty()) add(bin / option);
    add(bin / L"data");
    add(bin.parent_path() / L"data");
    return roots;
}

struct Pipe {
    HANDLE handle = INVALID_HANDLE_VALUE;
    bool ready = false, activityAccepted = false;
    ULONGLONG deadline = 0;
    ~Pipe() { close(); }
    void close() {
        if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
        ready = activityAccepted = false;
    }
    bool write(unsigned op, std::string_view text) {
        std::string frame(8, '\0');
        const auto length = static_cast<unsigned>(text.size());
        memcpy(frame.data(), &op, 4);
        memcpy(frame.data() + 4, &length, 4);
        frame += text;
        DWORD written;
        return WriteFile(handle, frame.data(), static_cast<DWORD>(frame.size()),
                         &written, nullptr) &&
               written == frame.size();
    }
    bool connect(std::string_view client) {
        for (unsigned i = 0; i < 10; ++i) {
            const auto path = L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i);
            handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                 nullptr, OPEN_EXISTING, 0, nullptr);
            if (handle != INVALID_HANDLE_VALUE) {
                if (write(0, "{\"v\":1,\"client_id\":" + json(client) + "}")) {
                    deadline = GetTickCount64() + 5000;
                    return true;
                }
                close();
            }
        }
        return false;
    }
    bool receive() {
        for (;;) {
            unsigned header[2];
            DWORD peeked, available;
            if (!PeekNamedPipe(handle, header, sizeof header, &peeked,
                               &available, nullptr))
                return false;
            if (peeked < sizeof header)
                return ready || GetTickCount64() < deadline;
            if (header[1] > 1024 * 1024) return false;
            if (available < sizeof header + header[1])
                return ready || GetTickCount64() < deadline;
            DWORD got;
            if (!ReadFile(handle, header, sizeof header, &got, nullptr) ||
                got != sizeof header)
                return false;
            std::string payload(header[1], '\0');
            if (header[1] &&
                (!ReadFile(handle, payload.data(), header[1], &got, nullptr) ||
                 got != header[1]))
                return false;
            if (header[0] == 3 && !write(4, payload)) return false;
            if (header[0] == 2) {
                OutputDebugStringA(
                    ("[chusandrpc] Discord closed IPC: " + payload + "\n")
                        .c_str());
                return false;
            }
            if (header[0] == 1) {
                picojson::value response;
                if (!picojson::parse(response, payload).empty() ||
                    !response.is<picojson::object>())
                    continue;
                const auto& event = response.get("evt");
                if (event == picojson::value("READY")) {
                    ready = true;
                    OutputDebugStringA("[chusandrpc] Discord IPC ready.\n");
                } else if (event == picojson::value("ERROR")) {
                    OutputDebugStringA(("[chusandrpc] Discord rejected RPC: " +
                                        response.get("data").serialize() + "\n")
                                           .c_str());
                } else if (!activityAccepted &&
                           response.get("cmd") ==
                               picojson::value("SET_ACTIVITY")) {
                    activityAccepted = true;
                    OutputDebugStringA(
                        "[chusandrpc] Discord accepted activity.\n");
                }
            }
        }
    }
};

struct Song {
    std::string title, difficulty;
    fs::path jacket;
};

Song loadSong(const std::vector<fs::path>& roots, unsigned id, unsigned chart) {
    const auto key = padded(id);
    for (const auto& root : roots) {
        const auto directory = root / L"music" / (L"music" + key);
        const auto file = directory / L"Music.xml";
        const auto title = songField(file, L"name", L"str");
        if (title.empty()) continue;
        auto jacket = songField(file, L"jaketFile", L"path");
        fs::path leaf(jacket);
        if (leaf != leaf.filename() || leaf == L"." || leaf == L".." ||
            _wcsicmp(leaf.extension().c_str(), L".dds") != 0)
            leaf.clear();
        std::string difficulty;
        constexpr std::string_view difficulties[] = {
            "BASIC", "ADVANCED", "EXPERT", "MASTER", "ULTIMA", "WORLD'S END"};
        if (chart && chart <= std::size(difficulties)) {
            const auto level = songField(file, L"fumens", L"level", chart);
            const auto decimal =
                songField(file, L"fumens", L"levelDecimal", chart);
            if (!level.empty()) {
                difficulty.append(difficulties[chart - 1])
                    .append(" ")
                    .append(utf8(level));
                if (wcstol(decimal.c_str(), nullptr, 10) >= 50)
                    difficulty += '+';
            }
        }
        return {utf8(title), std::move(difficulty),
                leaf.empty() ? fs::path{} : directory / leaf};
    }
    return {"#" + std::to_string(id), {}, {}};
}

std::string activity(unsigned snapshot, const Song& song, unsigned score,
                     std::string_view version, std::string_view icon,
                     std::string_view jacket, unsigned nonce,
                     std::time_t started, std::string_view player) {
    constexpr std::string_view scenes[] = {
        "Starting up",      "Title screen",    "Entry",
        "Selecting a song", "Playing",         "Results",
        "Preparing a song", "In game",         "Login Challenge",
        "Login Bonus",      "Selecting a map", "Selecting a ticket",
        "Service Mode"};
    const auto scene = snapshot & 255;
    std::string details(scenes[scene]);
    std::string state;
    if (scene == 4) {
        if (!song.title.empty()) details.append(" - ").append(song.title);
        auto points = std::to_string(score);
        for (int i = static_cast<int>(points.size()) - 3; i > 0; i -= 3)
            points.insert(static_cast<size_t>(i), 1, ',');
        state =
            song.difficulty.empty() ? points : song.difficulty + " - " + points;
    } else if (!player.empty()) {
        state = std::move(details);
        details = player;
    }
    auto assets =
        ",\"assets\":{\"large_image\":" + json(jacket.empty() ? icon : jacket);
    if (!jacket.empty()) assets += ",\"small_image\":" + json(icon);
    if (!player.empty() && scene != 0 && scene != 1 && scene != 2) {
        std::string tooltip(player);
        truncateLabel(tooltip);
        assets += jacket.empty() ? ",\"large_text\":" : ",\"small_text\":";
        assets += json(tooltip);
    }
    assets += '}';
    truncateLabel(details);
    if (!state.empty()) state = ",\"state\":" + json(state);
    return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" +
           std::to_string(GetCurrentProcessId()) +
           ",\"activity\":{\"name\":" + json(version) +
           ",\"details\":" + json(details) +
           ",\"timestamps\":{\"start\":" + std::to_string(started) + "}" +
           state + assets + "}},\"nonce\":\"" + std::to_string(nonce) + "\"}";
}
}  // namespace

void runPresence(HMODULE module, const std::atomic<unsigned>& current,
                 const std::atomic<unsigned>& earned,
                 const std::atomic<unsigned>& remaining,
                 const GameProfile* profile, bool installed,
                 PlayerPresence& player) {
    FILETIME created, exited, kernel, user;
    const auto started =
        GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)
            ? static_cast<std::time_t>(
                  ((static_cast<ULONGLONG>(created.dwHighDateTime) << 32) |
                   created.dwLowDateTime) /
                      10000000 -
                  11644473600ULL)
            : std::time(nullptr);
    const auto directory = moduleDir(module);
    const auto ini = directory / L"chusandrpc.ini";
    auto client = utf8(setting(ini, L"discord", L"client_id"));
    if (client.empty()) client = "1587835255581311008";
    if (client.find_first_not_of("0123456789") != std::string::npos) {
        OutputDebugStringA(
            "[chusandrpc] Set [discord] client_id in chusandrpc.ini beside the "
            "DLL.\n");
        return;
    }
    const auto bin = moduleDir(nullptr);
    const auto roots = catalogRoots(bin);
    auto overrideVersion = utf8(setting(ini, L"game", L"version"));
    truncateLabel(overrideVersion);
    const auto version = overrideVersion.empty()
                             ? (profile ? profile->version : "CHUNITHM")
                             : overrideVersion;
    const auto icon = profile ? profile->icon : "chu0";
    const auto jacketMode =
        GetPrivateProfileIntW(L"discord", L"jacket_mode", 2, ini.c_str());
    std::wstring jacketTemplate;
    if (jacketMode == 2) {
        jacketTemplate = setting(ini, L"discord", L"jacket_url");
        if (jacketTemplate.empty())
            jacketTemplate =
                L"https://assets2.lxns.net/chunithm/jacket/{song_id}.png";
    }
    const auto& scoreCounter =
        setting(ini, L"discord", L"score_mode") == L"+" ? earned : remaining;
    const bool upload = jacketMode == 1;
    const auto cache = directory / L".chusandrpc";
    Pipe pipe;
    unsigned last = ~0u, nonce = 0, chartKey = 0, pendingId = 0;
    unsigned lastScore = 0;
    std::string lastPlayer;
    ULONGLONG nextScoreUpdate = 0;
    Song song;
    std::string jacket;
    std::future<std::string> pending;
    bool requested = false, reportedUnavailable = false;
    for (;;) {
        if (pipe.handle == INVALID_HANDLE_VALUE) {
            if (!pipe.connect(client)) {
                if (!reportedUnavailable) {
                    OutputDebugStringA(
                        "[chusandrpc] Discord IPC unavailable; retrying.\n");
                    reportedUnavailable = true;
                }
                Sleep(3000);
                continue;
            }
            last = ~0u;
        }
        const auto state = current.load(std::memory_order_relaxed);
        const auto key = state >> 8;
        const auto id = key >> 3;
        if (key != chartKey) {
            chartKey = key;
            song = id ? loadSong(roots, id, key & 7) : Song{};
            requested = false;
            jacket.clear();
            if (id && jacketMode == 2)
                jacket = resolveJacket(jacketTemplate, id);
            if (upload && id && song.jacket.empty())
                OutputDebugStringA(("[chusandrpc] No catalog jacket for song " +
                                    std::to_string(id) + "\n")
                                       .c_str());
        }
        bool artworkChanged = false;
        if (pending.valid() && pending.wait_for(std::chrono::seconds(0)) ==
                                   std::future_status::ready) {
            auto url = pending.get();
            if (pendingId == id) {
                requested = true;
                artworkChanged = !url.empty();
                jacket = std::move(url);
            }
        }
        if (upload && !requested && !pending.valid() && !song.jacket.empty()) {
            requested = true;
            pendingId = id;
            pending = std::async(std::launch::async, artworkUrl, cache, id,
                                 song.jacket);
        }
        std::string playerLine;
        if (player.enabled) {
            std::lock_guard lock(player.mutex);
            playerLine = player.line;
        }
        const auto score = scoreCounter.load(std::memory_order_relaxed);
        const auto now = GetTickCount64();
        const bool update = state != last || artworkChanged ||
                            playerLine != lastPlayer ||
                            ((state & 255) == 4 && score != lastScore &&
                             now >= nextScoreUpdate);
        if (!pipe.receive() ||
            (pipe.ready && update &&
             !pipe.write(
                 1, activity(installed ? state : 7, song, score, version, icon,
                             jacket, ++nonce, started, playerLine)))) {
            if (!pipe.ready)
                OutputDebugStringA(
                    "[chusandrpc] Discord IPC handshake failed.\n");
            pipe.close();
            Sleep(3000);
            continue;
        }
        if (pipe.ready && update) {
            last = state;
            lastScore = score;
            lastPlayer = std::move(playerLine);
            nextScoreUpdate = now + 5000;
        }
        Sleep(500);
    }
}
