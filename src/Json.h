#pragma once

#include <optional>
#include <string>
#include <vector>

struct TrackInfo {
    std::wstring id;
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    std::wstring albumArtist;
    std::wstring artistId;
    std::wstring albumId;
    std::wstring coverArt;
    std::wstring genre;
    std::wstring suffix;
    std::wstring created; // ISO-8601 timestamp as sent by the server
    int bitRate{0};
    int durationSeconds{0};
    int year{0};
    int trackNumber{0};
    int discNumber{0};
    int rating{0};
    long long size{0};
    bool starred{false};
};

struct PlaylistInfo {
    std::wstring id;
    std::wstring name;
    std::wstring owner;
    std::vector<std::wstring> songIds;
    int songCount{0};
    int durationSeconds{0};
};

struct ArtistInfo {
    std::wstring id;
    std::wstring name;
};

struct AlbumInfo {
    std::wstring id;
    std::wstring name;
    std::wstring artist;
    std::wstring artistId;
    std::wstring coverArt;
    std::wstring genre;
    std::wstring created;
    int songCount{0};
    int durationSeconds{0};
    int year{0};
};

std::optional<std::string> JsonGetString(const std::string& objectText, const std::string& key);
std::optional<int> JsonGetInt(const std::string& objectText, const std::string& key);
std::vector<std::string> JsonGetStringArray(const std::string& objectText, const std::string& key);
// The objects stored under `key`, each as its own JSON text.
std::vector<std::string> JsonGetObjects(const std::string& json, const std::string& key);
std::vector<TrackInfo> ParseTrackArray(const std::string& json, const std::string& key);
std::vector<TrackInfo> ParseAlbumTracks(const std::string& json);
std::vector<PlaylistInfo> ParsePlaylists(const std::string& json, const std::string& key);
std::vector<AlbumInfo> ParseAlbums(const std::string& json, const std::string& key);
