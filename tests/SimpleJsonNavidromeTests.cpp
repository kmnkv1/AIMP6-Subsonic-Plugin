#include <iostream>
#include <string>

#include "Json.h"

// Dry parser tests using Navidrome/OpenSubsonic shaped responses. Navidrome
// repeats keys per index group and nests objects/arrays (genres, artists,
// replayGain, releaseDate, ...) inside entries, which the parser must handle.

namespace {

bool g_ok = true;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << "\n";
        g_ok = false;
    }
}

void TestSingleSongWithNestedOpenSubsonicFields() {
    const std::string json = R"({"subsonic-response":{"status":"ok",
        "song":{"id":"s1","parent":"al1","isDir":false,"title":"Tarkan Song",
            "album":"Karma","artist":"Tarkan","track":5,"year":2001,"genre":"Pop",
            "coverArt":"mf-s1","size":9016839,"contentType":"audio/flac","suffix":"flac",
            "duration":251,"bitRate":287,"path":"Tarkan/Karma/05.flac",
            "discNumber":1,"created":"2024-01-01T00:00:00Z","albumId":"al1","artistId":"a9",
            "type":"music","userRating":4,"starred":"2024-05-01T10:00:00Z",
            "bpm":0,"comment":"","sortName":"tarkan song","mediaType":"song",
            "musicBrainzId":"11111111-2222-3333-4444-555555555555",
            "genres":[{"name":"Pop"},{"name":"World"}],
            "replayGain":{"trackGain":-6.62,"trackPeak":1,"albumGain":-7.1,"albumPeak":1},
            "channelCount":2,"samplingRate":44100,
            "artists":[{"id":"a9","name":"Tarkan"}],
            "displayArtist":"Tarkan",
            "albumArtists":[{"id":"a9","name":"Tarkan"}],
            "displayAlbumArtist":"Tarkan",
            "contributors":[{"role":"composer","artist":{"id":"zz","name":"Nested Composer"}}],
            "displayComposer":"Nested Composer","moods":[],
            "explicitStatus":""}}})";

    const auto tracks = ParseTrackArray(json, "song");
    Expect(tracks.size() == 1, "getSong with nested arrays must yield exactly one track");
    if (tracks.size() == 1) {
        const auto& track = tracks.front();
        Expect(track.id == L"s1", "song id read from the top level, not a nested object");
        Expect(track.title == L"Tarkan Song", "song title parsed");
        Expect(track.artist == L"Tarkan", "song artist read from the legacy string field");
        Expect(track.albumArtist == L"Tarkan", "OpenSubsonic album artist parsed before playback");
        Expect(track.trackNumber == 5 && track.discNumber == 1, "track and disc numbers parsed");
        Expect(track.artistId == L"a9", "song artistId parsed");
        Expect(track.albumId == L"al1", "song albumId parsed");
        Expect(track.year == 2001, "song year parsed");
        Expect(track.durationSeconds == 251, "song duration parsed");
        Expect(track.suffix == L"flac", "song suffix parsed");
        Expect(track.rating == 4, "song userRating parsed");
        Expect(track.starred, "song starred timestamp detected");
    }
}

void TestCompilationCredits() {
    const auto albumTracks = ParseAlbumTracks(R"({"subsonic-response":{"album":{
        "id":"al1","artist":"Various Artists","song":[
            {"id":"s1","artist":"Guest","track":10},
            {"id":"s2","albumArtist":"Explicit credit","track":2}]}}})");
    Expect(albumTracks.size() == 2 && albumTracks[0].albumArtist == L"Various Artists" &&
        albumTracks[0].artist == L"Guest" && albumTracks[0].trackNumber == 10 &&
        albumTracks[1].albumArtist == L"Explicit credit" && albumTracks[1].trackNumber == 2,
        "classic getAlbum supplies the album credit only on tracks missing it");
    const auto tracks = ParseTrackArray(R"({"song":[
        {"id":"1","artist":"Guest","displayAlbumArtist":"A feat. B",
         "albumArtists":[{"name":"A"},{"name":"B"}],"track":10},
        {"id":"2","artist":"Solo","displayAlbumArtist":"",
         "albumArtists":[{"name":"A"},{},{"name":"B"}],"track":2},
        {"id":"3","albumArtist":"Cached credit"},
        {"id":"4","artist":"Guest only"}]})", "song");
    Expect(tracks.size() == 4, "all compilation tracks parsed");
    if (tracks.size() == 4) {
        Expect(tracks[0].albumArtist == L"A feat. B", "preserve formatted album credit");
        Expect(tracks[1].albumArtist == L"A; B", "use named album artists in server order");
        Expect(tracks[2].albumArtist == L"Cached credit", "older cache credit preserved");
        Expect(tracks[3].albumArtist.empty(), "never infer album artist from a song performer");
    }
}

