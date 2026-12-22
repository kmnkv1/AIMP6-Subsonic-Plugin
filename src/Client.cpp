#include "Client.h"

#include <algorithm>
#include <chrono>
#include <cwchar>
#include <fstream>
#include <memory>
#include <ranges>
#include <utility>

#include <windows.h>
#include <winhttp.h>

#include "Common.h"
#include "Json.h"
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
constexpr int kCoverSize = 800; // pixels: sharp in any AIMP window, a fraction of the original's bytes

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
    streamUrl_ = ApiUrl(L"stream", L"id=");
    const std::wstring format = config_.streamFormat.empty() ? L"mp3" : config_.streamFormat;
    // format=raw asks the server to skip transcoding entirely. Navidrome
    // honors it even when no transcoder (ffmpeg) is installed, so do not
    // send maxBitRate, which would force a transcoding decision.
    streamOptions_ = _wcsicmp(format.c_str(), L"raw") == 0 ? L"&format=raw"
        : L"&format=" + UrlEncode(format) +
            L"&maxBitRate=" + std::to_wstring(config_.maxBitRate > 0 ? config_.maxBitRate : 320) +
            L"&estimateContentLength=true";

    session_ = WinHttpOpen(AIMP_SUBSONIC_USER_AGENT, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (session_) {
        WinHttpSetTimeouts(session_, kResolveTimeoutMs, kConnectTimeoutMs, kSendTimeoutMs, kReceiveTimeoutMs);
        DWORD compression = WINHTTP_DECOMPRESSION_FLAG_ALL;
        WinHttpSetOption(session_, WINHTTP_OPTION_DECOMPRESSION, &compression, sizeof(compression));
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

SubsonicClient::Result<std::string> SubsonicClient::Call(const std::wstring& method, const std::wstring& query) const {
    Response response = Get(ApiUrl(method, query));
    if (response.error.empty()) {
        const size_t last = response.body.find_last_not_of(" \r\n\t");
        if (last == std::string::npos || response.body[last] != '}' || !response.body.contains("subsonic-response")) {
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
        return std::unexpected(std::move(response.error));
    }
    return std::move(response.body);
}

SubsonicClient::Result<void> SubsonicClient::Ping() const {
    offlineUntil_ = 0; // an explicit connection test always goes to the network
    return Call(L"ping", L"").transform([](const std::string&) {});
}

SubsonicClient::Result<ScanStatus> SubsonicClient::GetScanStatus() const {
    return Call(L"getScanStatus", L"").transform([](const std::string& body) {
        return ScanStatus{Utf8ToWideString(JsonGetString(body, "lastScan").value_or("")), JsonGetInt(body, "count").value_or(0)};
    });
}

SubsonicClient::Result<std::vector<TrackInfo>> SubsonicClient::GetStarredSongs() const {
    return Call(L"getStarred2", L"").transform([](const std::string& body) { return ParseTrackArray(body, "song"); });
}

SubsonicClient::Result<std::vector<AlbumInfo>> SubsonicClient::GetAlbumList2(const std::wstring& type, int size, int offset) const {
    return Call(L"getAlbumList2", L"type=" + UrlEncode(type) +
        L"&size=" + std::to_wstring(std::clamp(size, 1, 500)) +
        L"&offset=" + std::to_wstring(std::max(0, offset)))
        .transform([](const std::string& body) { return ParseAlbums(body, "album"); });
}

SubsonicClient::Result<std::vector<TrackInfo>> SubsonicClient::GetAlbumTracks(const std::wstring& albumId) const {
    return Call(L"getAlbum", L"id=" + UrlEncode(albumId)).transform(ParseAlbumTracks);
}

SubsonicClient::Result<std::vector<PlaylistInfo>> SubsonicClient::GetPlaylists() const {
    return Call(L"getPlaylists", L"").transform([](const std::string& body) { return ParsePlaylists(body, "playlist"); });
}

SubsonicClient::Result<std::vector<TrackInfo>> SubsonicClient::GetPlaylistTracks(const std::wstring& playlistId) const {
    return Call(L"getPlaylist", L"id=" + UrlEncode(playlistId))
        .transform([](const std::string& body) { return ParseTrackArray(body, "entry"); });
}

SubsonicClient::Result<std::vector<TrackInfo>> SubsonicClient::SearchSongs(const std::wstring& query, int count, int offset) const {
    return Call(L"search3", L"query=" + UrlEncode(query) +
        L"&artistCount=0&albumCount=0&songCount=" + std::to_wstring(std::clamp(count, 1, 500)) +
        L"&songOffset=" + std::to_wstring(std::max(0, offset)))
        .transform([](const std::string& body) { return ParseTrackArray(body, "song"); });
}

void SubsonicClient::NowPlaying(const std::wstring& songId) const {
    (void)Call(L"scrobble", L"id=" + UrlEncode(songId) + L"&submission=false");
}

bool SubsonicClient::Scrobble(const std::wstring& songId, long long playedAt) const {
    const Response response = Get(ApiUrl(L"scrobble", L"id=" + UrlEncode(songId) + L"&submission=true&time=" + std::to_wstring(playedAt)));
    const auto status = response.status;
    if (status >= 400 && status < 500 && status != 401 && status != 403 && status != 407 && status != 408 && status != 429) {
        return true; // this play, not the connection, is what the server does not take
    }
    const int code = JsonGetInt(response.body, "code").value_or(0);
    return response.error.empty() && response.body.contains("subsonic-response") && (code < 40 || code > 49); // 40 to 49: the login
}

SubsonicClient::Result<void> SubsonicClient::SetRating(const std::wstring& songId, int rating) const {
    return Call(L"setRating", L"id=" + UrlEncode(songId) + L"&rating=" + std::to_wstring(rating)).transform([](const std::string&) {});
}

SubsonicClient::Result<LyricsText> SubsonicClient::GetLyrics(const std::wstring& songId) const {
    return Call(L"getLyricsBySongId", L"id=" + UrlEncode(songId)).transform(ParseLyrics);
}

SubsonicClient::Result<PlayQueue> SubsonicClient::GetPlayQueue() const {
    return Call(L"getPlayQueue", L"").transform([](const std::string& body) {
        return PlayQueue{ ParseTrackArray(body, "entry") | std::views::transform(&TrackInfo::id) | std::ranges::to<std::vector>(),
            Utf8ToWideString(JsonGetString(body, "current").value_or("")), JsonGetInt(body, "position").value_or(0) };
    });
}

SubsonicClient::Result<void> SubsonicClient::SavePlayQueue(const PlayQueue& queue) const {
    std::wstring query = L"current=" + UrlEncode(queue.current) + L"&position=" + std::to_wstring(queue.positionMs);
    for (const auto& id : queue.songIds) {
        query += L"&id=" + UrlEncode(id);
    }
    return Call(L"savePlayQueue", query).transform([](const std::string&) {});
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
    const Response response = Get(ApiUrl(L"getCoverArt", L"id=" + UrlEncode(coverArtId) + L"&size=" + std::to_wstring(kCoverSize)), &temp);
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
    return streamUrl_ + UrlEncode(id) + streamOptions_;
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

namespace {

// By the repository's number, which stays the same if the repository or its owner is renamed or the name is taken over.
constexpr wchar_t kLatestReleaseUrl[] = L"https://api.github.com/repositories/1500236156/releases/latest";
constexpr wchar_t kPackageUrlPrefix[] = L"https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/";
constexpr size_t kMaxAnswerBytes = 1024 * 1024;
constexpr size_t kMaxPackageBytes = 32 * 1024 * 1024;
constexpr int kMaxRedirects = 5;

struct CloseWinHttp {
    void operator()(void* handle) const { WinHttpCloseHandle(handle); }
};
using WinHttpHandle = std::unique_ptr<void, CloseWinHttp>;

// The allow-list's own spelling of the host of an https address that GitHub serves releases from, or null.
const wchar_t* GitHubHost(const std::wstring& url) {
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = parts.dwUserNameLength = parts.dwPasswordLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS || parts.nPort != INTERNET_DEFAULT_HTTPS_PORT ||
        parts.dwUserNameLength != 0 || parts.dwPasswordLength != 0) {
        return nullptr;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    for (const wchar_t* allowed : { L"api.github.com", L"github.com", L"objects.githubusercontent.com",
             L"release-assets.githubusercontent.com" }) {
        if (_wcsicmp(host.c_str(), allowed) == 0) {
            return allowed;
        }
    }
    return nullptr;
}

std::wstring CheckFailed(const std::wstring& why) {
    return std::wstring(Tr(L"Could not reach GitHub", L"Не удалось связаться с GitHub", L"无法连接 GitHub")) + L": " + why;
}

} // namespace

std::optional<std::array<int, 3>> ParseVersion(std::wstring_view text) {
    if (text.starts_with(L'v')) {
        text.remove_prefix(1);
    }
    std::array<int, 3> numbers{};
    size_t pos = 0;
    for (size_t i = 0; i < numbers.size(); ++i) {
        const size_t start = pos;
        for (; pos < text.size() && text[pos] >= L'0' && text[pos] <= L'9' && pos - start < 6; ++pos) {
            numbers[i] = numbers[i] * 10 + (text[pos] - L'0');
        }
        const bool last = i + 1 == numbers.size();
        if (pos == start || (last ? pos != text.size() : pos >= text.size() || text[pos++] != L'.')) {
            return std::nullopt;
        }
    }
    return numbers;
}

std::optional<UpdateInfo> ParseLatestRelease(const std::string& json, std::string_view assetSuffix) {
    const auto version = ParseVersion(Utf8ToWideString(JsonGetString(json, "tag_name").value_or("")));
    if (!version) {
        return std::nullopt;
    }
    UpdateInfo update;
    update.version = std::to_wstring((*version)[0]) + L"." + std::to_wstring((*version)[1]) + L"." + std::to_wstring((*version)[2]);
    for (const std::string& asset : JsonGetObjects(json, "assets")) {
        const std::wstring url = Utf8ToWideString(JsonGetString(asset, "browser_download_url").value_or(""));
        if (!JsonGetString(asset, "name").value_or("").ends_with(assetSuffix) || !url.starts_with(kPackageUrlPrefix)) {
            continue;
        }
        update.packageUrl = url;
        // "sha256:<64 hex digits>"
        const std::wstring digest = Utf8ToWideString(JsonGetString(asset, "digest").value_or(""));
        if (digest.size() == 7 + 64 && digest.starts_with(L"sha256:") &&
            std::all_of(digest.begin() + 7, digest.end(), [](wchar_t ch) {
                return (ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'f') || (ch >= L'A' && ch <= L'F'); })) {
            update.sha256 = digest.substr(7);
            std::ranges::transform(update.sha256, update.sha256.begin(), towlower);
        }
        break;
    }
    return update;
}

bool IsGitHubUrl(const std::wstring& url) {
    return GitHubHost(url) != nullptr;
}

bool MatchesDigest(const std::string& bytes, const std::wstring& sha256) {
    return !sha256.empty() && Sha256Hex(bytes) == sha256;
}

void Updater::Abort() {
    std::lock_guard lock(mutex_);
    aborted_ = true;
    if (request_) {
        WinHttpCloseHandle(request_); // the blocked call in the other thread returns
        request_ = nullptr;
    }
}

std::expected<std::string, std::wstring> Updater::Get(std::wstring url, const wchar_t* headers, size_t maxBytes) {
    const WinHttpHandle session(WinHttpOpen(L"aimp_subsonic/" AIMP_SUBSONIC_VERSION, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session) {
        return std::unexpected(FormatLastWindowsError(L"WinHTTP could not start"));
    }
    WinHttpSetTimeouts(session.get(), 5000, 5000, 15000, 30000);

    // Redirects are followed by hand, so that every address on the way is checked.
    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
        const wchar_t* host = GitHubHost(url);
        if (!host) {
            return std::unexpected(L"Refused an address that is not GitHub's: " + url.substr(0, 200));
        }
        LogInfo(L"Update GET: " + url);
        URL_COMPONENTS parts{};
        parts.dwStructSize = sizeof(parts);
        parts.dwUrlPathLength = parts.dwExtraInfoLength = static_cast<DWORD>(-1);
        WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts); // GitHubHost parsed it already
        const std::wstring path = std::wstring(parts.lpszUrlPath, parts.dwUrlPathLength).append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

        const WinHttpHandle connect(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0));
        const HINTERNET request = connect ? WinHttpOpenRequest(connect.get(), L"GET", path.c_str(), nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : nullptr;
        if (!request) {
            return std::unexpected(FormatLastWindowsError(L"WinHTTP could not create the request"));
        }
        {
            std::lock_guard lock(mutex_);
            if (aborted_) {
                WinHttpCloseHandle(request);
                return std::unexpected(L"Canceled.");
            }
            request_ = request;
        }
        // Whatever happens below, the handle is closed once: here, unless Abort() did it.
        const auto done = [&] {
            std::lock_guard lock(mutex_);
            if (request_ == request) {
                WinHttpCloseHandle(request);
                request_ = nullptr;
            }
        };
        DWORD off = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
        DWORD status = 0;
        DWORD size = sizeof(status);
        if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off)) ||
            !WinHttpSendRequest(request, headers ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, headers ? static_cast<DWORD>(-1) : 0,
                WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request, nullptr) ||
            !WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
            auto error = std::unexpected(FormatLastWindowsError(L"Request failed"));
            done();
            return error;
        }
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
            wchar_t location[2048]{};
            size = sizeof(location);
            const bool known = WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX,
                location, &size, WINHTTP_NO_HEADER_INDEX);
            done();
            if (!known) {
                return std::unexpected(L"A redirect without an address.");
            }
            url = location;
            headers = nullptr; // meant for the first address only
            continue;
        }
        std::string body;
        std::wstring error = status == 200 ? L"" : L"HTTP " + std::to_wstring(status);
        char buffer[16 * 1024];
        for (DWORD read = 0; error.empty();) {
            if (!WinHttpReadData(request, buffer, sizeof(buffer), &read)) {
                error = L"The connection broke while reading the answer.";
            } else if (read == 0) {
                break;
            } else if (body.size() + read > maxBytes) {
                error = L"The answer is too large.";
            } else {
                body.append(buffer, read);
            }
        }
        done();
        if (!error.empty()) {
            return std::unexpected(error);
        }
        return body;
    }
    return std::unexpected(L"Too many redirects.");
}

