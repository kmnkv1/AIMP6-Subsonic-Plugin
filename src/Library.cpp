#include "Library.h"

#include <algorithm>
#include <chrono>
#include <format>
#include <fstream>
#include <ranges>
#include <sstream>
#include <unordered_set>
#include <utility>

#include <windows.h>

#include "Aimp.h"
#include "Client.h"
#include "Common.h"

namespace {

constexpr size_t kRecentAlbumCount = 50;

std::wstring ToLower(std::wstring value) {
    if (!value.empty()) {
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, value.data(), static_cast<int>(value.size()),
            value.data(), static_cast<int>(value.size()), nullptr, nullptr, 0);
    }
    return value;
}

std::wstring AlbumWithArtist(const AlbumInfo& album) {
    return album.artist.empty() ? album.name : album.name + L" \x2014 " + album.artist;
}

void AppendEscaped(std::string& out, const std::wstring& value) {
    out.push_back('"');
    for (const unsigned char ch : WideToUtf8(value)) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (ch < 0x20) {
                static constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[ch >> 4]);
                out.push_back(kHex[ch & 0x0F]);
            } else {
                out.push_back(static_cast<char>(ch));
            }
        }
    }
    out.push_back('"');
}

void AppendString(std::string& out, const char* key, const std::wstring& value) {
    out.append("\"").append(key).append("\":");
    AppendEscaped(out, value);
    out.push_back(',');
}

void AppendNumber(std::string& out, const char* key, long long value, bool comma = true) {
    out.append("\"").append(key).append("\":").append(std::to_string(value));
    if (comma) {
        out.push_back(',');
    }
}

void AppendStringArray(std::string& out, const char* key, const std::vector<std::wstring>& values) {
    out.append("\"").append(key).append("\":[");
    for (size_t i = 0; i < values.size(); ++i) {
        if (i > 0) {
            out.push_back(',');
        }
        AppendEscaped(out, values[i]);
    }
    out.append("],");
}

// The cache is written in order, so a load usually finds nothing to sort: one comparison per item tells.
template <typename Items, typename Less>
void SortUnlessSorted(Items& items, Less less) {
    if (!std::is_sorted(items.begin(), items.end(), less)) {
        std::sort(items.begin(), items.end(), less);
    }
}

std::wstring Counts(const LibraryIndex& index) {
    return L"Tracks=" + std::to_wstring(index.tracks.size()) + L", Albums=" + std::to_wstring(index.albums.size()) +
        L", Artists=" + std::to_wstring(index.artists.size()) + L", Playlists=" + std::to_wstring(index.playlists.size());
}

// Asks for page after page until a short one says that was all.
template <typename Items, typename FetchPage>
SubsonicClient::Result<void> FetchAllPages(Items& items, int pageSize, FetchPage fetchPage) {
    std::wstring first;
    for (int offset = 0;; offset += pageSize) {
        const auto page = fetchPage(offset);
        if (!page) {
            return std::unexpected(page.error());
        }
        if (!page->empty() && std::exchange(first, page->front().id) == page->front().id) {
            return {}; // the server does not page: it sent the same again
        }
        items.append_range(*page);
        if (static_cast<int>(page->size()) < pageSize) {
            return {};
        }
    }
}

template <typename T>
void RemoveDuplicateIds(std::vector<T>& items) {
    std::unordered_set<std::wstring> seen;
    std::erase_if(items, [&](const T& item) { return item.id.empty() || !seen.insert(item.id).second; });
}

} // namespace

int CompareText(const std::wstring& left, const std::wstring& right) {
    return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS,
        left.c_str(), static_cast<int>(left.size()), right.c_str(), static_cast<int>(right.size()),
        nullptr, nullptr, 0) - CSTR_EQUAL;
}