void TestAlbumListWithNestedReleaseDates() {
    const std::string json = R"({"subsonic-response":{"status":"ok",
        "albumList2":{"album":[
            {"id":"al1","parent":"a1","isDir":true,"title":"Pump","name":"Pump","album":"Pump",
             "artist":"Aerosmith","year":1989,"genre":"Rock","coverArt":"al-al1",
             "duration":2887,"created":"2024-01-01T00:00:00Z","artistId":"a1","songCount":10,
             "isVideo":false,"bpm":0,"mediaType":"album",
             "musicBrainzId":"","genres":[{"name":"Rock"}],
             "replayGain":{},"channelCount":0,"samplingRate":0,
             "artists":[{"id":"a1","name":"Aerosmith"}],"displayArtist":"Aerosmith",
             "explicitStatus":"","version":"Remastered",
             "originalReleaseDate":{"year":1989,"month":9,"day":12},
             "releaseDate":{"year":2019,"month":8,"day":23},
             "isCompilation":false,"sortName":"pump",
             "discTitles":[{"disc":1,"title":""}]},
            {"id":"al2","name":"Sea Change","artist":"Beck","artistId":"b1","coverArt":"al-al2",
             "songCount":12,"duration":3120,"year":2002,"genre":"Folk",
             "releaseDate":{"year":2002,"month":9,"day":24}}
        ]}}})";

    const auto albums = ParseAlbums(json, "album");
    Expect(albums.size() == 2, "albumList2 albums parsed");
    if (albums.size() == 2) {
        Expect(albums[0].id == L"al1", "album id parsed");
        Expect(albums[0].name == L"Pump", "album name parsed");
        Expect(albums[0].year == 1989, "album year must come from the top-level field, not releaseDate");
        Expect(albums[0].artist == L"Aerosmith", "album artist parsed");
        Expect(albums[0].songCount == 10, "album songCount parsed");
        Expect(albums[1].year == 2002, "second album year parsed");
    }
}

void TestArtistAlbums() {
    const std::string json = R"({"subsonic-response":{"status":"ok",
        "artist":{"id":"a1","name":"Aerosmith","coverArt":"ar-a1","albumCount":2,
            "artistImageUrl":"https://x/a1",
            "album":[
                {"id":"al1","name":"Pump","artist":"Aerosmith","artistId":"a1",
                 "coverArt":"al-al1","songCount":10,"duration":2887,"year":1989,"genre":"Rock",
                 "genres":[{"name":"Rock"}],"artists":[{"id":"a1","name":"Aerosmith"}]},
                {"id":"al3","name":"Get a Grip","artist":"Aerosmith","artistId":"a1",
                 "coverArt":"al-al3","songCount":14,"duration":3700,"year":1993,"genre":"Rock"}
            ]}}})";

    const auto albums = ParseAlbums(json, "album");
    Expect(albums.size() == 2, "getArtist albums parsed");
    if (albums.size() == 2) {
        Expect(albums[0].id == L"al1" && albums[1].id == L"al3", "getArtist album ids parsed");
    }
}

void TestStarred2() {
    const std::string json = R"({"subsonic-response":{"status":"ok",
        "starred2":{
            "artist":[{"id":"a1","name":"Aerosmith"}],
            "album":[{"id":"al1","name":"Pump","artist":"Aerosmith","artistId":"a1"}],
            "song":[
                {"id":"s1","title":"Janie","album":"Pump","artist":"Aerosmith",
                 "albumId":"al1","artistId":"a1","duration":250,"suffix":"mp3",
                 "starred":"2024-05-01T10:00:00Z","genres":[{"name":"Rock"}]},
                {"id":"s2","title":"Loser","album":"Mellow Gold","artist":"Beck",
                 "albumId":"al9","artistId":"b1","duration":234,"suffix":"ogg",
                 "starred":"2024-06-01T10:00:00Z"}
            ]}}})";

    const auto tracks = ParseTrackArray(json, "song");
    Expect(tracks.size() == 2, "getStarred2 songs parsed");
    if (tracks.size() == 2) {
        Expect(tracks[0].id == L"s1" && tracks[1].id == L"s2", "starred song ids parsed");
        Expect(tracks[0].starred && tracks[1].starred, "starred timestamps detected");
    }
}

