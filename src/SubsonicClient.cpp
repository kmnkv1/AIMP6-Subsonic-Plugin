#include "SubsonicClient.h"

#include "i18n.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <utility>

#include <windows.h>
#include <winhttp.h>

#include "Diagnostics.h"
#include "Url.h"
#include "Version.h"

using L10n::Tr;

namespace {

// A home server that is switched off or out of reach must not stall anything
// for long: fail the connect quickly and skip the network for a while after.
constexpr int kResolveTimeoutMs = 4000;
constexpr int kConnectTimeoutMs = 4000;
constexpr int kSendTimeoutMs = 15000;
constexpr int kReceiveTimeoutMs = 30000;
constexpr unsigned long long kOfflineBackoffMs = 15000;

bool IsConnectFailure(DWORD error) {
    return error == ERROR_WINHTTP_CANNOT_CONNECT ||
        error == ERROR_WINHTTP_NAME_NOT_RESOLVED ||
        error == ERROR_WINHTTP_TIMEOUT ||
        error == ERROR_WINHTTP_CONNECTION_ERROR;
}

} // namespace

SubsonicClient::SubsonicClient(SubsonicConfig config)
    : config_(std::move(config)) {
    // The salt is public by design; deriving it from the account keeps URLs stable.
    const std::wstring salt = Md5Hex(L"aimp-subsonic|" + config_.serverUrl + L"|" + config_.username).substr(0, 16);
    authQuery_ = L"u=" + UrlEncode(config_.username) +
        L"&t=" + Md5Hex(config_.password + salt) +
        L"&s=" + salt +
        L"&v=1.16.1&c=aimp-subsonic&f=json";

    session_ = WinHttpOpen(AIMP_SUBSONIC_USER_AGENT, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session_) {
        WinHttpSetTimeouts(session_, kResolveTimeoutMs, kConnectTimeoutMs, kSendTimeoutMs, kReceiveTimeoutMs);
    }
}

SubsonicClient::~SubsonicClient() {
    Abort();
    if (session_) {
        WinHttpCloseHandle(session_);
    }
}

void SubsonicClient::Abort() {
    aborted_ = true;
    std::vector<void*> requests;
    {
        std::lock_guard lock(requestsMutex_);
        requests.swap(activeRequests_);
    }
    // Closing a request handle makes the blocked WinHTTP call in the other thread return.
    for (void* request : requests) {
        WinHttpCloseHandle(request);
    }
}