void LibraryIndex::Finalize() {
    RemoveDuplicateIds(tracks);
    RemoveDuplicateIds(albums);

    // Servers without getAlbumList2 data (or an old cache) still get album nodes.
    {
        std::unordered_set<std::wstring> known;
        for (const auto& album : albums) {
            known.insert(album.id);
        }
        for (const auto& track : tracks) {
            if (!track.albumId.empty() && known.insert(track.albumId).second) {
                albums.push_back({ .id = track.albumId, .name = track.album,
                    .artist = track.albumArtist.empty() ? track.artist : track.albumArtist,
                    .artistId = track.artistId, .coverArt = track.coverArt, .year = track.year });
            }
        }
    }
    SortUnlessSorted(albums, [](const AlbumInfo& a, const AlbumInfo& b) {
        const int byName = CompareText(a.name, b.name);
        return byName != 0 ? byName < 0 : a.id < b.id;
    });
    albumById_.clear();
    for (size_t i = 0; i < albums.size(); ++i) {
        albumById_[albums[i].id] = i;
    }

    for (auto& track : tracks) {
        if (track.albumArtist.empty()) {
            const AlbumInfo* album = FindAlbum(track.albumId);
            track.albumArtist = album && !album->artist.empty() ? album->artist : track.artist;
        }
        track.starred = false;
    }
    SortUnlessSorted(tracks, [this](const TrackInfo& a, const TrackInfo& b) {
        if (a.albumId != b.albumId) {
            if (const int byArtist = CompareText(a.albumArtist, b.albumArtist)) {
                return byArtist < 0;
            }
            const AlbumInfo* albumA = FindAlbum(a.albumId);
            const AlbumInfo* albumB = FindAlbum(b.albumId);
            const int yearA = albumA && albumA->year ? albumA->year : a.year;
            const int yearB = albumB && albumB->year ? albumB->year : b.year;
            if (yearA != yearB) {
                return yearA < yearB;
            }
            if (const int byAlbum = CompareText(a.album, b.album)) {
                return byAlbum < 0;
            }
            return a.albumId < b.albumId;
        }
        if (a.discNumber != b.discNumber) {
            return a.discNumber < b.discNumber;
        }
        if (a.trackNumber != b.trackNumber) {
            return a.trackNumber < b.trackNumber;
        }
        const int byTitle = CompareText(a.title, b.title);
        return byTitle != 0 ? byTitle < 0 : a.id < b.id;
    });

    trackById_.clear();
    tracksByAlbum_.clear();
    searchKeys_.clear();
    searchKeys_.reserve(tracks.size());
    std::unordered_set<std::wstring> genreSet;
    for (size_t i = 0; i < tracks.size(); ++i) {
        const TrackInfo& track = tracks[i];
        trackById_[track.id] = i;
        if (!track.albumId.empty()) {
            tracksByAlbum_[track.albumId].push_back(i);
        }
        if (!track.genre.empty()) {
            genreSet.insert(track.genre);
        }
        searchKeys_.push_back(ToLower(track.title + L'\n' + track.artist + L'\n' + track.album + L'\n' +
            track.albumArtist + L'\n' + track.genre));
    }
    genres.assign(genreSet.begin(), genreSet.end());
    std::sort(genres.begin(), genres.end(), [](const std::wstring& a, const std::wstring& b) {
        return CompareText(a, b) < 0;
    });

    std::erase_if(starredIds, [this](const std::wstring& id) { return !trackById_.contains(id); });
    for (const auto& id : starredIds) {
        tracks[trackById_[id]].starred = true;
    }

    artists.clear();
    albumsByArtist_.clear();
    for (size_t i = 0; i < albums.size(); ++i) {
        const AlbumInfo& album = albums[i];
        if (album.artistId.empty()) {
            continue;
        }
        auto& list = albumsByArtist_[album.artistId];
        if (list.empty()) {
            artists.push_back({ album.artistId, album.artist });
        }
        list.push_back(i);
    }
    for (auto& [artistId, list] : albumsByArtist_) {
        std::stable_sort(list.begin(), list.end(), [this](size_t a, size_t b) {
            return albums[a].year < albums[b].year;
        });
    }
    std::sort(artists.begin(), artists.end(), [](const ArtistInfo& a, const ArtistInfo& b) {
        const int byName = CompareText(a.name, b.name);
        return byName != 0 ? byName < 0 : a.id < b.id;
    });

    recentAlbums_.clear();
    for (size_t i = 0; i < albums.size(); ++i) {
        if (!albums[i].created.empty()) {
            recentAlbums_.push_back(i);
        }
    }
    // ISO-8601 timestamps order correctly as plain strings.
    std::stable_sort(recentAlbums_.begin(), recentAlbums_.end(), [this](size_t a, size_t b) {
        return albums[a].created > albums[b].created;
    });
    if (recentAlbums_.size() > kRecentAlbumCount) {
        recentAlbums_.resize(kRecentAlbumCount);
    }
}

