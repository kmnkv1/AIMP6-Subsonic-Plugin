#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <windows.h>

#include "apiCore.h"
#include "apiFileManager.h"

#include "Json.h"

class SubsonicClient;

// Tree node tokens. A token fully identifies a node, so the Music Library
// never has to resolve display captions back to ids.
namespace NodeToken {
constexpr wchar_t Artists[] = L"artists";
constexpr wchar_t Albums[] = L"albums";
constexpr wchar_t Recent[] = L"recent";
constexpr wchar_t Genres[] = L"genres";
constexpr wchar_t Playlists[] = L"playlists";
constexpr wchar_t Starred[] = L"starred";
constexpr wchar_t Tracks[] = L"tracks";
constexpr wchar_t ArtistPrefix[] = L"artist:";
constexpr wchar_t AlbumPrefix[] = L"album:";
constexpr wchar_t GenrePrefix[] = L"genre:";
constexpr wchar_t PlaylistPrefix[] = L"playlist:";
}

// Values match AIMPML_FIELDIMAGE_*.
enum class NodeImage { Folder = 0, Artist = 1, Disk = 2, Note = 3, Star = 4, Calendar = 5, Label = 6 };

struct LibraryNode {
    std::wstring token;
    std::wstring caption; // empty for the root sections: the caller localises them
    NodeImage image{NodeImage::Folder};
    bool hasChildren{false};
};

// An immutable snapshot of the server library. Built on a worker thread,
// then published as shared_ptr<const LibraryIndex>, so readers never lock.
struct LibraryIndex {
    std::vector<TrackInfo> tracks;       // sorted by album artist, year, album, disc, track
    std::vector<AlbumInfo> albums;       // sorted by name
    std::vector<ArtistInfo> artists;     // album artists, sorted by name (derived)
    std::vector<PlaylistInfo> playlists; // server order, with songIds
    std::vector<std::wstring> starredIds;
    std::vector<std::wstring> genres;    // derived
    std::wstring lastScan;               // getScanStatus.lastScan the tracks were loaded at
    int serverTrackCount{0};
    int loadedHour{0};                   // hours since 1970 when the tracks were last loaded in full

    // Sorts, fills gaps and builds the lookups below. Call once after filling the vectors.
    void Finalize();

    const TrackInfo* FindTrack(const std::wstring& id) const;
    const AlbumInfo* FindAlbum(const std::wstring& id) const;

    void SetRating(const std::wstring& id, int rating);

    // Children of a tree node; an empty parent returns the root sections.
    std::vector<LibraryNode> ChildNodes(const std::wstring& parent) const;
    // Tracks shown in the table for a node; an empty or unknown node returns nothing.
    std::vector<const TrackInfo*> NodeTracks(const std::wstring& node) const;
    // Keeps the tracks that contain every word of the query in title, artist, album or genre.
    std::vector<const TrackInfo*> Search(std::vector<const TrackInfo*> tracks, const std::wstring& query) const;

    std::string ToJson() const;
    static std::shared_ptr<LibraryIndex> FromJson(const std::string& json);

private:
    std::unordered_map<std::wstring, size_t> trackById_;
    std::unordered_map<std::wstring, size_t> albumById_;
    std::unordered_map<std::wstring, std::vector<size_t>> tracksByAlbum_;
    std::unordered_map<std::wstring, std::vector<size_t>> albumsByArtist_; // by year, then name
    std::vector<size_t> recentAlbums_;
    std::vector<std::wstring> searchKeys_; // lower-cased haystack per track
};

using LibraryIndexPtr = std::shared_ptr<const LibraryIndex>;

// Loads the library from the server. Returns nullptr and leaves the previous
// index untouched if any request fails, so an unreachable server never
// empties the library. When the server reports the same lastScan as
// `previous`, tracks and albums are reused and only playlists and favorites
// are fetched.
std::shared_ptr<LibraryIndex> FetchLibraryIndex(const SubsonicClient& client, const LibraryIndex* previous,
    bool forceFull, std::wstring* error);

