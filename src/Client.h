#pragma once

#include <array>
#include <atomic>
#include <expected>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "Common.h"
#include "Json.h"

struct ScanStatus {
    std::wstring lastScan;
    int count{0};
};

// The play queue the server keeps for a user, shared by all of the user's players.
struct PlayQueue {
    std::vector<std::wstring> songIds;
    std::wstring current;
    long long positionMs{0};
};

// Blocking Subsonic REST client. Every call may take up to the configured
// timeouts, so nothing here may run on AIMP's main thread.
class SubsonicClient {
public:
    explicit SubsonicClient(SubsonicConfig config);
    ~SubsonicClient();
    SubsonicClient(const SubsonicClient&) = delete;
    SubsonicClient& operator=(const SubsonicClient&) = delete;

    // What a call brings back or, when the server could not be reached or answered with an
    // error, why it failed in words fit for the user: a failure is never mistaken for "empty".
    template <typename T>
    using Result = std::expected<T, std::wstring>;

    Result<void> Ping() const;
    Result<ScanStatus> GetScanStatus() const;
    Result<std::vector<TrackInfo>> GetStarredSongs() const;
    Result<std::vector<AlbumInfo>> GetAlbumList2(const std::wstring& type, int size, int offset) const;
    Result<std::vector<TrackInfo>> GetAlbumTracks(const std::wstring& albumId) const;
    Result<std::vector<PlaylistInfo>> GetPlaylists() const;
    Result<std::vector<TrackInfo>> GetPlaylistTracks(const std::wstring& playlistId) const;
    Result<std::vector<TrackInfo>> SearchSongs(const std::wstring& query, int count, int offset) const;
    void NowPlaying(const std::wstring& songId) const;
    // Reports a play that happened `playedAt` milliseconds after 1970. False means worth another try later:
    // the server is out of reach or does not accept the password. Any other refusal is final.
    bool Scrobble(const std::wstring& songId, long long playedAt) const;
    Result<void> SetRating(const std::wstring& songId, int rating) const;
    Result<LyricsText> GetLyrics(const std::wstring& songId) const;
    Result<PlayQueue> GetPlayQueue() const;
    Result<void> SavePlayQueue(const PlayQueue& queue) const;
    bool DownloadCoverArt(const std::wstring& coverArtId, const std::filesystem::path& destination) const;

    // What AIMP plays; holds the account's token, so it never goes into a playlist (see PlaylistBridge::TrackUri).
    std::wstring BuildStreamUrl(const std::wstring& id) const;
    std::wstring MetadataCacheKey() const;
    int LibraryPageSize() const;

    // Fails all pending and future requests at once. Used on shutdown and
    // when the configuration is replaced.
    void Abort();

private:
    struct Response {
        unsigned long status{0};
        std::string body;
        std::wstring error;
    };

    std::wstring ApiUrl(const std::wstring& method, const std::wstring& extraQuery) const;
    Response Get(const std::wstring& url, const std::filesystem::path* saveTo = nullptr) const;
    Result<std::string> Call(const std::wstring& method, const std::wstring& query) const;

    SubsonicConfig config_;
    std::wstring authQuery_;
    std::wstring streamUrl_;     // everything before a track id
    std::wstring streamOptions_; // everything after it
    void* session_{nullptr};
    mutable std::mutex requestsMutex_;
    mutable std::vector<void*> activeRequests_;
    mutable std::atomic<unsigned long long> offlineUntil_{0};
    std::atomic<bool> aborted_{false};
};

// The client in use, for AIMP's own threads as well as the plugin's; null until the server is configured.
using ClientSlot = std::atomic<std::shared_ptr<SubsonicClient>>;

// Where a person installs a release by hand.
inline constexpr wchar_t kReleasePageUrl[] = L"https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest";

struct UpdateInfo {
    std::wstring version;    // "2.0.3", rebuilt from the tag's numbers
    std::wstring packageUrl; // the release's .aimppack; empty if it has none
    std::wstring sha256;     // of the package, lower-case hex; empty if GitHub named none
};

// "v2.0.10" or "2.0.10" as numbers; nothing else is a version.
std::optional<std::array<int, 3>> ParseVersion(std::wstring_view text);
// What GitHub's releases/latest answer says, or nullopt if it names no version.
// The package is the asset whose name ends in `assetSuffix`, and only if it is a download of this
// plugin's own repository. (The live check in the tests names a zip; the plugin always takes the default.)
std::optional<UpdateInfo> ParseLatestRelease(const std::string& json, std::string_view assetSuffix = ".aimppack");
// https, the standard port, and one of the hosts GitHub serves releases from.
bool IsGitHubUrl(const std::wstring& url);
// False also when there is no digest to check against: an unverified package is never opened.
bool MatchesDigest(const std::string& bytes, const std::wstring& sha256);

// Talks to GitHub and to nobody else, and sends nothing about the user or the server:
// no cookies, no credentials, only a User-Agent with the plugin's version. Calls block.
class Updater {
public:
    // GitHub's latest release, whatever its version.
    std::expected<UpdateInfo, std::wstring> Latest(std::string_view assetSuffix = ".aimppack");
    // The release to install, or nullopt when this build is the newest (or the newer one has no package
    // or no digest to check it against).
    std::expected<std::optional<UpdateInfo>, std::wstring> Check();
    // Downloads the package into a new temporary folder and returns its path once the digest matched.
    std::expected<std::filesystem::path, std::wstring> Download(const UpdateInfo& update);
    // Fails the request in flight and every later one. Used on shutdown.
    void Abort();

private:
    std::expected<std::string, std::wstring> Get(std::wstring url, const wchar_t* headers, size_t maxBytes);

    std::mutex mutex_;
    void* request_{nullptr};
    bool aborted_{false};
};