std::expected<UpdateInfo, std::wstring> Updater::Latest(std::string_view assetSuffix) {
    const auto answer = Get(kLatestReleaseUrl, L"Accept: application/vnd.github+json", kMaxAnswerBytes);
    if (!answer) {
        return std::unexpected(CheckFailed(answer.error()));
    }
    auto latest = ParseLatestRelease(*answer, assetSuffix);
    if (!latest) {
        return std::unexpected(CheckFailed(L"the answer names no version."));
    }
    return *latest;
}

std::expected<std::optional<UpdateInfo>, std::wstring> Updater::Check() {
    const auto latest = Latest();
    if (!latest) {
        return std::unexpected(latest.error());
    }
    LogInfo(L"Update check: latest release is " + latest->version + L", this is " AIMP_SUBSONIC_VERSION);
    // Nothing is offered that could not be installed: no package, or no digest to check it against.
    if (*ParseVersion(latest->version) <= *ParseVersion(AIMP_SUBSONIC_VERSION) || latest->packageUrl.empty() || latest->sha256.empty()) {
        return std::nullopt;
    }
    return *latest;
}

std::expected<std::filesystem::path, std::wstring> Updater::Download(const UpdateInfo& update) {
    const auto unverified = std::unexpected(std::wstring(Tr(L"The downloaded update did not pass verification and was not opened.",
        L"Загруженное обновление не прошло проверку и не было открыто.", L"下载的更新未通过校验，未打开。")));
    if (update.sha256.empty()) {
        return unverified;
    }
    const auto package = Get(update.packageUrl, nullptr, kMaxPackageBytes);
    if (!package) {
        return std::unexpected(CheckFailed(package.error()));
    }
    if (!MatchesDigest(*package, update.sha256)) {
        return unverified;
    }
    std::error_code ec;
    const auto temp = std::filesystem::temp_directory_path(ec);
    if (ec || temp.empty()) {
        return std::unexpected(std::wstring(L"There is no folder for temporary files."));
    }
    // The plugin's own folder: emptied of the package of an earlier attempt, and never used for anything else.
    const auto folder = temp / L"aimp_subsonic-update";
    const auto path = folder / (L"aimp_subsonic-v" + update.version + L".aimppack");
    std::filesystem::remove_all(folder, ec);
    std::filesystem::create_directory(folder, ec);
    if (!std::ofstream(path, std::ios::binary).write(package->data(), static_cast<std::streamsize>(package->size())).flush()) {
        return std::unexpected(L"Cannot write " + path.wstring());
    }
    return path;
}
