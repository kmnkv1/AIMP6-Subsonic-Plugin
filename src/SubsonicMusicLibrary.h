#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "apiCore.h"
#include "apiMusicLibrary.h"

#include "AimpString.h"
#include "ComBase.h"
#include "LibraryIndex.h"
#include "SubsonicAlbumArtProvider.h"
#include "SubsonicClient.h"

// The "Subsonic" tab of AIMP's Music Library.
//
// AIMP asks two things: the children of a tree node (grouping tree provider)
// and the table rows for the selected node plus the quick-search text (data
// provider). Both are answered from the in-memory LibraryIndex snapshot, so
// no call here ever touches the network.
class SubsonicMusicLibraryStorage final :
    public IAIMPMLExtensionDataStorage,
    public IAIMPMLDataProvider,
    public IAIMPMLGroupingTreeDataProvider,
    public IAIMPMLAlbumArtProvider2,
    public ComBase {
public:
    SubsonicMusicLibraryStorage(IAIMPCore* core, LibraryStore* store, SubsonicAlbumArtProvider* covers);
    ~SubsonicMusicLibraryStorage() override;

    void SetClient(std::shared_ptr<SubsonicClient> client);
    // Shown instead of an empty table, e.g. while the first index is loading.
    void SetRefreshing(bool refreshing);
    // Main thread only: makes AIMP reload the tree and the table.
    void NotifyChanged();
    // Removes the grouping 1.x left in AIMP's saved view; AIMP would otherwise
    // restore it and show it instead of the built-in tree.
    void SelectBuiltInTree();

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }

    // IAIMPPropertyList
    void WINAPI BeginUpdate() override {}
    void WINAPI EndUpdate() override {}
    HRESULT WINAPI Reset() override { return S_OK; }
    HRESULT WINAPI GetValueAsFloat(int, double*) override { return E_INVALIDARG; }
    HRESULT WINAPI GetValueAsInt32(int PropertyID, int* Value) override;
    HRESULT WINAPI GetValueAsInt64(int, INT64*) override { return E_INVALIDARG; }
    HRESULT WINAPI GetValueAsObject(int PropertyID, REFIID IID, void** Value) override;
    HRESULT WINAPI SetValueAsFloat(int, const double) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsInt32(int, int) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsInt64(int, const INT64) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsObject(int, IUnknown*) override { return E_NOTIMPL; }

    // IAIMPMLExtensionDataStorage
    void WINAPI Finalize() override;
    void WINAPI Initialize(IAIMPMLDataStorageManager* Manager) override;
    HRESULT WINAPI ConfigLoad(IAIMPConfig*, IAIMPString*) override { return S_OK; }
    HRESULT WINAPI ConfigSave(IAIMPConfig*, IAIMPString*) override { return S_OK; }
    HRESULT WINAPI GetFields(int Schema, IAIMPObjectList** List) override;
    HRESULT WINAPI GetGroupingPresets(int Schema, IAIMPMLGroupingPresets* Presets) override;
    void WINAPI FlushCache(int) override {}

    // IAIMPMLDataProvider
    HRESULT WINAPI GetData(IAIMPObjectList* Fields, IAIMPMLDataFilter* Filter, IUnknown** Data) override;

    // IAIMPMLGroupingTreeDataProvider
    HRESULT WINAPI AppendFilter(IAIMPMLDataFilterGroup* Filter, IAIMPMLGroupingTreeSelection* Selection) override;
    DWORD WINAPI GetCapabilities() override;
    HRESULT WINAPI GetData(IAIMPMLGroupingTreeSelection* Selection, IAIMPMLGroupingTreeDataProviderSelection** Data) override;
    HRESULT WINAPI GetFieldForAlphabeticIndex(IAIMPString** FieldName) override;

    // IAIMPMLAlbumArtProvider2: covers for the thumbnail and group views of the library
    HRESULT WINAPI Get(IAIMPObjectList* Fields, VarValue* Values, IAIMPAlbumArtRequest* Request, IAIMPImageContainer** Image) override;

private:
    IAIMPMLDataField* CreateField(const wchar_t* name, int type, int flags);
    std::shared_ptr<SubsonicClient> Client() const;

    AimpCoreRef core_;
    LibraryStore* store_;
    SubsonicAlbumArtProvider* covers_;
    IAIMPMLDataStorageManager* manager_{nullptr};
    mutable std::mutex mutex_;
    std::shared_ptr<SubsonicClient> client_;
    bool refreshing_{false};
};