void TestPlaylistEntries() {
    const std::string json = R"({"subsonic-response":{"status":"ok",
        "playlist":{"id":"pl1","name":"Favorites","owner":"akin","public":false,
            "songCount":2,"duration":485,"created":"2024-01-01T00:00:00Z",
            "changed":"2024-06-01T00:00:00Z","coverArt":"pl-pl1",
            "entry":[
                {"id":"s1","title":"Janie","artist":"Aerosmith","album":"Pump",
                 "albumId":"al1","artistId":"a1","duration":250,"suffix":"mp3",
                 "replayGain":{"trackGain":-5.5}},
                {"id":"s2","title":"Loser","artist":"Beck","album":"Mellow Gold",
                 "albumId":"al9","artistId":"b1","duration":235,"suffix":"ogg"}
            ]}}})";

    const auto tracks = ParseTrackArray(json, "entry");
    Expect(tracks.size() == 2, "getPlaylist entries parsed");

    const auto playlists = ParsePlaylists(json, "playlist");
    Expect(playlists.size() == 1, "playlist object parsed");
    if (playlists.size() == 1) {
        Expect(playlists[0].id == L"pl1" && playlists[0].songCount == 2, "playlist fields parsed");
        Expect(playlists[0].owner == L"akin", "playlist owner parsed");
    }
}

void TestStatusLookupStaysDeep() {
    const std::string ok = R"({"subsonic-response":{"status":"ok","version":"1.16.1"}})";
    Expect(JsonGetString(ok, "status").value_or("") == "ok", "nested status readable for ping");

    const std::string failed = R"({"subsonic-response":{"status":"failed",
        "error":{"code":40,"message":"Wrong username or password"}}})";
    Expect(JsonGetString(failed, "status").value_or("") == "failed", "failed status readable");
}

// Inputs the fuzzer found. Each one made a parser misbehave; they must return, with whatever they can read.
void TestFuzzerFindings() {
    // A stray '}' inside an array: the element loop did not move and never ended.
    const auto albums = ParseAlbums(
        R"({"albumList2":{"album":[{"id":"al1","name":"Morning","releaseDate":{"year":2020,"daysts","songCount":5}]}}})", "album");
    Expect(albums.size() == 1 && albums[0].id == L"al1", "a stray brace in an album list ends the list");
}

void TestPlaysAndReplayGain() {
    const auto tracks = ParseTrackArray(R"({"song":[
        {"id":"a","title":"A","playCount":153,"played":"2026-12-18T00:14:11.5Z","replayGain":{"trackGain":-9.9,"albumGain":-7.97,"trackPeak":0.86455,"albumPeak":1.536296}},
        {"id":"b","title":"B","replayGain":{"trackGain":0,"albumGain":0,"trackPeak":1,"albumPeak":1}}]})", "song");
    Expect(tracks.size() == 2, "two songs");
    Expect(tracks.size() == 2 && tracks[0].playCount == 153 && tracks[0].played == L"2026-12-18T00:14:11.5Z", "play count and last play");
    Expect(tracks.size() == 2 && tracks[0].trackGain == -9.9 && tracks[0].albumPeak == 1.536296, "ReplayGain");
    Expect(tracks.size() == 2 && !tracks[1].trackGain && !tracks[1].albumPeak && tracks[1].playCount == 0, "zero stands for an unknown gain");
}

void TestLyrics() {
    const auto timed = ParseLyrics(R"({"lyricsList":{"structuredLyrics":[
        {"lang":"eng","synced":false,"line":[{"value":"plain"}]},
        {"lang":"eng","synced":true,"line":[{"start":0,"value":"One \"1\""},{"start":65430,"value":""},{"start":-5,"value":"Three"}]}]}})");
    Expect(timed.synced && timed.text == L"[00:00.00]One \"1\"\r\n[01:05.43]\r\n[00:00.00]Three\r\n", "timed lyrics win and become LRC");
    Expect(ParseLyrics(R"({"structuredLyrics":[{"offset":-500,"synced":true,"line":[{"start":1000,"value":"Later"}]}]})").text == L"[00:01.50]Later\r\n",
        "the offset moves the lines");
    const auto plain = ParseLyrics(R"({"structuredLyrics":[{"synced":false,"line":[{"value":"One"},{"value":"Two"}]}]})");
    Expect(!plain.synced && plain.text == L"One\r\nTwo\r\n", "plain lyrics stay plain");
    Expect(ParseLyrics(R"({"subsonic-response":{"status":"ok","lyricsList":{}}})").text.empty(), "a track without lyrics");
}

} // namespace

// Run by LogicTests.cpp.
int JsonTests() {
    TestSingleSongWithNestedOpenSubsonicFields();
    TestCompilationCredits();
    TestAlbumListWithNestedReleaseDates();
    TestArtistAlbums();
    TestStarred2();
    TestPlaylistEntries();
    TestStatusLookupStaysDeep();
    TestFuzzerFindings();
    TestPlaysAndReplayGain();
    TestLyrics();

    if (g_ok) {
        std::cout << "All Navidrome JSON parser tests passed.\n";
        return 0;
    }
    return 1;
}