SubsonicClient::Response SubsonicClient::Get(const std::wstring& url, const std::filesystem::path* saveTo) const {
    Response response;
    if (aborted_ || !session_) {
        response.error = L"Client is shut down.";
        return response;
    }
    if (GetTickCount64() < offlineUntil_.load()) {
        response.error = Tr(L"The server cannot be reached.", L"Сервер недоступен.", L"无法连接到服务器。");
        return response;
    }
    LogInfo(L"HTTP GET: " + RedactSensitiveUrl(url));

    URL_COMPONENTS components{};
    components.dwStructSize = sizeof(components);
    components.dwHostNameLength = static_cast<DWORD>(-1);
    components.dwUrlPathLength = static_cast<DWORD>(-1);
    components.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components)) {
        response.error = L"Cannot parse the server URL.";
        return response;
    }
    const std::wstring host(components.lpszHostName, components.dwHostNameLength);
    std::wstring path(components.lpszUrlPath, components.dwUrlPathLength);
    path.append(components.lpszExtraInfo, components.dwExtraInfoLength);
    const bool https = components.nScheme == INTERNET_SCHEME_HTTPS;

    HINTERNET connect = WinHttpConnect(session_, host.c_str(), components.nPort, 0);
    HINTERNET request = connect
        ? WinHttpOpenRequest(connect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
            WINHTTP_DEFAULT_ACCEPT_TYPES, https ? WINHTTP_FLAG_SECURE : 0)
        : nullptr;
    if (request) {
        if (https && config_.ignoreTlsCertificateErrors) {
            DWORD flags = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
                SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_WRONG_USAGE;
            WinHttpSetOption(request, WINHTTP_OPTION_SECURITY_FLAGS, &flags, sizeof(flags));
        }
        std::lock_guard lock(requestsMutex_);
        activeRequests_.push_back(request);
    }

    std::ofstream file;
    if (!request) {
        response.error = FormatLastWindowsError(L"WinHTTP could not create the request");
    } else if (!WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        const DWORD error = GetLastError();
        if (IsConnectFailure(error)) {
            offlineUntil_ = GetTickCount64() + kOfflineBackoffMs;
        }
        SetLastError(error);
        response.error = error == ERROR_WINHTTP_TIMEOUT
            ? Tr(L"The server did not answer in time.", L"Сервер не ответил вовремя.", L"服务器响应超时。")
            : IsConnectFailure(error)
                ? Tr(L"The server cannot be reached.", L"Сервер недоступен.", L"无法连接到服务器。")
                : FormatLastWindowsError(L"Request failed");
    } else {
        DWORD status = 0;
        DWORD statusSize = sizeof(status);
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
        response.status = status;
        const bool ok = status >= 200 && status < 300;
        if (ok && saveTo) {
            file.open(*saveTo, std::ios::binary | std::ios::trunc);
        }
        char buffer[16 * 1024];
        DWORD read = 0;
        bool first = true;
        for (;;) {
            if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) {
                // A body cut short must not pass for a complete, smaller library.
                response.error = Tr(L"The connection broke while reading the answer.",
                    L"Соединение оборвалось при чтении ответа.", L"读取响应时连接中断。");
                break;
            }
            if (read == 0) {
                break;
            }
            if (first && saveTo && (buffer[0] == '{' || buffer[0] == '<')) {
                // Subsonic reports errors as a JSON/XML document with HTTP 200.
                response.error = L"The server returned an error document instead of a file.";
                break;
            }
            first = false;
            if (file.is_open()) {
                file.write(buffer, read);
            } else {
                response.body.append(buffer, read);
            }
        }
        if (!ok) {
            response.error = Tr(L"The server answered with HTTP error ", L"Сервер ответил ошибкой HTTP ", L"服务器返回 HTTP 错误 ") + std::to_wstring(status) + L".";
        } else if (!response.error.empty()) {
            // keep the read error
        } else if (saveTo && !file) {
            response.error = L"Cannot write " + saveTo->wstring();
        }
    }

    if (request) {
        // Abort() may have closed the handle already; close it only if it is still ours.
        std::lock_guard lock(requestsMutex_);
        const auto it = std::find(activeRequests_.begin(), activeRequests_.end(), request);
        if (it != activeRequests_.end()) {
            activeRequests_.erase(it);
            WinHttpCloseHandle(request);
        }
    }
    if (connect) {
        WinHttpCloseHandle(connect);
    }
    if (aborted_ && response.error.empty()) {
        response.error = L"Canceled.";
    }
    LogInfo(response.error.empty()
        ? L"HTTP GET completed. Status=" + std::to_wstring(response.status) + L", Bytes=" + std::to_wstring(response.body.size())
        : L"HTTP GET failed. " + response.error);
    return response;
}

std::optional<std::string> SubsonicClient::Call(const std::wstring& method, const std::wstring& query, std::wstring* error) const {
    Response response = Get(ApiUrl(method, query));
    if (response.error.empty()) {
        const size_t last = response.body.find_last_not_of(" \r\n\t");
        if (last == std::string::npos || response.body[last] != '}' || response.body.find("subsonic-response") == std::string::npos) {
            response.error = Tr(L"The answer is not from a Subsonic server. Check the address.",
                L"Ответ не похож на сервер Subsonic. Проверьте адрес.", L"响应不是来自 Subsonic 服务器，请检查地址。");
        } else if (JsonGetString(response.body, "status").value_or("") != "ok") {
            const auto message = JsonGetString(response.body, "message");
            response.error = Tr(L"The server refused the request", L"Сервер отклонил запрос", L"服务器拒绝了请求") +
                (message ? L": " + Utf8ToWideString(*message) : std::wstring(L"."));
        }
    }
    if (!response.error.empty()) {
        LogInfo(method + L" failed: " + response.error);
        {
            std::lock_guard lock(requestsMutex_);
            lastError_ = response.error;
        }
        if (error) {
            *error = response.error;
        }
        return std::nullopt;
    }
    return std::move(response.body);
}

std::wstring SubsonicClient::LastError() const {
    std::lock_guard lock(requestsMutex_);
    return lastError_;
}

bool SubsonicClient::Ping(std::wstring* error) const {
    offlineUntil_ = 0; // an explicit connection test always goes to the network
    return Call(L"ping", L"", error).has_value();
}

std::optional<ScanStatus> SubsonicClient::GetScanStatus() const {
    const auto body = Call(L"getScanStatus", L"");
    if (!body) {
        return std::nullopt;
    }
    ScanStatus status;
    status.lastScan = Utf8ToWideString(JsonGetString(*body, "lastScan").value_or(""));
    status.count = JsonGetInt(*body, "count").value_or(0);
    status.scanning = JsonGetBool(*body, "scanning").value_or(false);
    return status;
}

std::optional<std::vector<TrackInfo>> SubsonicClient::GetStarredSongs() const {
    const auto body = Call(L"getStarred2", L"");
    if (!body) {
        return std::nullopt;
    }
    auto tracks = ParseTrackArray(*body, "song");
    for (auto& track : tracks) {
        track.starred = true;
    }
    return tracks;
}