const TrackInfo* LibraryIndex::FindTrack(const std::wstring& id) const {
    const auto it = trackById_.find(id);
    return it != trackById_.end() ? &tracks[it->second] : nullptr;
}

const AlbumInfo* LibraryIndex::FindAlbum(const std::wstring& id) const {
    const auto it = albumById_.find(id);
    return it != albumById_.end() ? &albums[it->second] : nullptr;
}

void LibraryIndex::SetRating(const std::wstring& id, int rating) {
    if (const auto it = trackById_.find(id); it != trackById_.end()) {
        tracks[it->second].rating = rating;
    }
}

std::vector<LibraryNode> LibraryIndex::ChildNodes(const std::wstring& parent) const {
    std::vector<LibraryNode> nodes;
    if (parent.empty()) {
        nodes = {
            { NodeToken::Artists, {}, NodeImage::Artist, true },
            { NodeToken::Albums, {}, NodeImage::Disk, true },
            { NodeToken::Recent, {}, NodeImage::Calendar, true },
            { NodeToken::Genres, {}, NodeImage::Label, true },
            { NodeToken::Playlists, {}, NodeImage::Folder, true },
            { NodeToken::Starred, {}, NodeImage::Star, false },
            { NodeToken::Tracks, {}, NodeImage::Note, false },
        };
    } else if (parent == NodeToken::Artists) {
        for (const auto& artist : artists) {
            nodes.push_back({ NodeToken::ArtistPrefix + artist.id, artist.name, NodeImage::Artist, true });
        }
    } else if (parent.starts_with(NodeToken::ArtistPrefix)) {
        const auto it = albumsByArtist_.find(parent.substr(wcslen(NodeToken::ArtistPrefix)));
        if (it != albumsByArtist_.end()) {
            for (const size_t i : it->second) {
                const AlbumInfo& album = albums[i];
                nodes.push_back({ NodeToken::AlbumPrefix + album.id,
                    album.year > 0 ? std::to_wstring(album.year) + L" \x2014 " + album.name : album.name,
                    NodeImage::Disk, false });
            }
        }
    } else if (parent == NodeToken::Albums) {
        for (const auto& album : albums) {
            nodes.push_back({ NodeToken::AlbumPrefix + album.id, AlbumWithArtist(album), NodeImage::Disk, false });
        }
    } else if (parent == NodeToken::Recent) {
        for (const size_t i : recentAlbums_) {
            nodes.push_back({ NodeToken::AlbumPrefix + albums[i].id, AlbumWithArtist(albums[i]), NodeImage::Disk, false });
        }
    } else if (parent == NodeToken::Genres) {
        for (const auto& genre : genres) {
            nodes.push_back({ NodeToken::GenrePrefix + genre, genre, NodeImage::Label, false });
        }
    } else if (parent == NodeToken::Playlists) {
        for (const auto& playlist : playlists) {
            nodes.push_back({ NodeToken::PlaylistPrefix + playlist.id, playlist.name, NodeImage::Note, false });
        }
    }
    return nodes;
}

