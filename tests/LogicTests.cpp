// Checks for the parts of the plugin that do not need a running AIMP:
// the library index, the scrobble rule, stream URL parsing and language detection.

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <vector>
#include <windows.h>

#include "Common.h"
#include "Library.h"
#include "Client.h"

HMODULE g_moduleHandle = nullptr;

int JsonTests();     // SimpleJsonNavidromeTests.cpp
int SecurityTests(); // SecurityTests.cpp

namespace {

int g_failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAILED: " << message << "\n";
        ++g_failures;
    }
}

TrackInfo Track(const wchar_t* id, const wchar_t* title, const wchar_t* albumId, int number, const wchar_t* genre) {
    TrackInfo track;
    track.id = id;
    track.title = title;
    track.albumId = albumId;
    track.album = albumId == std::wstring(L"al1") ? L"First Album" : L"Second Album";
    track.artist = track.albumArtist = albumId == std::wstring(L"al3") ? L"Zed" : L"Алиса";
    track.trackNumber = number;
    track.genre = genre;
    track.durationSeconds = 200;
    track.suffix = L"flac";
    return track;
}

AlbumInfo Album(const wchar_t* id, const wchar_t* name, const wchar_t* artistId, const wchar_t* artist, int year, const wchar_t* created) {
    AlbumInfo album;
    album.id = id;
    album.name = name;
    album.artistId = artistId;
    album.artist = artist;
    album.year = year;
    album.created = created;
    return album;
}

std::shared_ptr<LibraryIndex> SampleIndex() {
    auto index = std::make_shared<LibraryIndex>();
    index->tracks = {
        Track(L"t2", L"Beta \"quoted\" \\ song", L"al1", 2, L"Rock"),
        Track(L"t1", L"Alpha", L"al1", 1, L"Rock"),
        Track(L"t3", L"Гамма", L"al2", 1, L"Jazz"),
        Track(L"t4", L"Delta", L"al3", 1, L""),
    };
    index->albums = {
        Album(L"al2", L"Second Album", L"ar1", L"Алиса", 2001, L"2024-01-01T00:00:00Z"),
        Album(L"al1", L"First Album", L"ar1", L"Алиса", 2010, L"2025-06-01T00:00:00Z"),
        Album(L"al3", L"Second Album", L"ar2", L"Zed", 1999, L"2023-01-01T00:00:00Z"),
    };
    PlaylistInfo playlist;
    playlist.id = L"pl1";
    playlist.name = L"Mix";
    playlist.songIds = { L"t4", L"missing", L"t1" };
    index->playlists = { playlist };
    index->starredIds = { L"t3", L"gone" };
    index->lastScan = L"2026-01-01T00:00:00Z";
    index->serverTrackCount = 4;
    index->Finalize();
    return index;
}

std::vector<std::wstring> Ids(const std::vector<const TrackInfo*>& tracks) {
    std::vector<std::wstring> ids;
    for (const TrackInfo* track : tracks) {
        ids.push_back(track->id);
    }
    return ids;
}

void TestIndex(const LibraryIndex& index) {
    using V = std::vector<std::wstring>;
    Expect(index.ChildNodes(L"").size() == 7, "root has seven sections");
    Expect(index.artists.size() == 2, "artists are derived from albums");

    const auto artistNodes = index.ChildNodes(NodeToken::Artists);
    Expect(artistNodes.size() == 2 && artistNodes[0].token == L"artist:ar2" && artistNodes[0].hasChildren,
        "artists sorted by name, Latin before Cyrillic");

    const auto albumNodes = index.ChildNodes(L"artist:ar1");
    Expect(albumNodes.size() == 2 && albumNodes[0].token == L"album:al2" && albumNodes[1].token == L"album:al1",
        "an artist's albums are ordered by year");
    Expect(index.ChildNodes(L"album:al1").empty(), "albums are leaves");

    const auto recent = index.ChildNodes(NodeToken::Recent);
    Expect(recent.size() == 3 && recent[0].token == L"album:al1", "recent albums are newest first");

    Expect(Ids(index.NodeTracks(L"album:al1")) == V({ L"t1", L"t2" }), "album tracks are in track order");
    Expect(Ids(index.NodeTracks(L"artist:ar1")) == V({ L"t3", L"t1", L"t2" }), "artist tracks follow album order");
    Expect(Ids(index.NodeTracks(L"playlist:pl1")) == V({ L"t4", L"t1" }), "playlist keeps server order and skips unknown ids");
    Expect(Ids(index.NodeTracks(NodeToken::Starred)) == V({ L"t3" }), "favorites skip tracks that are gone");
    Expect(index.FindTrack(L"t3") && index.FindTrack(L"t3")->starred, "starred flag is set from the favorites list");
    Expect(Ids(index.NodeTracks(L"genre:Jazz")) == V({ L"t3" }), "genre node");
    Expect(index.NodeTracks(NodeToken::Tracks).size() == 4, "all tracks");
    Expect(index.NodeTracks(L"").empty() && index.NodeTracks(L"album:nope").empty(), "unknown nodes are empty");

    const auto all = index.NodeTracks(NodeToken::Tracks);
    Expect(Ids(index.Search(all, L"гамма")) == V({ L"t3" }), "search ignores case, also in Cyrillic");
    Expect(Ids(index.Search(all, L"first ALPHA")) == V({ L"t1" }), "every word has to match, in any field");
    Expect(index.Search(all, L"alpha jazz").empty(), "words that match different tracks find nothing");
    Expect(index.Search(all, L"  ").size() == 4, "a blank query keeps everything");
}

