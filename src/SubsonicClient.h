#pragma once

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "Config.h"
#include "SimpleJson.h"

struct ScanStatus {
    std::wstring lastScan;
    int count{0};
    bool scanning{false};
};

// Blocking Subsonic REST client. Every call may take up to the configured
// timeouts, so nothing here may run on AIMP's main thread.
class SubsonicClient {
public:
    explicit SubsonicClient(SubsonicConfig config);
    ~SubsonicClient();
    SubsonicClient(const SubsonicClient&) = delete;
    SubsonicClient& operator=(const SubsonicClient&) = delete;

    const SubsonicConfig& Config() const { return config_; }

    // Calls return std::nullopt when the server could not be reached or
    // answered with an error, so callers never mistake a failure for "empty".
    bool Ping(std::wstring* error = nullptr) const;
    // Why the most recent failed call failed, in words fit for the user.
    std::wstring LastError() const;
    std::optional<ScanStatus> GetScanStatus() const;
    std::optional<std::vector<TrackInfo>> GetStarredSongs() const;
    std::optional<std::vector<AlbumInfo>> GetAlbumList2(const std::wstring& type, int size, int offset) const;
    std::optional<std::vector<TrackInfo>> GetAlbumTracks(const std::wstring& albumId) const;
    std::optional<std::vector<PlaylistInfo>> GetPlaylists() const;
    std::optional<std::vector<TrackInfo>> GetPlaylistTracks(const std::wstring& playlistId) const;
    std::optional<std::vector<TrackInfo>> SearchSongs(const std::wstring& query, int count, int offset) const;
    bool Scrobble(const std::wstring& songId, bool submission) const;
    bool DownloadCoverArt(const std::wstring& coverArtId, const std::filesystem::path& destination) const;

    // Stable for a given server, user and password: the same track always maps
    // to the same URL, so AIMP recognises it across restarts.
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
    std::optional<std::string> Call(const std::wstring& method, const std::wstring& query, std::wstring* error = nullptr) const;

    SubsonicConfig config_;
    std::wstring authQuery_;
    void* session_{nullptr};
    mutable std::mutex requestsMutex_;
    mutable std::vector<void*> activeRequests_;
    mutable std::wstring lastError_;
    mutable std::atomic<unsigned long long> offlineUntil_{0};
    std::atomic<bool> aborted_{false};
};