std::vector<const TrackInfo*> LibraryIndex::NodeTracks(const std::wstring& node) const {
    std::vector<const TrackInfo*> result;
    auto addAlbum = [&](const std::wstring& albumId) {
        const auto it = tracksByAlbum_.find(albumId);
        if (it != tracksByAlbum_.end()) {
            for (const size_t i : it->second) {
                result.push_back(&tracks[i]);
            }
        }
    };
    auto addIds = [&](const std::vector<std::wstring>& ids) {
        for (const auto& id : ids) {
            if (const TrackInfo* track = FindTrack(id)) {
                result.push_back(track);
            }
        }
    };

    if (node == NodeToken::Tracks || node == NodeToken::Artists || node == NodeToken::Albums || node == NodeToken::Genres) {
        result.reserve(tracks.size());
        for (const auto& track : tracks) {
            result.push_back(&track);
        }
    } else if (node.starts_with(NodeToken::AlbumPrefix)) {
        addAlbum(node.substr(wcslen(NodeToken::AlbumPrefix)));
    } else if (node.starts_with(NodeToken::ArtistPrefix)) {
        const auto it = albumsByArtist_.find(node.substr(wcslen(NodeToken::ArtistPrefix)));
        if (it != albumsByArtist_.end()) {
            for (const size_t i : it->second) {
                addAlbum(albums[i].id);
            }
        }
    } else if (node == NodeToken::Recent) {
        for (const size_t i : recentAlbums_) {
            addAlbum(albums[i].id);
        }
    } else if (node.starts_with(NodeToken::GenrePrefix)) {
        const std::wstring genre = node.substr(wcslen(NodeToken::GenrePrefix));
        for (const auto& track : tracks) {
            if (track.genre == genre) {
                result.push_back(&track);
            }
        }
    } else if (node == NodeToken::Playlists) {
        for (const auto& playlist : playlists) {
            addIds(playlist.songIds);
        }
    } else if (node.starts_with(NodeToken::PlaylistPrefix)) {
        const std::wstring id = node.substr(wcslen(NodeToken::PlaylistPrefix));
        for (const auto& playlist : playlists) {
            if (playlist.id == id) {
                addIds(playlist.songIds);
            }
        }
    } else if (node == NodeToken::Starred) {
        addIds(starredIds);
    }
    return result;
}

std::vector<const TrackInfo*> LibraryIndex::Search(std::vector<const TrackInfo*> list, const std::wstring& query) const {
    std::vector<std::wstring> words;
    std::wistringstream stream(ToLower(query));
    for (std::wstring word; stream >> word;) {
        words.push_back(std::move(word));
    }
    if (words.empty()) {
        return list;
    }
    std::erase_if(list, [&](const TrackInfo* track) {
        const std::wstring& haystack = searchKeys_[static_cast<size_t>(track - tracks.data())];
        return !std::all_of(words.begin(), words.end(), [&](const std::wstring& word) {
            return haystack.contains(word);
        });
    });
    return list;
}

