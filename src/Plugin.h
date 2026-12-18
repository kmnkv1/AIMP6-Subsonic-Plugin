#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include "apiActions.h"
#include "apiAlbumArt.h"
#include "apiCore.h"
#include "apiFileManager.h"
#include "apiMenu.h"
#include "apiMessages.h"
#include "apiMusicLibrary.h"
#include "apiPlaylists.h"
#include "apiPlugin.h"
#include "apiThreading.h"

#include "Aimp.h"
#include "Client.h"
#include "Library.h"
#include "Options.h"

// Album art for Subsonic tracks, kept in <DataDirectory>/cache/covers.
// AIMP asks from its own worker threads: for the playing track through the album art
// service, for Music Library thumbnails through the storage (GetForSong).
class SubsonicAlbumArtProvider : public ComObject<IAIMPExtensionAlbumArtProvider3> {
public:
    SubsonicAlbumArtProvider(IAIMPCore* core, LibraryStore* store)
        : ComObject(IID_IAIMPExtensionAlbumArtProvider3), core_(core), store_(store) {}

    void SetClient(std::shared_ptr<SubsonicClient> client);

    HRESULT WINAPI Get(IAIMPFileInfo* FileInfo, IAIMPAlbumArtRequest* Request, IAIMPImageContainer** Image) override;
    DWORD WINAPI GetCategory() override { return AIMP_ALBUMART_PROVIDER_CATEGORY_INTERNET; }

    HRESULT GetForSong(const std::wstring& songId, IAIMPAlbumArtRequest* request, IAIMPImageContainer** image);

private:
    HRESULT LoadImage(const std::filesystem::path& path, IAIMPImageContainer** image) const;

    ComPtr<IAIMPCore> core_;
    LibraryStore* store_;
    std::mutex mutex_;
    std::shared_ptr<SubsonicClient> client_;
    std::mutex downloadMutex_;
};

// Gives AIMP the tags of Subsonic stream URLs straight from the local index.
// It never goes to the network: AIMP calls it for every file it lists.
class SubsonicFileInfoProvider : public ComObject<IAIMPExtensionFileInfoProvider> {
public:
    SubsonicFileInfoProvider(IAIMPCore* core, LibraryStore* store)
        : ComObject(IID_IAIMPExtensionFileInfoProvider), core_(core), store_(store) {}

    HRESULT WINAPI GetFileInfo(IAIMPString* FileURI, IAIMPFileInfo* Info) override;

private:
    ComPtr<IAIMPCore> core_;
    LibraryStore* store_;
};

// The "Subsonic" tab of AIMP's Music Library.
//
// AIMP asks two things: the children of a tree node (grouping tree provider)
// and the table rows for the selected node plus the quick-search text (data
// provider). Both are answered from the in-memory LibraryIndex snapshot, so
// no call here ever touches the network.
class SubsonicMusicLibraryStorage :
    public IAIMPMLExtensionDataStorage,
    public IAIMPMLDataProvider,
    public IAIMPMLGroupingTreeDataProvider,
    public IAIMPMLAlbumArtProvider2,
    public ComBase {
public:
    SubsonicMusicLibraryStorage(IAIMPCore* core, LibraryStore* store, SubsonicAlbumArtProvider* covers);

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
    ComPtr<IAIMPMLDataField> CreateField(const wchar_t* name, int type, int flags);
    std::shared_ptr<SubsonicClient> Client() const;

    ComPtr<IAIMPCore> core_;
    LibraryStore* store_;
    ComPtr<SubsonicAlbumArtProvider> covers_;
    ComPtr<IAIMPMLDataStorageManager> manager_;
    mutable std::mutex mutex_;
    std::shared_ptr<SubsonicClient> client_;
    bool refreshing_{false};
};

class AimpSubsonicPlugin final : public IAIMPPlugin, public IAIMPMessageHook, public ComBase {
public:
    AimpSubsonicPlugin() = default;
    ~AimpSubsonicPlugin() override;

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override;
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }

    TChar* WINAPI InfoGet(int Index) override;
    DWORD WINAPI InfoGetCategories() override;
    HRESULT WINAPI Initialize(IAIMPCore* Core) override;
    HRESULT WINAPI Finalize() override;
    void WINAPI SystemNotification(int NotifyID, IUnknown* Data) override;
    void WINAPI CoreMessage(DWORD AMessage, int AParam1, void* AParam2, HRESULT* AResult) override;

    enum class RefreshReason {
        Automatic,       // startup and periodic check: silent
        Manual,          // menu command: full reload, reports the result
        ImportPlaylists, // menu command: reload, then create AIMP playlists
    };
    void RefreshLibrary(RefreshReason reason);
    void OpenSettings();

private:
    // Called by the options frame after it saved the settings.
    void ApplyConfig(const SubsonicConfig& config);
    // For the "Test connection" button: pings the server on its own thread and
    // reports on the main thread. A new test cancels the one still running.
    void TestConnection(const SubsonicConfig& config, std::function<void(bool ok, std::wstring error)> done);
    void RegisterExtension(REFIID serviceId, IUnknown* extension);
    void RegisterMenu();
    void RunOnMainThread(std::function<void()> action);
    void OnRefreshFinished(RefreshReason reason, bool ok, bool changed, const std::wstring& error);
    void SyncPlaylists(bool createMissing, int* created, int* updated);
    void OnPlaybackEvent(bool started);
    void StopConnectionTest();
    // Asks GitHub for a newer release: on its own at most once a day and only if the setting allows,
    // at once when the user asks (`manual`), who then also hears about "nothing new" and failures.
    void CheckForUpdates(bool manual);
    void InstallUpdate();
    void ShowUpdate(const std::wstring& status);

    ComPtr<IAIMPCore> core_;
    ComPtr<IAIMPServiceThreads> threads_;
    ComPtr<IAIMPServiceMessageDispatcher> dispatcher_;
    SubsonicConfig config_;
    std::shared_ptr<SubsonicClient> client_; // null until the server is configured
    LibraryStore store_;
    Worker worker_;
    std::shared_ptr<SubsonicClient> testClient_;
    std::thread testThread_;
    std::unique_ptr<PlaybackTracker> tracker_;
    Updater updater_;
    std::optional<UpdateInfo> update_; // a newer release that can be installed
    bool installing_{false};
    int manualChecks_{0}; // checks the user asked for that have not answered yet
    std::vector<ComPtr<IAIMPMenuItem>> updateMenuItems_; // hidden until there is an update
    ComPtr<SubsonicMusicLibraryStorage> musicLibrary_;
    ComPtr<SubsonicAlbumArtProvider> albumArt_;
    ComPtr<SubsonicFileInfoProvider> fileInfo_;
    ComPtr<SubsonicOptionsFrame> optionsFrame_;
    std::vector<ComPtr<IUnknown>> extensions_;
    // Main-thread tasks may outlive Finalize(); they check this flag before touching the plugin.
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
    bool refreshRunning_{false};
    bool refreshAgain_{false}; // a refresh was asked for while one was running
    bool loaded_{false};
};
