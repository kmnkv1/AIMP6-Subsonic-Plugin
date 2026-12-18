#include "Diagnostics.h"
#include "SubsonicAlbumArtProvider.h"

#include <fstream>
#include <iterator>
#include <vector>

#include "Config.h"
#include "PlaylistBridge.h"
#include "Url.h"

void SubsonicAlbumArtProvider::SetClient(std::shared_ptr<SubsonicClient> client) {
    std::lock_guard lock(mutex_);
    client_ = std::move(client);
}

HRESULT WINAPI SubsonicAlbumArtProvider::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == IID_IAIMPExtensionAlbumArtProvider3) {
        *ppvObject = static_cast<IAIMPExtensionAlbumArtProvider3*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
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

    IAIMPString* cacheKey = MakeAimpString(core_.get(), L"aimp-subsonic-cover:" + coverId);
    HRESULT hr = E_FAIL;
    if (Request && cacheKey && SUCCEEDED(Request->CacheGet(cacheKey, Image)) && *Image) {
        hr = S_OK;
    } else {
        const auto path = DataDirectory() / L"cache" / L"covers" / (Md5Hex(coverId) + L".img");
        hr = LoadImage(path, Image);
        if (FAILED(hr)) {
            std::shared_ptr<SubsonicClient> client;
            {
                std::lock_guard lock(mutex_);
                client = client_;
            }
            // One download at a time; a second request for the same cover finds the file.
            std::lock_guard download(downloadMutex_);
            hr = LoadImage(path, Image);
            if (FAILED(hr) && client && client->DownloadCoverArt(coverId, path)) {
                hr = LoadImage(path, Image);
            }
        }
        if (SUCCEEDED(hr) && Request && cacheKey) {
            Request->CachePut(cacheKey, Image);
        }
    }
    SafeRelease(cacheKey);
    return hr;
}

HRESULT SubsonicAlbumArtProvider::LoadImage(const std::filesystem::path& path, IAIMPImageContainer** image) const {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return E_FAIL;
    }
    const std::vector<char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        return E_FAIL;
    }
    IAIMPImageContainer* container = nullptr;
    if (FAILED(core_.get()->CreateObject(IID_IAIMPImageContainer, reinterpret_cast<void**>(&container))) || !container) {
        return E_FAIL;
    }
    if (FAILED(container->SetDataSize(static_cast<DWORD>(bytes.size()))) || !container->GetData()) {
        container->Release();
        return E_FAIL;
    }
    std::copy(bytes.begin(), bytes.end(), container->GetData());
    *image = container;
    return S_OK;
}