// Thread-safe holder of the current snapshot plus its on-disk cache.
class LibraryStore {
public:
    LibraryIndexPtr Get() const;
    // Loads <DataDirectory>/cache/metadata/<cacheKey>.json; an absent file yields an empty index.
    void Load(const std::wstring& cacheKey);
    // Publishes an index fetched for cacheKey. Returns false if it is identical to the
    // current one, or if another account was loaded meanwhile: then the current
    // index stays and nobody needs to be notified.
    bool Publish(std::shared_ptr<LibraryIndex> index, const std::wstring& cacheKey);

private:
    mutable std::mutex mutex_;
    LibraryIndexPtr index_{std::make_shared<LibraryIndex>()};
    std::filesystem::path path_;
    std::wstring cacheKey_;
};

int CompareText(const std::wstring& left, const std::wstring& right);

// One background thread for everything that talks to the server, so AIMP's
// main thread never waits for the network. Jobs run in order; an optional
// tick fires when the queue has been idle for the given interval.
class Worker {
public:
    ~Worker() { Stop(); }
    void Start(std::function<void()> tick, std::chrono::seconds interval);
    void Post(std::function<void()> job);
    void Stop(); // drops queued jobs and waits for the running one

private:
    void Run();

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> jobs_;
    std::function<void()> tick_;
    std::chrono::seconds interval_{0};
    bool stopping_{false};
};

// Decides when a Subsonic track counts as played. Pure logic: the plugin feeds
// it player events and supplies the function that talks to the server.
//
// "Now playing" is reported once per started track. A play is submitted once,
// after the track has actually been heard for half its length or four minutes,
// whichever comes first. Stopping or skipping earlier submits nothing, and
// seeking forward does not count as listening.
class PlaybackTracker {
public:
    using Sender = std::function<void(const std::wstring& songId, bool submission)>;

    explicit PlaybackTracker(Sender sender) : sender_(std::move(sender)) {}

    // An empty id means the player moved to something that is not a Subsonic track.
    void OnTrackStarted(const std::wstring& songId, double durationSeconds, double positionSeconds);
    void OnPosition(double positionSeconds, double durationSeconds);
    void OnTrackEnded();

    bool IsTracking() const { return !songId_.empty(); }
    static double Threshold(double durationSeconds);

private:
    Sender sender_;
    std::wstring songId_;
    double durationSeconds_{0.0};
    double lastPosition_{0.0};
    double listenedSeconds_{0.0};
    bool submitted_{false};
};

// Plays the server has not confirmed yet. They are on disk before they are sent, so neither a server
// out of reach nor closing AIMP loses them. One "<milliseconds since 1970> <track id>" per line.
class PendingPlays {
public:
    void Open(const std::filesystem::path& path);
    void Add(const std::wstring& songId, long long playedAt);
    // Oldest first, until `send` returns false: that play stays, but behind the others, so it never holds them up.
    void Send(const std::function<bool(const std::wstring& songId, long long playedAt)>& send);

private:
    void Save() const;

    std::mutex mutex_;
    std::filesystem::path path_;
    std::deque<std::pair<long long, std::wstring>> plays_;
};

// Glue between Subsonic tracks and AIMP file info objects.
namespace PlaylistBridge {

// How a track is called in AIMP: "subsonic://<id>.<suffix>". It outlives a new password, address or format and gives
// nothing away; the player hook turns it into the stream URL when AIMP opens it.
std::wstring TrackUri(const TrackInfo& track);
// Song id of such an address or of a stream URL from version 2.0 and older, or empty for anything else.
// Called for every file AIMP touches, so it must stay cheap.
std::wstring ExtractSubsonicSongId(const std::wstring& uri);
std::wstring ExtractSubsonicSongId(IAIMPFileInfo* info);

HRESULT SetFileInfo(IAIMPCore* core, IAIMPFileInfo* info, const std::wstring& uri, const TrackInfo& track);

} // namespace PlaylistBridge