std::string LibraryIndex::ToJson() const {
    std::string out;
    out.reserve(tracks.size() * 420 + 4096);
    out += "{\"version\":2,";
    AppendString(out, "lastScan", lastScan);
    AppendNumber(out, "serverTrackCount", serverTrackCount);
    AppendNumber(out, "loadedHour", loadedHour);
    AppendStringArray(out, "starredTrackIds", starredIds);
    out += "\"cachedTrack\":[";
    for (size_t i = 0; i < tracks.size(); ++i) {
        const TrackInfo& track = tracks[i];
        out += i > 0 ? ",{" : "{";
        AppendString(out, "id", track.id);
        AppendString(out, "title", track.title);
        AppendString(out, "artist", track.artist);
        AppendString(out, "album", track.album);
        AppendString(out, "albumArtist", track.albumArtist);
        AppendString(out, "artistId", track.artistId);
        AppendString(out, "albumId", track.albumId);
        AppendString(out, "coverArt", track.coverArt);
        AppendString(out, "genre", track.genre);
        AppendString(out, "suffix", track.suffix);
        AppendString(out, "created", track.created);
        AppendNumber(out, "bitRate", track.bitRate);
        AppendNumber(out, "duration", track.durationSeconds);
        AppendNumber(out, "year", track.year);
        AppendNumber(out, "track", track.trackNumber);
        AppendNumber(out, "discNumber", track.discNumber);
        AppendNumber(out, "userRating", track.rating);
        AppendNumber(out, "playCount", track.playCount);
        AppendString(out, "played", track.played);
        if (track.trackGain || track.albumGain) {
            out += "\"replayGain\":{";
            const char* comma = "";
            for (const auto& [key, value] : { std::pair("trackGain", track.trackGain), { "trackPeak", track.trackPeak },
                    { "albumGain", track.albumGain }, { "albumPeak", track.albumPeak } }) {
                if (value) {
                    out += std::format("{}\"{}\":{}", std::exchange(comma, ","), key, *value);
                }
            }
            out += "},";
        }
        AppendNumber(out, "size", track.size, false);
        out += "}";
    }
    out += "],\"cachedPlaylist\":[";
    for (size_t i = 0; i < playlists.size(); ++i) {
        const PlaylistInfo& playlist = playlists[i];
        out += i > 0 ? ",{" : "{";
        AppendString(out, "id", playlist.id);
        AppendString(out, "name", playlist.name);
        AppendString(out, "owner", playlist.owner);
        AppendStringArray(out, "songIds", playlist.songIds);
        AppendNumber(out, "songCount", playlist.songCount);
        AppendNumber(out, "duration", playlist.durationSeconds, false);
        out += "}";
    }
    out += "],\"cachedAlbum\":[";
    for (size_t i = 0; i < albums.size(); ++i) {
        const AlbumInfo& album = albums[i];
        out += i > 0 ? ",{" : "{";
        AppendString(out, "id", album.id);
        AppendString(out, "name", album.name);
        AppendString(out, "artist", album.artist);
        AppendString(out, "artistId", album.artistId);
        AppendString(out, "coverArt", album.coverArt);
        AppendString(out, "genre", album.genre);
        AppendString(out, "created", album.created);
        AppendNumber(out, "songCount", album.songCount);
        AppendNumber(out, "duration", album.durationSeconds);
        AppendNumber(out, "year", album.year, false);
        out += "}";
    }
    out += "]}";
    return out;
}

std::shared_ptr<LibraryIndex> LibraryIndex::FromJson(const std::string& json) {
    auto index = std::make_shared<LibraryIndex>();
    index->lastScan = Utf8ToWideString(JsonGetString(json, "lastScan").value_or(""));
    index->serverTrackCount = JsonGetInt(json, "serverTrackCount").value_or(0);
    index->loadedHour = JsonGetInt(json, "loadedHour").value_or(0);
    index->starredIds = JsonGetStringArray(json, "starredTrackIds") | std::views::transform(Utf8ToWideString) |
        std::ranges::to<std::vector>();
    index->tracks = ParseTrackArray(json, "cachedTrack");
    index->playlists = ParsePlaylists(json, "cachedPlaylist");
    index->albums = ParseAlbums(json, "cachedAlbum");

    if (JsonGetInt(json, "version").value_or(1) < 2) {
        // The 1.0.0 cache kept every track it had ever seen; "allTrackIds" is the real library.
        auto keep = JsonGetStringArray(json, "allTrackIds") | std::views::transform(Utf8ToWideString) |
            std::ranges::to<std::unordered_set>();
        for (const auto& playlist : index->playlists) {
            keep.insert_range(playlist.songIds);
        }
        if (!keep.empty()) {
            std::erase_if(index->tracks, [&](const TrackInfo& track) { return !keep.contains(track.id); });
        }
    }
    index->Finalize();
    return index;
}