void TestIndexJson() {
    const auto index = SampleIndex();
    const std::string json = index->ToJson();
    const auto loaded = LibraryIndex::FromJson(json);
    Expect(loaded->ToJson() == json, "the cache round-trips byte for byte");
    Expect(loaded->lastScan == index->lastScan && loaded->serverTrackCount == 4, "scan stamp survives the cache");
    const TrackInfo* quoted = loaded->FindTrack(L"t2");
    Expect(quoted && quoted->title == L"Beta \"quoted\" \\ song", "quotes and backslashes survive the cache");
    TestIndex(*loaded);

    Expect(LibraryIndex::FromJson("")->tracks.empty(), "an empty cache file gives an empty index");
    Expect(LibraryIndex::FromJson("{\"cachedTrack\":[{\"id\":")->tracks.empty(), "a truncated cache file does not crash");
}

void TestTrackDetailsInCache() {
    auto index = SampleIndex();
    TrackInfo& track = index->tracks.front();
    const std::wstring id = track.id;
    track.playCount = 7;
    track.played = L"2026-12-18T00:14:11Z";
    track.trackGain = -9.9;
    track.trackPeak = 0.86455;
    index->loadedHour = 499000;
    index->SetRating(id, 4);
    const auto loaded = LibraryIndex::FromJson(index->ToJson());
    const TrackInfo* back = loaded->FindTrack(id);
    Expect(back && back->playCount == 7 && back->played == L"2026-12-18T00:14:11Z" && back->rating == 4, "plays and rating survive the cache");
    Expect(back && back->trackGain == -9.9 && back->trackPeak == 0.86455 && !back->albumGain, "ReplayGain survives the cache");
    Expect(loaded->loadedHour == 499000, "the time of the last full load survives the cache");
}

void TestPendingPlays() {
    const auto path = DataDirectory() / L"cache" / L"metadata" / L"plays-test.plays.txt";
    std::filesystem::remove(path);
    std::vector<std::pair<std::wstring, long long>> sent;
    size_t accepted = 0; // how many the server takes before it goes out of reach
    const auto send = [&](const std::wstring& id, long long playedAt) {
        if (accepted == 0) {
            return false;
        }
        --accepted;
        sent.emplace_back(id, playedAt);
        return true;
    };
    PendingPlays plays;
    plays.Open(path);
    plays.Add(L"one", 1000);
    plays.Add(L"tw o\x451", 2000);
    plays.Add(L"three", 3000);
    plays.Send(send);
    Expect(sent.empty(), "nothing is lost while the server is out of reach");
    accepted = 1;
    plays.Send(send);

    PendingPlays restarted;
    restarted.Open(path);
    accepted = 5;
    restarted.Send(send);
    std::ranges::sort(sent, {}, &std::pair<std::wstring, long long>::second);
    Expect(sent == decltype(sent){ { L"one", 1000 }, { L"tw o\x451", 2000 }, { L"three", 3000 } },
        "every play is sent once, with its own time, also after a restart");
    Expect(!std::filesystem::exists(path), "no file is left when everything is sent");

    restarted.Add(L"refused", 1);
    restarted.Add(L"good", 2);
    int good = 0;
    const auto picky = [&](const std::wstring& id, long long) { good += id == L"good"; return id == L"good"; };
    restarted.Send(picky);
    restarted.Send(picky);
    Expect(good == 1, "a play the server keeps refusing does not hold up the others");
    restarted.Send([](const std::wstring&, long long) { return true; });
}

