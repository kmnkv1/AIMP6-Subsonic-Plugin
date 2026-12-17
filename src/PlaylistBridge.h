#pragma once

#include <string>

#include "apiCore.h"
#include "apiFileManager.h"

#include "SimpleJson.h"

// Glue between Subsonic tracks and AIMP file info objects.
namespace PlaylistBridge {

// Song id of a stream URL produced by this plugin (any version), or empty for anything else.
// Called for every file AIMP touches, so it must stay cheap.
std::wstring ExtractSubsonicSongId(const std::wstring& uri);
std::wstring ExtractSubsonicSongId(IAIMPFileInfo* info);

std::wstring GetFileInfoString(IAIMPFileInfo* info, int propId);
HRESULT SetFileInfo(IAIMPCore* core, IAIMPFileInfo* info, const std::wstring& uri, const TrackInfo& track);

} // namespace PlaylistBridge