std::optional<std::vector<AlbumInfo>> SubsonicClient::GetAlbumList2(const std::wstring& type, int size, int offset) const {
    const auto body = Call(L"getAlbumList2", L"type=" + UrlEncode(type) +
        L"&size=" + std::to_wstring(std::clamp(size, 1, 500)) +
        L"&offset=" + std::to_wstring(std::max(0, offset)));
    return body ? std::optional(ParseAlbums(*body, "album")) : std::nullopt;
}

std::optional<std::vector<TrackInfo>> SubsonicClient::GetAlbumTracks(const std::wstring& albumId) const {
    const auto body = Call(L"getAlbum", L"id=" + UrlEncode(albumId));
    return body ? std::optional(ParseAlbumTracks(*body)) : std::nullopt;
}

std::optional<std::vector<PlaylistInfo>> SubsonicClient::GetPlaylists() const {
    const auto body = Call(L"getPlaylists", L"");
    return body ? std::optional(ParsePlaylists(*body)) : std::nullopt;
}

std::optional<std::vector<TrackInfo>> SubsonicClient::GetPlaylistTracks(const std::wstring& playlistId) const {
    const auto body = Call(L"getPlaylist", L"id=" + UrlEncode(playlistId));
    return body ? std::optional(ParseTrackArray(*body, "entry")) : std::nullopt;
}

std::optional<std::vector<TrackInfo>> SubsonicClient::SearchSongs(const std::wstring& query, int count, int offset) const {
    const auto body = Call(L"search3", L"query=" + UrlEncode(query) +
        L"&artistCount=0&albumCount=0&songCount=" + std::to_wstring(std::clamp(count, 1, 500)) +
        L"&songOffset=" + std::to_wstring(std::max(0, offset)));
    return body ? std::optional(ParseTrackArray(*body, "song")) : std::nullopt;
}

bool SubsonicClient::Scrobble(const std::wstring& songId, bool submission) const {
    if (songId.empty()) {
        return false;
    }
    std::wstring query = L"id=" + UrlEncode(songId) + L"&submission=" + (submission ? L"true" : L"false");
    if (submission) {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        query += L"&time=" + std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
    }
    return Call(L"scrobble", query).has_value();
}

bool SubsonicClient::DownloadCoverArt(const std::wstring& coverArtId, const std::filesystem::path& destination) const {
    if (coverArtId.empty()) {
        return false;
    }
    // Download next to the target and rename, so a concurrent reader never sees half a file.
    std::filesystem::path temp = destination;
    temp += L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
    std::error_code ec;
    std::filesystem::create_directories(destination.parent_path(), ec);
    const Response response = Get(ApiUrl(L"getCoverArt", L"id=" + UrlEncode(coverArtId)), &temp);
    // A Subsonic error arrives as a small JSON document with HTTP 200, not as an image.
    const bool ok = response.error.empty() && std::filesystem::file_size(temp, ec) > 0 && !ec;
    if (ok) {
        std::filesystem::rename(temp, destination, ec);
    }
    if (!ok || ec) {
        std::filesystem::remove(temp, ec);
        return false;
    }
    return true;
}

std::wstring SubsonicClient::BuildStreamUrl(const std::wstring& id) const {
    const std::wstring format = config_.streamFormat.empty() ? L"mp3" : config_.streamFormat;
    if (_wcsicmp(format.c_str(), L"raw") == 0) {
        // format=raw asks the server to skip transcoding entirely. Navidrome
        // honors it even when no transcoder (ffmpeg) is installed, so do not
        // send maxBitRate, which would force a transcoding decision.
        return ApiUrl(L"stream", L"id=" + UrlEncode(id) + L"&format=raw");
    }
    return ApiUrl(L"stream", L"id=" + UrlEncode(id) +
        L"&format=" + UrlEncode(format) +
        L"&maxBitRate=" + std::to_wstring(config_.maxBitRate > 0 ? config_.maxBitRate : 320) +
        L"&estimateContentLength=true");
}

std::wstring SubsonicClient::MetadataCacheKey() const {
    const std::wstring key = Md5Hex(config_.serverUrl + L"|" + config_.username);
    return key.empty() ? L"default" : key;
}

int SubsonicClient::LibraryPageSize() const {
    return std::clamp(config_.libraryPageSize, 1, 500);
}

std::wstring SubsonicClient::ApiUrl(const std::wstring& method, const std::wstring& extraQuery) const {
    std::wstring result = config_.serverUrl + L"/rest/" + method + L".view?" + authQuery_;
    if (!extraQuery.empty()) {
        result += L"&" + extraQuery;
    }
    return result;
}
