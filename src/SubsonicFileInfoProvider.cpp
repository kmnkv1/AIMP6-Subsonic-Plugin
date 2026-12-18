#include "Diagnostics.h"
#include "SubsonicFileInfoProvider.h"

#include "PlaylistBridge.h"

HRESULT WINAPI SubsonicFileInfoProvider::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown || riid == IID_IAIMPExtensionFileInfoProvider) {
        *ppvObject = static_cast<IAIMPExtensionFileInfoProvider*>(this);
        AddRef();
        return S_OK;
    }
    *ppvObject = nullptr;
    return E_NOINTERFACE;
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
    return track ? PlaylistBridge::SetFileInfo(core_.get(), Info, uri, *track) : E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicFileInfoProvider::GetFileInfo");
    return E_FAIL;
}