void TestStore() {
    const auto path = DataDirectory() / L"cache" / L"metadata" / L"store-test.json";
    std::filesystem::remove(path);
    LibraryStore store;
    store.Load(L"store-test");
    Expect(store.Get()->tracks.empty(), "no cache file gives an empty library");
    const auto index = SampleIndex();
    Expect(!store.Publish(SampleIndex(), L"another-account") && store.Get()->tracks.empty(), "an index for another account is not published");
    Expect(store.Publish(index, L"store-test") && store.Get() == index, "a new index is published");
    Expect(!store.Publish(SampleIndex(), L"store-test") && store.Get() == index, "an identical index changes nothing");
    LibraryStore restarted;
    restarted.Load(L"store-test");
    Expect(restarted.Get()->ToJson() == index->ToJson(), "a published index is there after a restart");
    std::filesystem::remove(path);
}

void TestPlaybackTracker() {
    std::vector<std::pair<std::wstring, bool>> sent;
    PlaybackTracker tracker([&](const std::wstring& id, bool submission) { sent.emplace_back(id, submission); });

    tracker.OnTrackStarted(L"a", 200.0, 0.0);
    tracker.OnTrackStarted(L"a", 200.0, 0.0); // AIMP announces a track more than once
    Expect(sent.size() == 1 && !sent[0].second, "now playing is sent once");
    for (int second = 1; second <= 8; ++second) {
        tracker.OnPosition(second, 200.0);
    }
    tracker.OnTrackEnded();
    Expect(sent.size() == 1, "stopping after a few seconds submits nothing");

    tracker.OnTrackStarted(L"b", 200.0, 0.0);
    tracker.OnPosition(1.0, 200.0);
    tracker.OnPosition(190.0, 200.0); // seek to the end
    tracker.OnPosition(191.0, 200.0);
    Expect(sent.size() == 2, "seeking forward does not count as listening");

    tracker.OnTrackStarted(L"c", 200.0, 0.0);
    for (int second = 1; second <= 150; ++second) {
        tracker.OnPosition(second, 200.0);
    }
    Expect(sent.size() == 4 && sent[3] == std::make_pair(std::wstring(L"c"), true), "half of the track submits one play");

    tracker.OnTrackStarted(L"", 0.0, 0.0);
    Expect(!tracker.IsTracking() && sent.size() == 4, "a local file is not tracked");
    Expect(PlaybackTracker::Threshold(2000.0) == 240.0 && PlaybackTracker::Threshold(100.0) == 50.0, "threshold is min(4 min, half)");
}

void TestSongId() {
    using PlaylistBridge::ExtractSubsonicSongId;
    Expect(ExtractSubsonicSongId(L"http://music.example.com:4533/rest/stream.view?u=x&t=1&s=2&v=1.16.1&c=a&id=abc123&format=raw") == L"abc123", "id in the middle");
    Expect(ExtractSubsonicSongId(L"https://h/music/rest/stream?id=xyz") == L"xyz", "id first and last");
    Expect(ExtractSubsonicSongId(L"http://h/rest/stream.view?uid=1&id=q%2D1") == L"q-1", "uid is not id; value is URL-decoded");
    Expect(ExtractSubsonicSongId(L"http://h/rest/getCoverArt.view?id=abc").empty(), "other endpoints are not tracks");
    Expect(ExtractSubsonicSongId(L"C:\\Music\\rest\\stream?id=1.flac").empty(), "local files are not tracks");
    Expect(ExtractSubsonicSongId(L"").empty(), "empty");

    TrackInfo track = Track(L"a/b.c\x451", L"", L"al1", 1, L"");
    Expect(PlaylistBridge::TrackUri(Track(L"abc123", L"", L"al1", 1, L"")) == L"subsonic://abc123.flac", "a track's address in AIMP");
    Expect(ExtractSubsonicSongId(PlaylistBridge::TrackUri(track)) == track.id, "the id comes back out of the address");
    track.suffix.clear();
    Expect(ExtractSubsonicSongId(PlaylistBridge::TrackUri(track)) == track.id, "also without a file type");
}

// AIMP knows a track by its URL: a URL that changes between versions orphans playlists and statistics.
void TestStreamUrl() {
    SubsonicConfig config;
    config.serverUrl = L"https://music.example.com/navi";
    config.username = L"li stener";
    config.password = L"not-a-real-password";
    const std::wstring base = L"https://music.example.com/navi/rest/stream.view?u=li%20stener&t=6cf17ad0f44cde8ce394c33c90b3882c&s=891019fe468e920f&v=1.16.1&c=aimp-subsonic&f=json&id=a%2Fb%D1%91~";
    Expect(SubsonicClient(config).BuildStreamUrl(L"a/b\x451~") == base + L"&format=mp3&maxBitRate=320&estimateContentLength=true",
        "the stream URL is the same as in 2.0.0");
    Expect(SubsonicClient(config).MetadataCacheKey() == L"248551739c054baa04807a0720e49656", "the cache file name is the same as in 2.0.0");
    config.streamFormat = L"RAW";
    Expect(SubsonicClient(config).BuildStreamUrl(L"a/b\x451~") == base + L"&format=raw", "original files are asked for without a bitrate");
    config.streamFormat = L"opus";
    config.maxBitRate = 128;
    Expect(SubsonicClient(config).BuildStreamUrl(L"a/b\x451~") == base + L"&format=opus&maxBitRate=128&estimateContentLength=true",
        "format and bitrate are part of the stream URL");
    Expect(PlaylistBridge::ExtractSubsonicSongId(base) == L"a/b\x451~", "the id comes back out of the URL");
}

