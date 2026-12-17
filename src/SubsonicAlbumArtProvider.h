#pragma once

#include <filesystem>
#include <memory>
#include <mutex>

#include "apiAlbumArt.h"
#include "apiCore.h"

#include "AimpString.h"
#include "ComBase.h"
#include "LibraryIndex.h"
#include "SubsonicClient.h"

// Album art for Subsonic tracks, kept in <DataDirectory>/cache/covers.
// AIMP asks from its own worker threads: for the playing track through the album art
// service, for Music Library thumbnails through the storage (GetForSong).
class SubsonicAlbumArtProvider final : public IAIMPExtensionAlbumArtProvider3, public ComBase {
public:
    SubsonicAlbumArtProvider(IAIMPCore* core, LibraryStore* store) : core_(core), store_(store) {}

    void SetClient(std::shared_ptr<SubsonicClient> client);

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }
    HRESULT WINAPI Get(IAIMPFileInfo* FileInfo, IAIMPAlbumArtRequest* Request, IAIMPImageContainer** Image) override;
    DWORD WINAPI GetCategory() override { return AIMP_ALBUMART_PROVIDER_CATEGORY_INTERNET; }

    HRESULT GetForSong(const std::wstring& songId, IAIMPAlbumArtRequest* request, IAIMPImageContainer** image);

private:
    HRESULT LoadImage(const std::filesystem::path& path, IAIMPImageContainer** image) const;

    AimpCoreRef core_;
    LibraryStore* store_;
    std::mutex mutex_;
    std::shared_ptr<SubsonicClient> client_;
    std::mutex downloadMutex_;
};
