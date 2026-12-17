#include "LibraryIndex.h"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <unordered_set>

#include <windows.h>

#include "Config.h"
#include "Diagnostics.h"
#include "SubsonicClient.h"
#include "Url.h"

namespace {

constexpr size_t kRecentAlbumCount = 50;

std::wstring ToLower(std::wstring value) {
    if (!value.empty()) {
        LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, value.data(), static_cast<int>(value.size()),
            value.data(), static_cast<int>(value.size()), nullptr, nullptr, 0);
    }
    return value;
}

bool StartsWith(const std::wstring& value, const wchar_t* prefix) {
    return value.rfind(prefix, 0) == 0;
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

template <typename T>
void RemoveDuplicateIds(std::vector<T>& items) {
    std::unordered_set<std::wstring> seen;
    items.erase(std::remove_if(items.begin(), items.end(), [&](const T& item) {
        return item.id.empty() || !seen.insert(item.id).second;
    }), items.end());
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
                AlbumInfo album;
                album.id = track.albumId;
                album.name = track.album;
                album.artist = track.albumArtist.empty() ? track.artist : track.albumArtist;
                album.artistId = track.artistId;
                album.coverArt = track.coverArt;
                album.year = track.year;
                albums.push_back(std::move(album));
            }
        }
    }
    std::sort(albums.begin(), albums.end(), [](const AlbumInfo& a, const AlbumInfo& b) {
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
    std::sort(tracks.begin(), tracks.end(), [this](const TrackInfo& a, const TrackInfo& b) {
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

    starredIds.erase(std::remove_if(starredIds.begin(), starredIds.end(), [this](const std::wstring& id) {
        return trackById_.find(id) == trackById_.end();
    }), starredIds.end());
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
            ArtistInfo artist;
            artist.id = album.artistId;
            artist.name = album.artist;
            artists.push_back(std::move(artist));
        }
        list.push_back(i);
    }
    for (auto& artist : artists) {
        auto& list = albumsByArtist_[artist.id];
        artist.albumCount = static_cast<int>(list.size());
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

std::vector<LibraryNode> LibraryIndex::ChildNodes(const std::wstring& parent) const {
    std::vector<LibraryNode> nodes;
    if (parent.empty()) {
        nodes.push_back({ NodeToken::Artists, {}, NodeImage::Artist, true });
        nodes.push_back({ NodeToken::Albums, {}, NodeImage::Disk, true });
        nodes.push_back({ NodeToken::Recent, {}, NodeImage::Calendar, true });
        nodes.push_back({ NodeToken::Genres, {}, NodeImage::Label, true });
        nodes.push_back({ NodeToken::Playlists, {}, NodeImage::Folder, true });
        nodes.push_back({ NodeToken::Starred, {}, NodeImage::Star, false });
        nodes.push_back({ NodeToken::Tracks, {}, NodeImage::Note, false });
    } else if (parent == NodeToken::Artists) {
        for (const auto& artist : artists) {
            nodes.push_back({ NodeToken::ArtistPrefix + artist.id, artist.name, NodeImage::Artist, true });
        }
    } else if (StartsWith(parent, NodeToken::ArtistPrefix)) {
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
    } else if (StartsWith(node, NodeToken::AlbumPrefix)) {
        addAlbum(node.substr(wcslen(NodeToken::AlbumPrefix)));
    } else if (StartsWith(node, NodeToken::ArtistPrefix)) {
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
    } else if (StartsWith(node, NodeToken::GenrePrefix)) {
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
    } else if (StartsWith(node, NodeToken::PlaylistPrefix)) {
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
    list.erase(std::remove_if(list.begin(), list.end(), [&](const TrackInfo* track) {
        const std::wstring& haystack = searchKeys_[static_cast<size_t>(track - tracks.data())];
        return !std::all_of(words.begin(), words.end(), [&](const std::wstring& word) {
            return haystack.find(word) != std::wstring::npos;
        });
    }), list.end());
    return list;
}

std::string LibraryIndex::ToJson() const {
    std::string out;
    out.reserve(tracks.size() * 420 + 4096);
    out += "{\"version\":2,";
    AppendString(out, "lastScan", lastScan);
    AppendNumber(out, "serverTrackCount", serverTrackCount);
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
    for (const auto& id : JsonGetStringArray(json, "starredTrackIds")) {
        index->starredIds.push_back(Utf8ToWideString(id));
    }
    index->tracks = ParseTrackArray(json, "cachedTrack");
    index->playlists = ParsePlaylistsForKey(json, "cachedPlaylist");
    index->albums = ParseAlbums(json, "cachedAlbum");

    if (JsonGetInt(json, "version").value_or(1) < 2) {
        // The 1.0.0 cache kept every track it had ever seen; "allTrackIds" is the real library.
        std::unordered_set<std::wstring> keep;
        for (const auto& id : JsonGetStringArray(json, "allTrackIds")) {
            keep.insert(Utf8ToWideString(id));
        }
        for (const auto& playlist : index->playlists) {
            keep.insert(playlist.songIds.begin(), playlist.songIds.end());
        }
        if (!keep.empty()) {
            auto& tracks = index->tracks;
            tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&](const TrackInfo& track) {
                return keep.find(track.id) == keep.end();
            }), tracks.end());
        }
    }
    index->Finalize();
    return index;
}

std::shared_ptr<LibraryIndex> FetchLibraryIndex(const SubsonicClient& client, const LibraryIndex* previous,
    bool forceFull, std::wstring* error) {
    auto fail = [&](const wchar_t* what) {
        if (error) {
            *error = client.LastError();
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
    const bool unchanged = !forceFull && scan && previous && !previous->tracks.empty() &&
        !scan->lastScan.empty() && scan->lastScan == previous->lastScan && scan->count == previous->serverTrackCount;

    if (unchanged) {
        index->tracks = previous->tracks;
        index->albums = previous->albums;
    } else {
        for (int offset = 0;; offset += pageSize) {
            const auto page = client.GetAlbumList2(L"alphabeticalByArtist", pageSize, offset);
            if (!page) {
                return fail(L"could not load the album list");
            }
            index->albums.insert(index->albums.end(), page->begin(), page->end());
            if (static_cast<int>(page->size()) < pageSize) {
                break;
            }
        }
        // An empty search returns the whole library on Navidrome and other
        // OpenSubsonic servers: a few requests instead of one per album.
        for (int offset = 0;; offset += pageSize) {
            const auto page = client.SearchSongs(L"", pageSize, offset);
            if (!page) {
                return fail(L"could not load the track list");
            }
            index->tracks.insert(index->tracks.end(), page->begin(), page->end());
            if (static_cast<int>(page->size()) < pageSize) {
                break;
            }
        }
        if (index->tracks.empty()) {
            for (const auto& album : index->albums) {
                const auto tracks = client.GetAlbumTracks(album.id);
                if (!tracks) {
                    return fail(L"could not load album tracks");
                }
                index->tracks.insert(index->tracks.end(), tracks->begin(), tracks->end());
            }
        }
    }

    auto playlists = client.GetPlaylists();
    if (!playlists) {
        return fail(L"could not load playlists");
    }
    for (auto& playlist : *playlists) {
        const auto tracks = client.GetPlaylistTracks(playlist.id);
        if (!tracks) {
            return fail(L"could not load a playlist");
        }
        playlist.songIds.clear();
        for (const auto& track : *tracks) {
            playlist.songIds.push_back(track.id);
        }
        // Finalize() drops duplicates, so this only adds tracks the library list lacks.
        index->tracks.insert(index->tracks.end(), tracks->begin(), tracks->end());
    }
    index->playlists = std::move(*playlists);

    const auto starred = client.GetStarredSongs();
    if (!starred) {
        return fail(L"could not load favorites");
    }
    for (const auto& track : *starred) {
        index->starredIds.push_back(track.id);
    }

    index->Finalize();
    LogInfo(L"Library refresh done. Full=" + std::to_wstring(unchanged ? 0 : 1) +
        L", Tracks=" + std::to_wstring(index->tracks.size()) +
        L", Albums=" + std::to_wstring(index->albums.size()) +
        L", Artists=" + std::to_wstring(index->artists.size()) +
        L", Playlists=" + std::to_wstring(index->playlists.size()) +
        L", Starred=" + std::to_wstring(index->starredIds.size()));
    return index;
}

LibraryIndexPtr LibraryStore::Get() const {
    std::lock_guard lock(mutex_);
    return index_;
}

void LibraryStore::Load(const std::wstring& cacheKey) {
    const auto path = DataDirectory() / L"cache" / L"metadata" / (cacheKey + L".json");
    std::shared_ptr<LibraryIndex> index;
    std::ifstream file(path, std::ios::binary);
    if (file) {
        std::ostringstream buffer;
        buffer << file.rdbuf();
        index = LibraryIndex::FromJson(buffer.str());
    } else {
        index = std::make_shared<LibraryIndex>();
    }
    LogInfo(L"Library cache loaded. Tracks=" + std::to_wstring(index->tracks.size()) +
        L", Albums=" + std::to_wstring(index->albums.size()) +
        L", Artists=" + std::to_wstring(index->artists.size()) +
        L", Playlists=" + std::to_wstring(index->playlists.size()));
    std::lock_guard lock(mutex_);
    path_ = path;
    cacheKey_ = cacheKey;
    index_ = std::move(index);
    json_.clear();
}

bool LibraryStore::Publish(std::shared_ptr<LibraryIndex> index, const std::wstring& cacheKey) {
    std::string json = index->ToJson();
    std::lock_guard lock(mutex_);
    if (cacheKey != cacheKey_) {
        return false;
    }
    if (json_.empty()) {
        json_ = index_->ToJson();
    }
    if (json == json_) {
        return false;
    }
    if (!path_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(path_.parent_path(), ec);
        std::filesystem::path temp = path_;
        temp += L".tmp";
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        file.write(json.data(), static_cast<std::streamsize>(json.size()));
        file.close();
        if (file) {
            std::filesystem::rename(temp, path_, ec);
        }
        if (!file || ec) {
            LogInfo(L"Library cache could not be saved to " + path_.wstring());
        }
    }
    json_ = std::move(json);
    index_ = std::move(index);
    return true;
}
