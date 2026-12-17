#pragma once

#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "SimpleJson.h"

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

    // Sorts, fills gaps and builds the lookups below. Call once after filling the vectors.
    void Finalize();

    const TrackInfo* FindTrack(const std::wstring& id) const;
    const AlbumInfo* FindAlbum(const std::wstring& id) const;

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
    // current one, or if another account was loaded meanwhile: then nothing is
    // written and nobody needs to be notified.
    bool Publish(std::shared_ptr<LibraryIndex> index, const std::wstring& cacheKey);

private:
    mutable std::mutex mutex_;
    LibraryIndexPtr index_{std::make_shared<LibraryIndex>()};
    std::filesystem::path path_;
    std::wstring cacheKey_;
    std::string json_;
};

int CompareText(const std::wstring& left, const std::wstring& right);
