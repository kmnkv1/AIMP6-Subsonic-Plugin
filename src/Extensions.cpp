// What AIMP asks about a single track: the address to play, tags, cover and lyrics.
#include "Plugin.h"

#include <algorithm>

#include <windows.h>

#include "Common.h"
#include "Library.h"

HRESULT WINAPI SubsonicPlayerHook::OnCheckURL(IAIMPString* URL, BOOL* Handled) try {
    if (!URL || !Handled) {
        return E_POINTER;
    }
    const std::wstring uri = FromAimpString(URL);
    const std::wstring songId = PlaylistBridge::ExtractSubsonicSongId(uri);
    const auto client = client_->load();
    // A stream URL from version 2.0 and older may belong to another server: this one's tracks are in the index.
    if (songId.empty() || !client || (uri.starts_with(L"http") && !store_->Get()->FindTrack(songId))) {
        return E_FAIL;
    }
    const std::wstring url = client->BuildStreamUrl(songId);
    *Handled = SUCCEEDED(URL->SetData(const_cast<TChar*>(url.data()), static_cast<int>(url.size())));
    return *Handled ? S_OK : E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicPlayerHook::OnCheckURL");
    return E_FAIL;
}

HRESULT WINAPI SubsonicLyricsProvider::Get(IAIMPTaskOwner*, IAIMPFileInfo* FileInfo, DWORD, IAIMPLyrics* Lyrics) try {
    const std::wstring songId = PlaylistBridge::ExtractSubsonicSongId(FileInfo);
    const auto client = client_->load();
    if (songId.empty() || !client || !Lyrics) {
        return E_FAIL;
    }
    const auto lyrics = client->GetLyrics(songId);
    if (!lyrics || lyrics->text.empty()) {
        return E_FAIL;
    }
    return Lyrics->LoadFromString(MakeAimpString(core_.Get(), lyrics->text).Get(), lyrics->synced ? AIMP_LYRICS_FORMAT_LRC : AIMP_LYRICS_FORMAT_TXT);
} catch (...) {
    LogCurrentException("SubsonicLyricsProvider::Get");
    return E_FAIL;
}

HRESULT WINAPI SubsonicAlbumArtProvider::Get(IAIMPFileInfo* FileInfo, IAIMPAlbumArtRequest* Request, IAIMPImageContainer** Image) try {
    if (!Image) {
        return E_POINTER;
    }
    *Image = nullptr;
    return GetForSong(PlaylistBridge::ExtractSubsonicSongId(FileInfo), Request, Image);
} catch (...) {
    LogCurrentException("SubsonicAlbumArtProvider::Get");
    return E_FAIL;
}

HRESULT SubsonicAlbumArtProvider::GetForSong(const std::wstring& songId, IAIMPAlbumArtRequest* Request, IAIMPImageContainer** Image) {
    if (songId.empty()) {
        return E_FAIL;
    }
    const LibraryIndexPtr index = store_->Get();
    const TrackInfo* track = index->FindTrack(songId);
    if (!track) {
        return E_FAIL;
    }
    // One cover per album: Navidrome gives every track its own cover id, which would
    // download the same picture once per track.
    const AlbumInfo* album = index->FindAlbum(track->albumId);
    const std::wstring coverId = album && !album->coverArt.empty() ? album->coverArt
        : !track->coverArt.empty() ? track->coverArt : track->albumId;
    if (coverId.empty()) {
        return E_FAIL;
    }

    const auto cacheKey = MakeAimpString(core_.Get(), L"aimp-subsonic-cover:" + coverId);
    HRESULT hr = E_FAIL;
    if (Request && cacheKey && SUCCEEDED(Request->CacheGet(cacheKey.Get(), Image)) && *Image) {
        hr = S_OK;
    } else {
        const auto path = DataDirectory() / L"cache" / L"covers" / (Md5Hex(coverId) + L".img");
        hr = LoadImage(path, Image);
        if (FAILED(hr)) {
            const auto client = client_->load();
            // One download at a time; a second request for the same cover finds the file.
            std::lock_guard download(downloadMutex_);
            hr = LoadImage(path, Image);
            if (FAILED(hr) && client && client->DownloadCoverArt(coverId, path)) {
                hr = LoadImage(path, Image);
            }
        }
        if (SUCCEEDED(hr) && Request && cacheKey) {
            Request->CachePut(cacheKey.Get(), Image);
        }
    }
    return hr;
}

HRESULT SubsonicAlbumArtProvider::LoadImage(const std::filesystem::path& path, IAIMPImageContainer** image) const {
    const std::string bytes = ReadFile(path);
    if (bytes.empty()) {
        return E_FAIL;
    }
    auto container = Create<IAIMPImageContainer>(core_.Get(), IID_IAIMPImageContainer);
    if (!container || FAILED(container->SetDataSize(static_cast<DWORD>(bytes.size()))) || !container->GetData()) {
        return E_FAIL;
    }
    std::copy(bytes.begin(), bytes.end(), container->GetData());
    *image = container.Detach();
    return S_OK;
}

HRESULT WINAPI SubsonicFileInfoProvider::GetFileInfo(IAIMPString* FileURI, IAIMPFileInfo* Info) try {
    if (!FileURI || !Info) {
        return E_POINTER;
    }
    const std::wstring uri = FromAimpString(FileURI);
    const std::wstring songId = PlaylistBridge::ExtractSubsonicSongId(uri);
    if (songId.empty()) {
        return E_FAIL;
    }
    const LibraryIndexPtr index = store_->Get();
    const TrackInfo* track = index->FindTrack(songId);
    return track ? PlaylistBridge::SetFileInfo(core_.Get(), Info, uri, *track) : E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicFileInfoProvider::GetFileInfo");
    return E_FAIL;
}
