#include "PlaylistBridge.h"

#include "AimpString.h"
#include "Url.h"

namespace {

void SetString(IAIMPCore* core, IAIMPFileInfo* info, int propId, const std::wstring& value) {
    if (value.empty()) {
        return;
    }
    if (IAIMPString* str = MakeAimpString(core, value)) {
        info->SetValueAsObject(propId, str);
        str->Release();
    }
}

void SetNumber(IAIMPCore* core, IAIMPFileInfo* info, int propId, int value) {
    if (value > 0) {
        SetString(core, info, propId, std::to_wstring(value));
    }
}

} // namespace

namespace PlaylistBridge {

std::wstring ExtractSubsonicSongId(const std::wstring& uri) {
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
    return ExtractSubsonicSongId(GetFileInfoString(info, AIMP_FILEINFO_PROPID_FILENAME));
}

std::wstring GetFileInfoString(IAIMPFileInfo* info, int propId) {
    IAIMPString* value = nullptr;
    std::wstring result;
    if (info && SUCCEEDED(info->GetValueAsObject(propId, IID_IAIMPString, reinterpret_cast<void**>(&value))) && value) {
        result = FromAimpString(value);
        value->Release();
    }
    return result;
}

HRESULT SetFileInfo(IAIMPCore* core, IAIMPFileInfo* info, const std::wstring& uri, const TrackInfo& track) {
    if (!info) {
        return E_POINTER;
    }
    SetString(core, info, AIMP_FILEINFO_PROPID_FILENAME, uri);
    SetString(core, info, AIMP_FILEINFO_PROPID_TITLE, track.title);
    SetString(core, info, AIMP_FILEINFO_PROPID_ARTIST, track.artist);
    SetString(core, info, AIMP_FILEINFO_PROPID_ALBUM, track.album);
    SetString(core, info, AIMP_FILEINFO_PROPID_ALBUMARTIST, track.albumArtist);
    SetString(core, info, AIMP_FILEINFO_PROPID_GENRE, track.genre);
    SetNumber(core, info, AIMP_FILEINFO_PROPID_DATE, track.year);
    SetNumber(core, info, AIMP_FILEINFO_PROPID_TRACKNUMBER, track.trackNumber);
    SetNumber(core, info, AIMP_FILEINFO_PROPID_DISKNUMBER, track.discNumber);
    if (track.durationSeconds > 0) {
        info->SetValueAsFloat(AIMP_FILEINFO_PROPID_DURATION, track.durationSeconds);
    }
    if (track.size > 0) {
        info->SetValueAsInt64(AIMP_FILEINFO_PROPID_FILESIZE, track.size);
    }
    if (track.bitRate > 0) {
        info->SetValueAsInt32(AIMP_FILEINFO_PROPID_BITRATE, track.bitRate);
    }
    return S_OK;
}

} // namespace PlaylistBridge