std::shared_ptr<LibraryIndex> FetchLibraryIndex(const SubsonicClient& client, const LibraryIndex* previous,
    bool forceFull, std::wstring* error) {
    auto fail = [&](const wchar_t* what, const std::wstring& why) {
        if (error) {
            *error = why;
        }
        LogInfo(std::wstring(L"Library refresh failed: ") + what);
        return nullptr;
    };

    auto index = std::make_shared<LibraryIndex>();
    const int pageSize = client.LibraryPageSize();

    // Optional call: old servers may lack it, then every refresh is a full one.
    const auto scan = client.GetScanStatus();
    if (scan) {
        index->lastScan = scan->lastScan;
        index->serverTrackCount = scan->count;
    }
    // Ratings and play counts change without a scan, so everything is loaded anew once a day.
    const int hour = static_cast<int>(std::chrono::duration_cast<std::chrono::hours>(std::chrono::system_clock::now().time_since_epoch()).count());
    const bool unchanged = !forceFull && scan && previous && !previous->tracks.empty() && std::abs(hour - previous->loadedHour) < 24 &&
        !scan->lastScan.empty() && scan->lastScan == previous->lastScan && scan->count == previous->serverTrackCount;

    if (unchanged) {
        index->tracks = previous->tracks;
        index->albums = previous->albums;
        index->loadedHour = previous->loadedHour;
    } else {
        index->loadedHour = hour;
        if (const auto loaded = FetchAllPages(index->albums, pageSize, [&](int offset) {
                return client.GetAlbumList2(L"alphabeticalByArtist", pageSize, offset); }); !loaded) {
            return fail(L"could not load the album list", loaded.error());
        }
        // An empty search returns the whole library on Navidrome and other
        // OpenSubsonic servers: a few requests instead of one per album.
        if (const auto loaded = FetchAllPages(index->tracks, pageSize, [&](int offset) {
                return client.SearchSongs(L"", pageSize, offset); }); !loaded) {
            return fail(L"could not load the track list", loaded.error());
        }
        if (index->tracks.empty()) {
            for (const auto& album : index->albums) {
                const auto tracks = client.GetAlbumTracks(album.id);
                if (!tracks) {
                    return fail(L"could not load album tracks", tracks.error());
                }
                index->tracks.append_range(*tracks);
            }
        }
    }

    auto playlists = client.GetPlaylists();
    if (!playlists) {
        return fail(L"could not load playlists", playlists.error());
    }
    for (auto& playlist : *playlists) {
        const auto tracks = client.GetPlaylistTracks(playlist.id);
        if (!tracks) {
            return fail(L"could not load a playlist", tracks.error());
        }
        playlist.songIds = *tracks | std::views::transform(&TrackInfo::id) | std::ranges::to<std::vector>();
        // Finalize() drops duplicates, so this only adds tracks the library list lacks.
        index->tracks.append_range(*tracks);
    }
    index->playlists = std::move(*playlists);

    const auto starred = client.GetStarredSongs();
    if (!starred) {
        return fail(L"could not load favorites", starred.error());
    }
    index->starredIds = *starred | std::views::transform(&TrackInfo::id) | std::ranges::to<std::vector>();

    index->Finalize();
    LogInfo(L"Library refresh done. Full=" + std::to_wstring(unchanged ? 0 : 1) + L", " + Counts(*index) +
        L", Starred=" + std::to_wstring(index->starredIds.size()));
    return index;
}

LibraryIndexPtr LibraryStore::Get() const {
    std::lock_guard lock(mutex_);
    return index_;
}

void LibraryStore::Load(const std::wstring& cacheKey) {
    const auto path = DataDirectory() / L"cache" / L"metadata" / (cacheKey + L".json");
    auto index = LibraryIndex::FromJson(ReadFile(path)); // no file, no tracks
    LogInfo(L"Library cache loaded. " + Counts(*index));
    std::lock_guard lock(mutex_);
    path_ = path;
    cacheKey_ = cacheKey;
    index_ = std::move(index);
}

bool LibraryStore::Publish(std::shared_ptr<LibraryIndex> index, const std::wstring& cacheKey) {
    LibraryIndexPtr current;
    std::filesystem::path path;
    {
        std::lock_guard lock(mutex_);
        if (cacheKey != cacheKey_) {
            return false;
        }
        current = index_;
        path = path_;
    }
    // Compared and saved outside the lock, so nobody who reads the index waits for the disk.
    const std::string json = index->ToJson();
    if (json == current->ToJson()) {
        return false;
    }
    if (!path.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        std::filesystem::path temp = path;
        temp += L".tmp";
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        file.write(json.data(), static_cast<std::streamsize>(json.size()));
        file.close();
        if (file) {
            std::filesystem::rename(temp, path, ec);
        }
        if (!file || ec) {
            LogInfo(L"Library cache could not be saved to " + path.wstring());
        }
    }
    std::lock_guard lock(mutex_);
    if (cacheKey != cacheKey_) {
        return false;
    }
    index_ = std::move(index);
    return true;
}

