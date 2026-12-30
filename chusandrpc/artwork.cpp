#include "artwork.h"

#include <DirectXTex.h>
#include <picojson.h>
#include <wincodec.h>
#include <windows.h>
#include <winhttp.h>

#include <ctime>
#include <fstream>
#include <string_view>

namespace {
namespace fs = std::filesystem;
using picojson::object;
using picojson::value;

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() {
        if (value) WinHttpCloseHandle(value);
    }
    operator HINTERNET() const { return value; }
};

bool validUrl(std::string_view url) {
    constexpr std::string_view prefix = "https://litter.catbox.moe/";
    if (!url.starts_with(prefix) || url.size() >= 256) return false;
    const auto filename = url.substr(prefix.size());
    return filename.size() > 4 && filename.ends_with(".png") &&
           filename.find_first_not_of(
               "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-"
               "_.") == filename.npos;
}

std::string cachedUrl(const fs::path& file, std::string_view revision,
                      std::time_t now) {
    std::ifstream input(file, std::ios::binary);
    char bytes[2048];
    input.read(bytes, sizeof bytes);
    value entry;
    if (!input.eof() ||
        !picojson::parse(
             entry, std::string(bytes, static_cast<size_t>(input.gcount())))
             .empty() ||
        !entry.is<object>())
        return {};
    const auto& url = entry.get("url");
    const auto& expires = entry.get("expires_at");
    const auto& savedRevision = entry.get("revision");
    if (url.is<std::string>() && validUrl(url.get<std::string>()) &&
        expires.is<double>() &&
        expires.get<double>() > static_cast<double>(now) &&
        savedRevision.is<std::string>() &&
        savedRevision.get<std::string>() == revision)
        return url.get<std::string>();
    return {};
}

bool encodeJacket(const fs::path& jacket, DirectX::Blob& png) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(com)) return false;
    struct ComScope {
        ~ComScope() { CoUninitialize(); }
    } scope;
    DirectX::TexMetadata metadata;
    if (FAILED(DirectX::GetMetadataFromDDSFile(
            jacket.c_str(), DirectX::DDS_FLAGS_NONE, metadata)) ||
        metadata.dimension != DirectX::TEX_DIMENSION_TEXTURE2D ||
        metadata.IsCubemap() || metadata.arraySize != 1 ||
        metadata.width > 2048 || metadata.height > 2048)
        return false;
    DirectX::ScratchImage source, converted;
    if (FAILED(DirectX::LoadFromDDSFile(jacket.c_str(), DirectX::DDS_FLAGS_NONE,
                                        nullptr, source)))
        return false;
    auto* image = source.GetImage(0, 0, 0);
    if (DirectX::IsCompressed(image->format)) {
        if (FAILED(DirectX::Decompress(*image, DXGI_FORMAT_R8G8B8A8_UNORM,
                                       converted)))
            return false;
        image = converted.GetImage(0, 0, 0);
    }
    return SUCCEEDED(DirectX::SaveToWICMemory(*image, DirectX::WIC_FLAGS_NONE,
                                              GUID_ContainerFormatPng, png));
}

std::string upload(const DirectX::Blob& png) {
    constexpr auto boundary =
        "chusandrpc-jacket-7955bcb7c2fe46f597bb9eaa7ec97700";
    const auto part = std::string("--") + boundary + "\r\n";
    std::string body =
        part +
        "Content-Disposition: form-data; "
        "name=\"reqtype\"\r\n\r\nfileupload\r\n" +
        part + "Content-Disposition: form-data; name=\"time\"\r\n\r\n72h\r\n" +
        part +
        "Content-Disposition: form-data; name=\"fileToUpload\"; "
        "filename=\"jacket.png\"\r\n"
        "Content-Type: image/png\r\n\r\n";
    body.append(reinterpret_cast<const char*>(png.GetBufferPointer()),
                png.GetBufferSize());
    body += std::string("\r\n--") + boundary + "--\r\n";
    const std::string_view asciiBoundary(boundary);
    const std::wstring headers =
        L"Content-Type: multipart/form-data; boundary=" +
        std::wstring(asciiBoundary.begin(), asciiBoundary.end());
    const HttpHandle session{
        WinHttpOpen(L"chusandrpc/0.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session) return {};
    WinHttpSetTimeouts(session, 5000, 5000, 8000, 8000);
    const HttpHandle connection{WinHttpConnect(session, L"litterbox.catbox.moe",
                                               INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection) return {};
    const HttpHandle request{WinHttpOpenRequest(
        connection, L"POST", L"/resources/internals/api.php", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)};
    if (!request) return {};
    DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &redirect,
                          sizeof redirect))
        return {};
    const auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request, headers.c_str(),
                            static_cast<DWORD>(headers.size()), body.data(),
                            size, size, 0) ||
        !WinHttpReceiveResponse(request, nullptr))
        return {};
    DWORD status, statusSize = sizeof status;
    if (!WinHttpQueryHeaders(
            request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
            WINHTTP_NO_HEADER_INDEX))
        return {};
    if (status != 200) {
        OutputDebugStringA(("[chusandrpc] Litterbox upload returned HTTP " +
                            std::to_string(status) + "\n")
                               .c_str());
        return {};
    }
    std::string response;
    char buf[4096];
    for (;;) {
        DWORD sizeRead;
        if (!WinHttpReadData(request, buf, sizeof buf, &sizeRead)) return {};
        if (!sizeRead) break;
        if (response.size() + sizeRead > 1024) return {};
        response.append(buf, sizeRead);
    }
    const auto first = response.find_first_not_of(" \r\n\t");
    if (first == response.npos) return {};
    const auto last = response.find_last_not_of(" \r\n\t");
    const auto url = std::string_view(response).substr(first, last - first + 1);
    return validUrl(url) ? std::string(url) : std::string{};
}
}  // namespace

std::string artworkUrl(const fs::path& cache, unsigned song,
                       const fs::path& jacket) {
    if (jacket.empty()) return {};
    std::error_code error;
    const auto changed = fs::last_write_time(jacket, error);
    if (error) return {};
    const auto size = fs::file_size(jacket, error);
    if (error || size > 32 * 1024 * 1024) return {};
    const auto revision = std::to_string(std::hash<fs::path>{}(jacket)) + ":" +
                          std::to_string(changed.time_since_epoch().count()) +
                          ":" + std::to_string(size);
    const auto file = cache / (std::to_wstring(song) + L".json");
    const auto now = std::time(nullptr);
    if (auto url = cachedUrl(file, revision, now); !url.empty()) return url;
    DirectX::Blob png;
    if (!encodeJacket(jacket, png)) {
        OutputDebugStringA(("[chusandrpc] Could not decode jacket for song " +
                            std::to_string(song) + "\n")
                               .c_str());
        return {};
    }
    auto url = upload(png);
    if (url.empty()) {
        OutputDebugStringA(("[chusandrpc] No Litterbox URL for song " +
                            std::to_string(song) + "\n")
                               .c_str());
        return {};
    }

    fs::create_directories(cache, error);
    if (!error) {
        // Refresh five minutes before the requested Litterbox retention ends.
        const value entry(
            object{{"url", value(url)},
                   {"revision", value(revision)},
                   {"expires_at",
                    value(static_cast<double>(now + (72 * 60 - 5) * 60))}});
        auto temporary = file;
        temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        output << entry.serialize();
        output.close();
        if (!output || !MoveFileExW(temporary.c_str(), file.c_str(),
                                    MOVEFILE_REPLACE_EXISTING))
            fs::remove(temporary, error);
    }
    return url;
}
