#include <windows.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <string_view>

#include "detection.h"
#include "presence.h"

namespace {
using Tick = void(__thiscall*)(void*);
std::array<Tick, std::tuple_size_v<decltype(GameProfile::slots)>> originals;
const GameProfile* activeProfile;
std::atomic<unsigned> current;
std::atomic<unsigned> earned, remaining{1010000};
const std::byte* gameImage;
HMODULE self;
PlayerPresence playerPresence;
bool guestSession;
unsigned previousProfileScene = ~0u;
ULONGLONG nextProfileSample;

std::string_view playerName(const std::byte* field) {
    const auto size = *reinterpret_cast<const unsigned*>(field + 16);
    const auto capacity = *reinterpret_cast<const unsigned*>(field + 20);
    if (!size || size > 96 || size > capacity) return {};
    const auto* name = capacity < 16
                           ? reinterpret_cast<const char*>(field)
                           : *reinterpret_cast<const char* const*>(field);
    return name ? std::string_view(name, size) : std::string_view{};
}

void capturePlayer(unsigned scene, const std::byte* object) {
    if (!playerPresence.enabled || scene == 4) return;
    const auto& p = *activeProfile;
    std::string line;
    bool enteredGuest = false;
    if (scene == 2) {
        const auto state =
            *reinterpret_cast<const unsigned*>(object + p.stateOffset);
        enteredGuest = !guestSession && state >= p.firstGuestState &&
                       state <= p.lastGuestState;
        guestSession |= enteredGuest;
    }
    const auto now = GetTickCount64();
    if (!enteredGuest && scene == previousProfileScene &&
        now < nextProfileSample)
        return;
    previousProfileScene = scene;
    nextProfileSample = now + 500;
    if (scene == 1) {
        guestSession = false;
    } else if (scene != 2 && scene != 12) {
        // Entry can still contain placeholder or previous-session account data.
        if (guestSession) {
            line = "Playing as Guest";
        } else {
            const auto* manager = *reinterpret_cast<const std::byte* const*>(
                gameImage + p.scoreManager);
            const auto* player =
                manager ? *reinterpret_cast<const std::byte* const*>(
                              manager + p.scorePlayer)
                        : nullptr;
            if (player) {
                auto name = playerName(player + p.alternateName);
                if (name.empty()) name = playerName(player + p.playerName);
                const auto level =
                    *reinterpret_cast<const unsigned*>(player + p.playerLevel);
                const auto rating =
                    *reinterpret_cast<const unsigned*>(player + p.playerRating);
                const auto fraction = rating % 100;
                if (name == "GUEST")
                    line = "Playing as Guest";
                else if (!name.empty()) {
                    line = name;
                    if (rating <= 99999)
                        line += " - " + std::to_string(rating / 100) +
                                (fraction < 10 ? ".0" : ".") +
                                std::to_string(fraction);
                    if (level) line += " - Lv. " + std::to_string(level);
                }
            }
        }
    }
    std::lock_guard lock(playerPresence.mutex);
    playerPresence.line = std::move(line);
}

unsigned chartId(const std::byte* object) {
    // MSVC x86 string copied by the chart loader at VA 0xdf27fd.
    const auto* field = object + activeProfile->chartOffset;
    const auto size = *reinterpret_cast<const unsigned*>(field + 16);
    const auto capacity = *reinterpret_cast<const unsigned*>(field + 20);
    if (size < 4 || size > 1024 || size > capacity) return 0;
    const auto* path = capacity < 16
                           ? reinterpret_cast<const char*>(field)
                           : *reinterpret_cast<const char* const*>(field);
    if (!path) return 0;
    unsigned start = size;
    while (start && path[start - 1] != '/' && path[start - 1] != '\\') --start;
    unsigned id = 0;
    auto end = start;
    while (end < size && path[end] >= '0' && path[end] <= '9' &&
           end - start < 6)
        id = id * 10 + (path[end++] - '0');
    if (end == start || end >= size || path[end] != '_') return 0;
    unsigned chart = 0;
    if (size - end >= 3 && path[end + 1] == '0' && path[end + 2] >= '0' &&
        path[end + 2] <= '5')
        chart = path[end + 2] - '0' + 1;
    return (id << 3) | chart;
}

template <unsigned Index>
void __fastcall tick(void* object, void*) {
    const auto* bytes = static_cast<const std::byte*>(object);
    unsigned scene = Index + 1, song = 0;
    if constexpr (Index >= 5) scene = Index + 5;
    if constexpr (Index == 1) {
        const auto entry = *reinterpret_cast<const unsigned*>(
            bytes + activeProfile->stateOffset);
        if (entry == activeProfile->loginChallengeState)
            scene = 8;
        else if (entry == activeProfile->loginBonusState)
            scene = 9;
    }
    if constexpr (Index == 3) {
        if (*reinterpret_cast<const unsigned*>(bytes +
                                               activeProfile->stateOffset) ==
            activeProfile->playingState) {
            song = chartId(bytes);
            // Match the HUD's earned score and maximum minus lost score.
            const auto* manager = *reinterpret_cast<const std::byte* const*>(
                gameImage + activeProfile->scoreManager);
            const auto* player =
                manager ? *reinterpret_cast<const std::byte* const*>(
                              manager + activeProfile->scorePlayer)
                        : nullptr;
            if (player) {
                const auto* score = player + activeProfile->scoreData;
                const auto value = *reinterpret_cast<const unsigned*>(
                    score + activeProfile->earnedScore);
                const auto lost = *reinterpret_cast<const unsigned*>(
                    score + activeProfile->lostScore);
                earned.store(value > 1010000 ? 1010000 : value,
                             std::memory_order_relaxed);
                remaining.store(lost > 1010000 ? 0 : 1010000 - lost,
                                std::memory_order_relaxed);
            }
        } else
            scene = 6;
    }
    capturePlayer(scene, bytes);
    current.store((song << 8) | scene, std::memory_order_relaxed);
    originals[Index](object);
}

bool install(std::byte* image, const GameProfile& profile) {
    const auto& slots = profile.slots;
    for (unsigned i = 0; i < std::size(slots); ++i) {
        auto* entry = reinterpret_cast<Tick*>(image + slots[i].table);
        originals[i] = *entry;
    }
    unsigned first = slots.front().table, last = first;
    for (const auto& slot : slots) {
        if (slot.table < first) first = slot.table;
        if (slot.table > last) last = slot.table;
    }
    auto* start = image + first;
    const auto size = last - first + sizeof(Tick);
    DWORD old;
    if (!VirtualProtect(start, size, PAGE_READWRITE, &old)) return false;
    void* hooks[] = {
        reinterpret_cast<void*>(tick<0>), reinterpret_cast<void*>(tick<1>),
        reinterpret_cast<void*>(tick<2>), reinterpret_cast<void*>(tick<3>),
        reinterpret_cast<void*>(tick<4>), reinterpret_cast<void*>(tick<5>),
        reinterpret_cast<void*>(tick<6>), reinterpret_cast<void*>(tick<7>)};
    activeProfile = &profile;
    gameImage = image;
    for (unsigned i = 0; i < std::size(slots); ++i)
        InterlockedExchangePointer(
            reinterpret_cast<void**>(image + slots[i].table), hooks[i]);
    VirtualProtect(start, size, old, &old);
    return true;
}

DWORD WINAPI run(void*) {
    OutputDebugStringA("[chusandrpc] Worker started.\n");
    HMODULE pinned;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&run), &pinned))
        return 0;
    auto* image = reinterpret_cast<std::byte*>(GetModuleHandleW(nullptr));
    const auto* profile = detectGame(image);
    wchar_t ini[32768];
    const auto length =
        GetModuleFileNameW(self, ini, static_cast<DWORD>(std::size(ini)));
    if (length && length < std::size(ini)) {
        const auto settings =
            std::filesystem::path(ini).parent_path() / L"chusandrpc.ini";
        playerPresence.enabled =
            GetPrivateProfileIntW(L"discord", L"show_player_profile", 1,
                                  settings.c_str()) != 0;
    }
    const auto installed = profile && install(image, *profile);
    if (installed) {
        OutputDebugStringA("[chusandrpc] Scene hooks installed.\n");
    } else {
        OutputDebugStringA(
            profile ? "[chusandrpc] Failed to install scene hooks.\n"
                    : "[chusandrpc] Unsupported chusanApp.exe build; "
                      "no scene hooks installed.\n");
    }
    runPresence(self, current, earned, remaining, profile, installed,
                playerPresence);
    return 0;
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = module;
        if (const auto thread =
                CreateThread(nullptr, 0, run, nullptr, 0, nullptr))
            CloseHandle(thread);
        else
            OutputDebugStringA("[chusandrpc] Could not start worker thread.\n");
    }
    return TRUE;
}