void TestLanguage() {
    using L10n::Detect;
    using L10n::Lang;
    Expect(Detect(L"russian.lng") == Lang::Ru && Detect(L"Ukrainian.lng") == Lang::Ru, "Russian for Russian-speaking locales");
    Expect(Detect(L"chinese_simplified.lng") == Lang::Zh, "Chinese");
    Expect(Detect(L"english.lng") == Lang::En && Detect(L"german.lng") == Lang::En, "English otherwise");
    L10n::SetLanguage(Lang::Ru);
    Expect(std::wstring(L10n::Tr(L"en", L"ru", L"zh")) == L"ru", "Tr picks the active language");
}

// A one-trick HTTP server on a free local port: every request gets what `answer`
// returns for its path, and an empty answer drops the connection without a reply.
class StubServer {
public:
    explicit StubServer(std::function<std::string(const std::string& path)> answer) : answer_(std::move(answer)) {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        int length = sizeof(address);
        getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length);
        port_ = ntohs(address.sin_port);
        listen(listener_, 8);
        thread_ = std::thread([this] {
            for (;;) {
                const SOCKET client = accept(listener_, nullptr, nullptr);
                if (client == INVALID_SOCKET) {
                    return;
                }
                char buffer[4096];
                const int received = recv(client, buffer, sizeof(buffer) - 1, 0);
                const std::string request(buffer, received > 0 ? received : 0);
                const size_t start = request.find(' ');
                const std::string path = start == std::string::npos ? "" : request.substr(start + 1, request.find(' ', start + 1) - start - 1);
                ++requests_;
                const std::string reply = answer_(path);
                send(client, reply.data(), static_cast<int>(reply.size()), 0);
                closesocket(client);
            }
        });
    }
    ~StubServer() {
        closesocket(listener_);
        thread_.join();
    }
    SubsonicConfig Config() const {
        SubsonicConfig config;
        config.serverUrl = L"http://127.0.0.1:" + std::to_wstring(port_);
        config.username = L"listener";
        config.password = L"not-a-real-password";
        return config;
    }
    int Requests() const { return requests_; }

private:
    std::function<std::string(const std::string&)> answer_;
    SOCKET listener_{INVALID_SOCKET};
    unsigned short port_{0};
    std::atomic<int> requests_{0};
    std::thread thread_;
};