namespace {

// A job that throws is logged and dropped; the worker goes on with the next one.
void RunGuarded(const std::function<void()>& job) noexcept {
    try {
        job();
    } catch (...) {
        LogCurrentException("worker job");
    }
}

} // namespace

void Worker::Start(std::function<void()> tick, std::chrono::seconds interval) {
    tick_ = std::move(tick);
    interval_ = interval;
    thread_ = std::thread([this] { Run(); });
}

void Worker::Post(std::function<void()> job) {
    {
        std::lock_guard lock(mutex_);
        if (stopping_) {
            return;
        }
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}

void Worker::Stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        jobs_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Worker::Run() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        if (jobs_.empty()) {
            const bool woken = wake_.wait_for(lock, interval_, [this] { return stopping_ || !jobs_.empty(); });
            if (!woken && tick_) {
                lock.unlock();
                RunGuarded(tick_);
                lock.lock();
            }
            continue;
        }
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();
        RunGuarded(job);
        lock.lock();
    }
}

void PlaybackTracker::OnTrackStarted(const std::wstring& songId, double durationSeconds, double positionSeconds) {
    if (songId == songId_) {
        // AIMP reports the same track more than once (stream start, then file info).
        if (durationSeconds > 0.0) {
            durationSeconds_ = durationSeconds;
        }
        return;
    }
    songId_ = songId;
    durationSeconds_ = durationSeconds;
    lastPosition_ = positionSeconds;
    listenedSeconds_ = 0.0;
    submitted_ = false;
    if (!songId_.empty() && sender_) {
        sender_(songId_, false);
    }
}

void PlaybackTracker::OnPosition(double positionSeconds, double durationSeconds) {
    if (songId_.empty() || submitted_) {
        return;
    }
    if (durationSeconds > 0.0) {
        durationSeconds_ = durationSeconds;
    }
    // Position updates arrive about once a second; a bigger jump is a seek, not listening.
    const double step = positionSeconds - lastPosition_;
    lastPosition_ = positionSeconds;
    if (step > 0.0 && step <= 3.0) {
        listenedSeconds_ += step;
    }
    if (listenedSeconds_ >= Threshold(durationSeconds_)) {
        submitted_ = true;
        if (sender_) {
            sender_(songId_, true);
        }
    }
}

void PlaybackTracker::OnTrackEnded() {
    songId_.clear();
}

double PlaybackTracker::Threshold(double durationSeconds) {
    return durationSeconds > 0.0 ? std::min(240.0, durationSeconds / 2.0) : 240.0;
}

void PendingPlays::Open(const std::filesystem::path& path) {
    std::lock_guard lock(mutex_);
    path_ = path;
    plays_.clear();
    std::istringstream lines(ReadFile(path));
    long long playedAt = 0;
    std::string id;
    while (lines >> playedAt >> std::ws && std::getline(lines, id)) {
        plays_.emplace_back(playedAt, Utf8ToWideString(id));
    }
}

void PendingPlays::Add(const std::wstring& songId, long long playedAt) {
    std::lock_guard lock(mutex_);
    plays_.emplace_back(playedAt, songId);
    Save();
}

void PendingPlays::Send(const std::function<bool(const std::wstring& songId, long long playedAt)>& send) {
    for (;;) {
        std::unique_lock lock(mutex_);
        if (plays_.empty()) {
            return;
        }
        const auto play = plays_.front();
        lock.unlock(); // nobody waits for the network
        const bool sent = send(play.second, play.first);
        lock.lock();
        if (!plays_.empty() && plays_.front() == play) { // unless another account was opened meanwhile
            plays_.pop_front();
            if (!sent) {
                plays_.push_back(play);
            }
            Save();
        }
        if (!sent) {
            return;
        }
    }
}

