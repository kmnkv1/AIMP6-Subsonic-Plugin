#include "Json.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <format>
#include <string_view>
#include <utility>

#include "Common.h"

// A reader for the JSON of Subsonic servers and of the index cache. It never builds a document:
// it walks the text and copies out only the values that are asked for, so a cache of several
// megabytes is read in one pass per array. Malformed text ends the walk; it never throws.

namespace {

void SkipWhitespace(std::string_view text, size_t& pos) {
    while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
}

// Reads the string that starts at pos into `out` and moves pos past it. `out` is the caller's
// buffer, so that walking over keys and skipped values allocates nothing.
bool ParseJsonStringAt(std::string_view text, size_t& pos, std::string& out) {
    out.clear();
    if (pos >= text.size() || text[pos] != '"') {
        return false;
    }
    ++pos;
    while (pos < text.size()) {
        size_t plain = pos; // most of a string is plain text: copy it in one piece
        while (plain < text.size() && text[plain] != '"' && text[plain] != '\\') {
            ++plain;
        }
        out.append(text, pos, plain - pos);
        if (plain >= text.size()) {
            break;
        }
        pos = plain + 1;
        if (text[plain] == '"') {
            return true;
        }
        if (pos >= text.size()) {
            break;
        }
        const char escaped = text[pos++];
        switch (escaped) {
        case 'b': out.push_back('\b'); break;
        case 'f': out.push_back('\f'); break;
        case 'n': out.push_back('\n'); break;
        case 'r': out.push_back('\r'); break;
        case 't': out.push_back('\t'); break;
        case 'u': {
            if (pos + 4 > text.size()) {
                return false;
            }
            const std::string hex(text.substr(pos, 4));
            pos += 4;
            char* end = nullptr;
            const unsigned long code = std::strtoul(hex.c_str(), &end, 16);
            if (end != hex.c_str() + 4) {
                return false;
            }
            if (code <= 0x7F) {
                out.push_back(static_cast<char>(code));
            } else if (code <= 0x7FF) {
                out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else {
                out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            break;
        }
        default: // '"', '\\', '/' and anything else stand for themselves
            out.push_back(escaped);
            break;
        }
    }
    return false;
}

// Length of the object ('{') or array ('[') that starts at `start`, up to its matching bracket.
std::optional<size_t> BalancedLength(std::string_view text, size_t start, char open) {
    if (start >= text.size() || text[start] != open) {
        return std::nullopt;
    }
    const char close = open == '{' ? '}' : ']';
    int depth = 0;
    bool inString = false;
    bool escape = false;
    for (size_t pos = start; pos < text.size(); ++pos) {
        const char ch = text[pos];
        if (inString) {
            if (escape) {
                escape = false;
            } else if (ch == '\\') {
                escape = true;
            } else if (ch == '"') {
                inString = false;
            }
        } else if (ch == '"') {
            inString = true;
        } else if (ch == open) {
            ++depth;
        } else if (ch == close && --depth == 0) {
            return pos - start + 1;
        }
    }
    return std::nullopt;
}

// Skips one JSON value (string, object, array, number, or literal) starting at pos.
bool SkipJsonValue(std::string_view text, size_t& pos, std::string& scratch) {
    SkipWhitespace(text, pos);
    if (pos >= text.size()) {
        return false;
    }
    const char ch = text[pos];
    if (ch == '"') {
        return ParseJsonStringAt(text, pos, scratch);
    }
    if (ch == '{' || ch == '[') {
        const auto length = BalancedLength(text, pos, ch);
        pos += length.value_or(0);
        return length.has_value();
    }
    const size_t start = pos;
    while (pos < text.size() && text[pos] != ',' && text[pos] != '}' && text[pos] != ']' &&
        !std::isspace(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    // A value has at least one character. Saying "skipped" without moving made callers
    // loop forever on a stray '}' or ']' (found by the fuzzer).
    return pos > start;
}

// Moves pos to the value of the next "key": found at or after pos, at any depth, and puts the key in `name`.
bool NextKey(std::string_view text, size_t& pos, std::string& name) {
    while ((pos = text.find('"', pos)) != std::string_view::npos) {
        size_t cursor = pos;
        if (!ParseJsonStringAt(text, cursor, name)) {
            ++pos;
            continue;
        }
        SkipWhitespace(text, cursor);
        pos = cursor;
        if (pos < text.size() && text[pos] == ':') {
            ++pos;
            SkipWhitespace(text, pos);
            return true;
        }
    }
    return false;
}

// Where the value of the first `key` starts, at any depth: a Subsonic answer is wrapped in "subsonic-response".
std::optional<size_t> FindKeyValue(std::string_view text, std::string_view key) {
    std::string name;
    for (size_t pos = 0; NextKey(text, pos, name);) {
        if (name == key) {
            return pos;
        }
    }
    return std::nullopt;
}

std::optional<std::string> StringAt(std::string_view text, std::optional<size_t> pos) {
    std::string value;
    if (!pos || !ParseJsonStringAt(text, *pos, value)) {
        return std::nullopt;
    }
    return value;
}

template <typename Number>
std::optional<Number> NumberAt(std::string_view text, std::optional<size_t> pos) {
    Number value{};
    if (!pos || std::from_chars(text.data() + *pos, text.data() + text.size(), value).ec != std::errc()) {
        return std::nullopt;
    }
    return value;
}

std::vector<std::string> StringArrayAt(std::string_view text, std::optional<size_t> start) {
    std::vector<std::string> result;
    if (!start || *start >= text.size() || text[*start] != '[') {
        return result;
    }
    size_t pos = *start + 1;
    std::string value;
    while (pos < text.size()) {
        SkipWhitespace(text, pos);
        if (pos < text.size() && text[pos] == ']') {
            break;
        }
        if (!ParseJsonStringAt(text, pos, value)) {
            break;
        }
        result.push_back(value);
        SkipWhitespace(text, pos);
        if (pos >= text.size() || text[pos] != ',') {
            break;
        }
        ++pos;
    }
    return result;
}

void CollectObjectsFromArray(std::string_view json, size_t arrayStart, std::vector<std::string_view>& objects) {
    size_t pos = arrayStart + 1;
    std::string scratch;
    while (pos < json.size()) {
        SkipWhitespace(json, pos);
        if (pos >= json.size() || json[pos] == ']') {
            break;
        }
        if (json[pos] == '{') {
            const auto length = BalancedLength(json, pos, '{');
            if (!length) {
                break;
            }
            objects.push_back(json.substr(pos, *length));
            pos += *length;
        } else if (!SkipJsonValue(json, pos, scratch)) {
            break;
        }
        SkipWhitespace(json, pos);
        if (pos < json.size() && json[pos] == ',') {
            ++pos;
        }
    }
}

// Collects the objects stored under every occurrence of `key` whose value is
// an object or an array of objects, at any depth.
std::vector<std::string_view> ExtractObjectsForKey(std::string_view json, std::string_view key) {
    std::vector<std::string_view> objects;
    std::string name;
    for (size_t pos = 0; NextKey(json, pos, name);) {
        if (name != key || pos >= json.size()) {
            continue;
        }
        if (json[pos] == '{') {
            if (const auto length = BalancedLength(json, pos, '{')) {
                objects.push_back(json.substr(pos, *length));
                pos += *length;
            }
        } else if (json[pos] == '[') {
            const size_t before = objects.size();
            CollectObjectsFromArray(json, pos, objects);
            if (const auto length = BalancedLength(json, pos, '[')) {
                pos += *length;
            } else if (objects.size() > before) {
                ++pos;
            }
        }
    }
    return objects;
}

// One JSON object and where the values of its own keys start. OpenSubsonic servers such as
// Navidrome nest objects and arrays (genres, artists, replayGain, releaseDate, ...) inside
// song and album entries, so a key is looked for at the top level of the entry only.
class Object {
public:
    explicit Object(std::string_view text) : text_(text) {
        size_t pos = 0;
        SkipWhitespace(text, pos);
        if (pos >= text.size() || text[pos] != '{') {
            return;
        }
        ++pos;
        std::string key;
        std::string scratch;
        fields_.reserve(24);
        while (pos < text.size()) {
            SkipWhitespace(text, pos);
            if (!ParseJsonStringAt(text, pos, key)) {
                break;
            }
            SkipWhitespace(text, pos);
            if (pos >= text.size() || text[pos] != ':') {
                break;
            }
            ++pos;
            SkipWhitespace(text, pos);
            fields_.emplace_back(key, pos);
            if (!SkipJsonValue(text, pos, scratch)) {
                break;
            }
            SkipWhitespace(text, pos);
            if (pos < text.size() && text[pos] == ',') {
                ++pos;
            }
        }
    }

    std::string_view Text() const { return text_; }
    std::optional<size_t> Find(std::string_view key) const {
        for (const auto& [name, pos] : fields_) {
            if (name == key) {
                return pos;
            }
        }
        return std::nullopt;
    }
    std::optional<std::string> String(std::string_view key) const { return StringAt(text_, Find(key)); }
    std::wstring Wide(std::string_view key, const char* fallback = "") const {
        return Utf8ToWideString(String(key).value_or(fallback));
    }
    template <typename Int = int>
    Int Number(std::string_view key) const { return NumberAt<Int>(text_, Find(key)).value_or(0); }
    std::optional<double> Fraction(std::string_view key) const { return NumberAt<double>(text_, Find(key)); }
    std::vector<std::wstring> WideArray(std::string_view key) const {
        std::vector<std::wstring> result;
        for (const auto& value : StringArrayAt(text_, Find(key))) {
            result.push_back(Utf8ToWideString(value));
        }
        return result;
    }

private:
    std::string_view text_;
    std::vector<std::pair<std::string, size_t>> fields_;
};

std::wstring ReadAlbumArtist(const Object& object) {
    for (const auto key : {"displayAlbumArtist", "albumArtist"}) {
        const auto value = object.String(key);
        if (value && !value->empty()) {
            return Utf8ToWideString(*value);
        }
    }
    const std::string_view text = object.Text();
    const auto pos = object.Find("albumArtists");
    std::wstring credit;
    if (pos && *pos < text.size() && text[*pos] == '[') {
        std::vector<std::string_view> artists;
        CollectObjectsFromArray(text, *pos, artists);
        for (const auto& artist : artists) {
            const auto name = Object(artist).String("name");
            if (name && !name->empty()) {
                if (!credit.empty()) credit += L"; ";
                credit += Utf8ToWideString(*name);
            }
        }
    }
    return credit;
}

} // namespace

std::optional<std::string> JsonGetString(const std::string& text, const std::string& key) {
    return StringAt(text, FindKeyValue(text, key));
}

std::optional<int> JsonGetInt(const std::string& text, const std::string& key) {
    return NumberAt<int>(text, FindKeyValue(text, key));
}

std::vector<std::string> JsonGetStringArray(const std::string& text, const std::string& key) {
    return StringArrayAt(text, FindKeyValue(text, key));
}

std::vector<std::string> JsonGetObjects(const std::string& json, const std::string& key) {
    const auto objects = ExtractObjectsForKey(json, key);
    return {objects.begin(), objects.end()};
}

std::vector<TrackInfo> ParseTrackArray(const std::string& json, const std::string& key) {
    std::vector<TrackInfo> tracks;
    for (const auto& text : ExtractObjectsForKey(json, key)) {
        const Object object(text);
        TrackInfo track;
        track.id = object.Wide("id");
        if (track.id.empty()) {
            continue;
        }
        track.title = object.Wide("title");
        track.artist = object.Wide("artist");
        track.album = object.Wide("album");
        track.albumArtist = ReadAlbumArtist(object);
        track.artistId = object.Wide("artistId");
        track.albumId = object.Wide("albumId");
        track.coverArt = object.Wide("coverArt");
        track.genre = object.Wide("genre");
        track.suffix = object.Wide("suffix", "mp3");
        track.created = object.Wide("created");
        track.bitRate = object.Number("bitRate");
        track.durationSeconds = object.Number("duration");
        track.year = object.Number("year");
        track.trackNumber = object.Number("track");
        track.discNumber = object.Number("discNumber");
        track.rating = object.Number("userRating");
        track.size = object.Number<long long>("size");
        track.playCount = object.Number("playCount");
        track.played = object.Wide("played");
        if (const auto gain = object.Find("replayGain")) {
            if (const auto length = BalancedLength(object.Text(), *gain, '{')) {
                const Object values(object.Text().substr(*gain, *length));
                // Navidrome says 0 for a track without a gain; AIMP may still find one in the file.
                if (values.Fraction("trackGain").value_or(0) != 0) {
                    track.trackGain = values.Fraction("trackGain");
                    track.trackPeak = values.Fraction("trackPeak");
                }
                if (values.Fraction("albumGain").value_or(0) != 0) {
                    track.albumGain = values.Fraction("albumGain");
                    track.albumPeak = values.Fraction("albumPeak");
                }
            }
        }
        const auto starred = object.Find("starred"); // a timestamp, or true on some servers
        track.starred = starred && (object.String("starred") || object.Text().substr(*starred, 4) == "true");
        tracks.push_back(std::move(track));
    }
    return tracks;
}

LyricsText ParseLyrics(const std::string& json) {
    LyricsText best;
    for (const auto& version : ExtractObjectsForKey(json, "structuredLyrics")) {
        LyricsText lyrics{ .synced = true };
        const int offset = Object(version).Number("offset"); // positive: the lines come sooner
        const auto lines = ExtractObjectsForKey(version, "line");
        for (const auto& text : lines) {
            lyrics.synced &= Object(text).Find("start").has_value();
        }
        for (const auto& text : lines) {
            const Object line(text);
            if (lyrics.synced) {
                const int time = std::max(0, line.Number("start") - offset);
                lyrics.text += std::format(L"[{:02}:{:02}.{:02}]", time / 60000, time / 1000 % 60, time / 10 % 100);
            }
            lyrics.text += line.Wide("value") + L"\r\n";
        }
        // The server may hold several versions: the first timed one, or else the first.
        if (!lines.empty() && (best.text.empty() || (lyrics.synced && !best.synced))) {
            best = std::move(lyrics);
        }
    }
    return best;
}

std::vector<TrackInfo> ParseAlbumTracks(const std::string& json) {
    auto tracks = ParseTrackArray(json, "song");
    const std::string_view text = json;
    const auto pos = FindKeyValue(text, "album");
    if (const auto length = pos ? BalancedLength(text, *pos, '{') : std::nullopt) {
        const Object album(text.substr(*pos, *length));
        auto credit = album.Wide("displayArtist");
        if (credit.empty()) credit = album.Wide("artist");
        for (auto& track : tracks) {
            if (track.albumArtist.empty()) track.albumArtist = credit;
        }
    }
    return tracks;
}

std::vector<PlaylistInfo> ParsePlaylists(const std::string& json, const std::string& key) {
    std::vector<PlaylistInfo> playlists;
    for (const auto& text : ExtractObjectsForKey(json, key)) {
        const Object object(text);
        PlaylistInfo playlist;
        playlist.id = object.Wide("id");
        playlist.name = object.Wide("name");
        playlist.owner = object.Wide("owner");
        playlist.songIds = object.WideArray("songIds");
        playlist.songCount = object.Number("songCount");
        playlist.durationSeconds = object.Number("duration");
        if (!playlist.id.empty()) {
            playlists.push_back(std::move(playlist));
        }
    }
    return playlists;
}

std::vector<AlbumInfo> ParseAlbums(const std::string& json, const std::string& key) {
    std::vector<AlbumInfo> albums;
    for (const auto& text : ExtractObjectsForKey(json, key)) {
        const Object object(text);
        AlbumInfo album;
        album.id = object.Wide("id");
        for (const auto name : {"name", "title", "album"}) {
            if (const auto value = object.String(name)) {
                album.name = Utf8ToWideString(*value);
                break;
            }
        }
        album.artist = object.Wide("artist");
        album.artistId = object.Wide("artistId");
        album.coverArt = object.Wide("coverArt");
        album.genre = object.Wide("genre");
        album.created = object.Wide("created");
        album.songCount = object.Number("songCount");
        album.durationSeconds = object.Number("duration");
        album.year = object.Number("year");
        if (!album.id.empty()) {
            albums.push_back(std::move(album));
        }
    }
    return albums;
}