std::string Http(const std::string& status, const std::string& body) {
    return "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

std::string Ok(const std::string& payload) {
    return Http("200 OK", "{\"subsonic-response\":{\"status\":\"ok\",\"version\":\"1.16.1\"" + payload + "}}");
}

// A server in trouble must never cost the user the library already loaded:
// the refresh reports a readable reason and produces no index at all.
void TestRefreshFailures() {
    L10n::SetLanguage(L10n::Lang::En);
    const auto previous = SampleIndex();
    const std::string before = previous->ToJson();

    const auto refresh = [&](const SubsonicConfig& config, std::wstring* error) {
        SubsonicClient client(config);
        return FetchLibraryIndex(client, previous.get(), false, error);
    };
    const auto expectFailure = [&](const char* name, std::function<std::string(const std::string&)> answer, const wchar_t* reason) {
        StubServer server(std::move(answer));
        std::wstring error;
        const auto index = refresh(server.Config(), &error);
        const bool ok = !index && error.contains(reason) && previous->ToJson() == before;
        if (!ok) {
            std::wcerr << L"  got error text: " << error << L"\n";
        }
        Expect(ok, name);
    };

    expectFailure("HTTP 500 fails the refresh", [](const std::string&) { return Http("500 Internal Server Error", "oops"); }, L"HTTP error 500");
    expectFailure("a web page instead of JSON fails the refresh", [](const std::string&) { return Http("200 OK", "<html>router login</html>"); }, L"not from a Subsonic server");
    expectFailure("a wrong password fails the refresh", [](const std::string&) {
        return Http("200 OK", "{\"subsonic-response\":{\"status\":\"failed\",\"error\":{\"code\":40,\"message\":\"Wrong username or password\"}}}");
    }, L"Wrong username or password");
    expectFailure("a dropped connection fails the refresh", [](const std::string&) { return std::string(); }, L"");
    expectFailure("a response cut short fails the refresh", [](const std::string& path) {
        // Announces more bytes than it sends, like a connection lost mid-download.
        const std::string body = "{\"subsonic-response\":{\"status\":\"ok\",\"albumList2\":{\"album\":[{\"id\":\"a\"";
        return path.contains("getScanStatus") ? Http("404 Not Found", "")
            : "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size() + 500) + "\r\nConnection: close\r\n\r\n" + body;
    }, L"");
    expectFailure("a failure halfway through fails the whole refresh", [](const std::string& path) {
        return path.contains("getPlaylists") ? Http("500 Internal Server Error", "") : Ok("");
    }, L"HTTP error 500");

    // Nothing listens on the port once the stub is gone.
    SubsonicConfig closed;
    {
        StubServer server([](const std::string&) { return std::string(); });
        closed = server.Config();
    }
    std::wstring error;
    Expect(!refresh(closed, &error) && error.contains(L"cannot be reached"), "a closed port fails the refresh with a readable reason");

    // And a healthy server still works through the same code.
    StubServer healthy([](const std::string& path) {
        if (path.contains("getScanStatus")) {
            return Ok(",\"scanStatus\":{\"scanning\":false,\"count\":1,\"lastScan\":\"2026-02-02T00:00:00Z\"}");
        }
        if (path.contains("getAlbumList2")) {
            return Ok(",\"albumList2\":{\"album\":[{\"id\":\"al9\",\"name\":\"Nine\",\"artist\":\"Niner\",\"artistId\":\"ar9\",\"songCount\":1}]}");
        }
        if (path.contains("search3")) {
            return Ok(",\"searchResult3\":{\"song\":[{\"id\":\"t9\",\"title\":\"Ninth\",\"album\":\"Nine\",\"albumId\":\"al9\",\"artist\":\"Niner\",\"duration\":9}]}");
        }
        return Ok("");
    });
    const auto index = refresh(healthy.Config(), &error);
    Expect(index && index->tracks.size() == 1 && index->albums.size() == 1 && index->lastScan == L"2026-02-02T00:00:00Z",
        "a healthy server yields the new index");
    const int requestsForFull = healthy.Requests();
    SubsonicClient client(healthy.Config());
    const auto again = FetchLibraryIndex(client, index.get(), false, &error);
    Expect(again && again->tracks.size() == 1 && healthy.Requests() - requestsForFull == 3,
        "an unchanged library is refreshed with three requests (scan status, playlists, favorites)");

    auto yesterday = std::make_shared<LibraryIndex>(*again);
    yesterday->loadedHour -= 24;
    const int requestsSoFar = healthy.Requests();
    Expect(FetchLibraryIndex(client, yesterday.get(), false, &error) && healthy.Requests() - requestsSoFar == requestsForFull,
        "after a day the library is loaded in full, for ratings and play counts");

    // A server that ignores the offset sends its first page for ever.
    StubServer endless([](const std::string& path) {
        return path.contains("getAlbumList2") ? Ok(",\"albumList2\":{\"album\":[{\"id\":\"a1\",\"name\":\"One\"},{\"id\":\"a2\",\"name\":\"Two\"}]}") : Ok("");
    });
    SubsonicConfig config = endless.Config();
    config.libraryPageSize = 2;
    const auto finite = FetchLibraryIndex(SubsonicClient(config), nullptr, true, &error);
    Expect(finite && finite->albums.size() == 2, "a server without paging is asked no more than twice");
}

// What the server says to a play decides whether it is sent again.
void TestScrobble() {
    std::string answer;
    StubServer server([&](const std::string&) { return answer; });
    const SubsonicClient client(server.Config());
    const auto accepted = [&](std::string reply) {
        answer = std::move(reply);
        return client.Scrobble(L"t1", 1000);
    };
    const auto refusal = [](const char* code) {
        return Http("200 OK", std::string("{\"subsonic-response\":{\"status\":\"failed\",\"error\":{\"code\":") + code + ",\"message\":\"x\"}}}");
    };
    Expect(accepted(Ok("")), "a play the server took is done");
    Expect(accepted(refusal("70")), "a track the server no longer has is not sent again");
    Expect(!accepted(refusal("40")), "a wrong password keeps the play");
    Expect(accepted(Http("404 Not Found", "")), "a track refused by HTTP status is not sent again");
    Expect(!accepted(Http("401 Unauthorized", "")), "a login refused by HTTP status keeps the play");
    Expect(!accepted(Http("502 Bad Gateway", "")), "a server error keeps the play");
    Expect(!accepted(Http("200 OK", "<html>router login</html>")), "a page from something else keeps the play");
    Expect(!accepted(""), "a dropped connection keeps the play");
}

// `aimp_subsonic_logic_tests bench`: how long the things AIMP waits for take with a library of
// 20 000 tracks, 2 000 albums and 500 artists. Median of seven runs, in milliseconds.
template <typename Action>
double MedianMs(Action action) {
    std::vector<double> runs;
    for (int i = 0; i < 7; ++i) {
        const auto start = std::chrono::steady_clock::now();
        action();
        runs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    std::sort(runs.begin(), runs.end());
    return runs[runs.size() / 2];
}

int Bench() {
    const wchar_t* genres[] = { L"Rock", L"Jazz", L"Электроника", L"Classical", L"Hip-Hop", L"Folk", L"Metal", L"Ambient" };
    LibraryIndex fetched; // in server order, as a refresh gets it
    PlaylistInfo playlist;
    playlist.id = L"pl1";
    playlist.name = L"Mix";
    for (int a = 0; a < 2000; ++a) {
        const std::wstring artist = (a % 7 ? L"The Artist Number " : L"Исполнитель номер ") + std::to_wstring(a * 7919 % 500);
        AlbumInfo album = Album((L"al-0123456789abcdef-" + std::to_wstring(a)).c_str(), (L"Album of Songs " + std::to_wstring(a * 31 % 2000)).c_str(),
            (L"ar-0123456789abcdef-" + std::to_wstring(a * 7919 % 500)).c_str(), artist.c_str(), 1960 + a % 60, L"2024-05-06T07:08:09.123456Z");
        album.coverArt = L"al-" + album.id + L"_65f0a1b2";
        for (int t = 0; t < 10; ++t) {
            const int n = a * 10 + t;
            TrackInfo track = Track((L"tr-0123456789abcdef-" + std::to_wstring(n * 7 % 20000)).c_str(),
                ((n % 5 ? L"Love Song Take " : L"Песня о любви, дубль ") + std::to_wstring(n)).c_str(), album.id.c_str(), t + 1, genres[a % 8]);
            track.album = album.name;
            track.artist = track.albumArtist = artist;
            track.artistId = album.artistId;
            track.coverArt = L"mf-" + track.id + L"_65f0a1b2";
            track.created = album.created;
            track.year = album.year;
            track.bitRate = 912;
            track.size = 31234567;
            if (n % 40 == 0) fetched.starredIds.push_back(track.id);
            if (n % 97 == 0) playlist.songIds.push_back(track.id);
            fetched.tracks.push_back(std::move(track));
        }
        fetched.albums.push_back(std::move(album));
    }
    fetched.playlists = { playlist };
    fetched.lastScan = L"2026-01-01T00:00:00Z";
    fetched.serverTrackCount = 20000;

    LibraryIndex index;
    std::cout << "finalize a fetched library   " << MedianMs([&] { index = fetched; index.Finalize(); }) << " ms\n";
    std::string json;
    std::cout << "write the cache text         " << MedianMs([&] { json = index.ToJson(); }) << " ms\n";

    const auto path = DataDirectory() / L"cache" / L"metadata" / L"bench.json";
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << json;
    LibraryStore store;
    std::cout << "load the index from cache    " << MedianMs([&] { store.Load(L"bench"); }) << " ms (" << json.size() / 1024 << " KB)\n";
    std::filesystem::remove(path);
    const LibraryIndexPtr loaded = store.Get();
    Expect(loaded->tracks.size() == 20000 && loaded->albums.size() == 2000 && loaded->artists.size() == 500 &&
        loaded->ToJson() == json, "the benchmark library survives the cache");

    size_t length = 0;
    std::cout << "all rows with their addresses " << MedianMs([&] {
        for (const TrackInfo* track : loaded->NodeTracks(NodeToken::Tracks)) {
            length += PlaylistBridge::TrackUri(*track).size();
        }
    }) << " ms\n";
    size_t found = 0;
    std::cout << "search the whole library     " << MedianMs([&] {
        found = loaded->Search(loaded->NodeTracks(NodeToken::Tracks), L"любви 77").size();
    }) << " ms (" << found << " found)\n";
    std::cout << "one artist's rows            " << MedianMs([&] {
        found = loaded->NodeTracks(L"artist:ar-0123456789abcdef-7").size();
    }) << " ms (" << found << " rows)\n";
    Expect(length > 0 && found > 0, "the benchmark queries find something");
    return g_failures == 0 ? 0 : 1;
}

} // namespace

// A job that throws must not take the player down, and must not stop the jobs after it.
void TestWorkerSurvivesThrowingJobs() {
    std::atomic<int> done{0};
    {
        Worker worker;
        worker.Start([] {}, std::chrono::seconds(60));
        worker.Post([] { throw std::runtime_error("made-up failure"); });
        worker.Post([] { throw 42; });
        worker.Post([&] { ++done; });
        for (int i = 0; i < 200 && done == 0; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    Expect(done == 1, "the worker runs the next job after one that threw");
}

// GitHub's answer to GET /repos/{owner}/{repo}/releases/latest, shortened by hand: the fields are
// in GitHub's order, and "name" and "html_url" also occur inside "author" and "uploader".
const char kLatestRelease[] = R"json({
  "url": "https://api.github.com/repos/kmnkv1/AIMP6-Subsonic-Plugin/releases/1",
  "html_url": "https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/tag/v2.0.10",
  "id": 1,
  "author": { "login": "kmnkv1", "id": 2, "html_url": "https://github.com/kmnkv1", "type": "User" },
  "tag_name": "v2.0.10",
  "target_commitish": "main",
  "name": "v2.0.10",
  "draft": false,
  "prerelease": false,
  "assets": [
    {
      "url": "https://api.github.com/repos/kmnkv1/AIMP6-Subsonic-Plugin/releases/assets/11",
      "id": 11,
      "name": "aimp_subsonic-v2.0.10-x64.zip",
      "uploader": { "login": "github-actions[bot]", "id": 3, "type": "Bot" },
      "content_type": "application/zip",
      "state": "uploaded",
      "size": 300000,
      "digest": "sha256:1111111111111111111111111111111111111111111111111111111111111111",
      "browser_download_url": "https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/aimp_subsonic-v2.0.10-x64.zip"
    },
    {
      "url": "https://api.github.com/repos/kmnkv1/AIMP6-Subsonic-Plugin/releases/assets/12",
      "id": 12,
      "name": "aimp_subsonic-v2.0.10.aimppack",
      "uploader": { "login": "github-actions[bot]", "id": 3, "type": "Bot" },
      "content_type": "application/octet-stream",
      "state": "uploaded",
      "size": 600000,
      "digest": "sha256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
      "browser_download_url": "https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/aimp_subsonic-v2.0.10.aimppack"
    }
  ],
  "tarball_url": "https://api.github.com/repos/kmnkv1/AIMP6-Subsonic-Plugin/tarball/v2.0.10",
  "body": "notes"
})json";

std::string Replaced(std::string text, const std::string& what, const std::string& with) {
    text.replace(text.find(what), what.size(), with);
    return text;
}

void TestUpdater() {
    const auto version = [](const wchar_t* text) { return ParseVersion(text); };
    Expect(version(L"v2.0.10") > version(L"2.0.9") && version(L"2.1.0") > version(L"2.0.99") && version(L"3.0.0") > version(L"2.9.9"),
        "versions compare by number, not as text");
    Expect(version(L"v2.0.1") == version(L"2.0.1") && version(L"2.0.1").has_value(), "a leading v does not matter");
    for (const wchar_t* bad : {L"", L"v", L"2.0", L"2.0.1.5", L"2.0.x", L"2.0.1-beta", L"2..1", L" 2.0.1", L"2.0.1 ", L"2.0.1234567"}) {
        Expect(!version(bad), "what is not X.Y.Z is not a version");
    }

    const auto release = ParseLatestRelease(kLatestRelease);
    Expect(release && release->version == L"2.0.10", "the version comes from the release tag");
    Expect(release && release->packageUrl == L"https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/aimp_subsonic-v2.0.10.aimppack",
        "the package is the .aimppack asset, not a zip");
    Expect(release && release->sha256 == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "the digest is read as lower-case hex");
    Expect(!ParseLatestRelease("{\"message\":\"API rate limit exceeded\"}") && !ParseLatestRelease("<html>") && !ParseLatestRelease(""),
        "an answer without a release is not one");
    const auto zipsOnly = ParseLatestRelease(Replaced(kLatestRelease, ".aimppack\",", ".pack\","));
    Expect(zipsOnly && zipsOnly->packageUrl.empty(), "a release without an .aimppack has nothing to install");
    const auto otherRepository = ParseLatestRelease(Replaced(kLatestRelease, "https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/aimp_subsonic-v2.0.10.aimppack", "https://github.com/someone/else/releases/download/v2.0.10/aimp_subsonic-v2.0.10.aimppack"));
    Expect(otherRepository && otherRepository->packageUrl.empty(), "a package of another repository is not offered");
    const auto zip = ParseLatestRelease(kLatestRelease, "aimp_subsonic-v2.0.10-x64.zip");
    Expect(zip && zip->packageUrl.ends_with(L"-x64.zip") && zip->sha256 == std::wstring(64, L'1'), "another asset can be named");
    Expect(!ParseVersion(L"2.0.\x0663") && !ParseVersion(L"\xFF12.0.1"), "digits of other scripts are not digits");
    const auto oddDigits = ParseLatestRelease(Replaced(kLatestRelease, "sha256:BA78", "sha256:\xD9\xA3\xD9\xA3"));
    Expect(oddDigits && oddDigits->sha256.empty(), "a digest is ASCII hex only");
    const auto elsewhere = ParseLatestRelease(Replaced(kLatestRelease, "https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/aimp_subsonic-v2.0.10.aimppack", "https://example.com/aimp_subsonic-v2.0.10.aimppack"));
    Expect(elsewhere && elsewhere->packageUrl.empty(), "a package outside GitHub is not offered");
    for (const char* digest : {"sha256:abc", "md5:ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad00000", "sha256:zz7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}) {
        const auto odd = ParseLatestRelease(Replaced(kLatestRelease, "sha256:BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD", digest));
        Expect(odd && !odd->packageUrl.empty() && odd->sha256.empty(), "a digest that is not SHA-256 is no digest");
    }

    Expect(Sha256Hex("abc") == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of a known text");
    Expect(release && MatchesDigest("abc", release->sha256), "a package with the published digest is accepted");
    Expect(release && !MatchesDigest("abd", release->sha256) && !MatchesDigest("", release->sha256), "a changed package is refused");
    Expect(!MatchesDigest("abc", L""), "a package without a published digest is refused");

    for (const wchar_t* good : {L"https://api.github.com/repos/kmnkv1/AIMP6-Subsonic-Plugin/releases/latest",
             L"https://github.com/kmnkv1/AIMP6-Subsonic-Plugin/releases/download/v2.0.10/a.aimppack",
             L"https://objects.githubusercontent.com/github-production-release-asset/1/2?X-Amz-Signature=3",
             L"https://release-assets.githubusercontent.com/github-production-release-asset/1/2?sp=r",
             L"https://GitHub.com/x"}) {
        Expect(IsGitHubUrl(good), "GitHub's own hosts are allowed");
    }
    for (const wchar_t* bad : {L"http://github.com/x", L"https://github.com.example.com/x", L"https://example.com/github.com/x",
             L"https://notgithub.com/x", L"https://evil.githubusercontent.com/x", L"https://raw.githubusercontent.com/x",
             L"https://github.com:8443/x", L"https://github.com@example.com/x", L"https://user:pw@github.com/x",
             L"ftp://github.com/x", L"file:///C:/x.aimppack", L"//github.com/x", L"/x", L""}) {
        Expect(!IsGitHubUrl(bad), "anything but https to GitHub's hosts is refused");
    }
}

// By hand only, never from ctest or CI: the updater's real path against GitHub. Asks for the latest
// release, downloads the asset named on the command line through the redirects, the host allow-list,
// the size cap and the digest check, and leaves it in the temporary folder. Nothing is opened.
int UpdaterLive(const std::string& assetName) {
    std::error_code ec;
    const auto log = DataDirectory() / L"aimp_subsonic.log";
    std::filesystem::remove(log, ec);
    SetDebugLoggingEnabled(true);
    L10n::SetLanguage(L10n::Lang::En);
    Updater updater;
    const auto latest = updater.Latest(assetName);
    if (!latest) {
        std::wcout << L"check failed: " << latest.error() << L"\n";
        return 1;
    }
    std::wcout << L"latest " << latest->version << L"\nasset  " << latest->packageUrl << L"\nsha256 " << latest->sha256 << L"\n";
    const auto file = updater.Download(*latest);
    std::cout << ReadFile(log); // every address asked, signatures redacted
    if (!file) {
        std::wcout << L"download failed: " << file.error() << L"\n";
        return 1;
    }
    std::wcout << L"verified " << std::filesystem::file_size(*file, ec) << L" bytes: " << file->wstring() << L"\n";
    return 0;
}

int main(int argc, char* argv[]) {
    if (argc > 1 && std::string(argv[1]) == "bench") {
        return Bench();
    }
    if (argc > 2 && std::string(argv[1]) == "updater-live") {
        return UpdaterLive(argv[2]);
    }
    TestIndex(*SampleIndex());
    TestIndexJson();
    TestTrackDetailsInCache();
    TestPendingPlays();
    TestStore();
    TestPlaybackTracker();
    TestSongId();
    TestStreamUrl();
    TestLanguage();
    TestRefreshFailures();
    TestScrobble();
    TestWorkerSurvivesThrowingJobs();
    TestUpdater();
    if (g_failures == 0) {
        std::cout << "logic tests passed\n";
    }
    return (g_failures == 0 ? 0 : 1) | JsonTests() | SecurityTests();
}