void PendingPlays::Save() const {
    std::error_code ec;
    if (plays_.empty()) {
        std::filesystem::remove(path_, ec);
        return;
    }
    std::filesystem::create_directories(path_.parent_path(), ec);
    std::filesystem::path temp = path_;
    temp += L".tmp";
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    for (const auto& [playedAt, id] : plays_) {
        file << playedAt << ' ' << WideToUtf8(id) << '\n';
    }
    file.close();
    if (file) {
        std::filesystem::rename(temp, path_, ec);
    }
}

namespace PlaylistBridge {

constexpr std::wstring_view kScheme = L"subsonic://";

std::wstring TrackUri(const TrackInfo& track) {
    return std::wstring(kScheme) + UrlEncode(track.id) + L"." + track.suffix;
}

std::wstring ExtractSubsonicSongId(const std::wstring& uri) {
    if (uri.starts_with(kScheme)) {
        return UrlDecode(uri.substr(kScheme.size(), uri.rfind(L'.') - kScheme.size()));
    }
    const size_t stream = uri.find(L"/rest/stream");
    if (stream == std::wstring::npos) {
        return {};
    }
    // The id is its own query parameter: "?id=" or "&id=".
    size_t pos = uri.find(L'?', stream);
    while (pos != std::wstring::npos && pos + 1 < uri.size()) {
        if (uri.compare(pos + 1, 3, L"id=") == 0) {
            const size_t start = pos + 4;
            const size_t end = uri.find(L'&', start);
            return UrlDecode(uri.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        }
        pos = uri.find(L'&', pos + 1);
    }
    return {};
}

std::wstring ExtractSubsonicSongId(IAIMPFileInfo* info) {
    return ExtractSubsonicSongId(PropertyString(info, AIMP_FILEINFO_PROPID_FILENAME));
}

HRESULT SetFileInfo(IAIMPCore* core, IAIMPFileInfo* info, const std::wstring& uri, const TrackInfo& track) {
    if (!info) {
        return E_POINTER;
    }
    const auto number = [](int value) { return value > 0 ? std::to_wstring(value) : std::wstring(); };
    const std::pair<int, std::wstring> texts[] = {
        { AIMP_FILEINFO_PROPID_FILENAME, uri },
        { AIMP_FILEINFO_PROPID_TITLE, track.title },
        { AIMP_FILEINFO_PROPID_ARTIST, track.artist },
        { AIMP_FILEINFO_PROPID_ALBUM, track.album },
        { AIMP_FILEINFO_PROPID_ALBUMARTIST, track.albumArtist },
        { AIMP_FILEINFO_PROPID_GENRE, track.genre },
        { AIMP_FILEINFO_PROPID_DATE, number(track.year) },
        { AIMP_FILEINFO_PROPID_TRACKNUMBER, number(track.trackNumber) },
        { AIMP_FILEINFO_PROPID_DISKNUMBER, number(track.discNumber) },
    };
    for (const auto& [id, text] : texts) {
        if (!text.empty()) {
            SetPropertyString(core, info, id, text);
        }
    }
    if (track.durationSeconds > 0) {
        info->SetValueAsFloat(AIMP_FILEINFO_PROPID_DURATION, track.durationSeconds);
    }
    if (track.size > 0) {
        info->SetValueAsInt64(AIMP_FILEINFO_PROPID_FILESIZE, track.size);
    }
    if (track.bitRate > 0) {
        info->SetValueAsInt32(AIMP_FILEINFO_PROPID_BITRATE, track.bitRate);
    }
    for (const auto& [id, value] : { std::pair(AIMP_FILEINFO_PROPID_TRACKGAIN, track.trackGain), { AIMP_FILEINFO_PROPID_TRACKPEAK, track.trackPeak },
            { AIMP_FILEINFO_PROPID_ALBUMGAIN, track.albumGain }, { AIMP_FILEINFO_PROPID_ALBUMPEAK, track.albumPeak } }) {
        if (value) {
            info->SetValueAsFloat(id, *value);
        }
    }
    return S_OK;
}

} // namespace PlaylistBridge
