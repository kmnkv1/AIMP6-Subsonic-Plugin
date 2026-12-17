#pragma once

#include "apiFileManager.h"

#include "AimpString.h"
#include "ComBase.h"
#include "LibraryIndex.h"

// Gives AIMP the tags of Subsonic stream URLs straight from the local index.
// It never goes to the network: AIMP calls it for every file it lists.
class SubsonicFileInfoProvider final : public IAIMPExtensionFileInfoProvider, public ComBase {
public:
    SubsonicFileInfoProvider(IAIMPCore* core, LibraryStore* store) : core_(core), store_(store) {}

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }
    HRESULT WINAPI GetFileInfo(IAIMPString* FileURI, IAIMPFileInfo* Info) override;

private:
    AimpCoreRef core_;
    LibraryStore* store_;
};
