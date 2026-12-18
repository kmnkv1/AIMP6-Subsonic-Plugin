// libFuzzer target for everything that parses bytes from the network or from the disk cache.
// Build: cmake -DAIMP_SUBSONIC_FUZZ=ON (MSVC, x64), target aimp_subsonic_fuzz.
// Run:   aimp_subsonic_fuzz.exe <work dir> tests/fuzz-corpus -max_total_time=60
#include <cstddef>
#include <cstdint>
#include <string>
#include <windows.h>

#include "LibraryIndex.h"
#include "PlaylistBridge.h"
#include "SimpleJson.h"
#include "Url.h"

HMODULE g_moduleHandle = nullptr;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string text(reinterpret_cast<const char*>(data), size);

    // Server responses.
    ParseTrackArray(text, "song");
    ParseTrackArray(text, "entry");
    ParseAlbumTracks(text);
    ParseAlbums(text, "album");
    ParsePlaylists(text);
    ParseArtists(text);
    JsonGetString(text, "status");
    JsonGetInt(text, "count");
    JsonGetBool(text, "scanning");
    JsonGetStringArray(text, "serverIds");

    // The index cache, and the code that then walks what was read.
    if (const auto index = LibraryIndex::FromJson(text)) {
        for (const LibraryNode& section : index->ChildNodes(L"")) {
            index->NodeTracks(section.token);
            for (const LibraryNode& node : index->ChildNodes(section.token)) {
                index->NodeTracks(node.token);
                index->ChildNodes(node.token);
            }
        }
        index->Search(index->NodeTracks(NodeToken::Tracks), L"a b");
        LibraryIndex::FromJson(index->ToJson());
    }

    // Stream URLs come back from AIMP's playlists.
    PlaylistBridge::ExtractSubsonicSongId(Utf8ToWideString(text));
    return 0;
}
