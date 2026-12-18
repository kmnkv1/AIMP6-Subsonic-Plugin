#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "apiActions.h"
#include "apiMenu.h"
#include "apiMessages.h"
#include "apiPlaylists.h"
#include "apiPlugin.h"
#include "apiThreading.h"

#include "AimpString.h"
#include "ComBase.h"
#include "LibraryIndex.h"
#include "PlaybackTracker.h"
#include "SubsonicAlbumArtProvider.h"
#include "SubsonicClient.h"
#include "SubsonicFileInfoProvider.h"
#include "SubsonicMusicLibrary.h"
#include "Worker.h"

class SubsonicOptionsFrame;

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

    AimpCoreRef core_;
    IAIMPServiceThreads* threads_{nullptr};
    IAIMPServiceMessageDispatcher* dispatcher_{nullptr};
    SubsonicConfig config_;
    std::shared_ptr<SubsonicClient> client_; // null until the server is configured
    LibraryStore store_;
    Worker worker_;
    std::shared_ptr<SubsonicClient> testClient_;
    std::thread testThread_;
    std::unique_ptr<PlaybackTracker> tracker_;
    SubsonicMusicLibraryStorage* musicLibrary_{nullptr};
    SubsonicAlbumArtProvider* albumArt_{nullptr};
    SubsonicFileInfoProvider* fileInfo_{nullptr};
    SubsonicOptionsFrame* optionsFrame_{nullptr};
    std::vector<IUnknown*> extensions_;
    // Main-thread tasks may outlive Finalize(); they check this flag before touching the plugin.
    std::shared_ptr<bool> alive_{std::make_shared<bool>(true)};
    bool refreshRunning_{false};
    bool refreshAgain_{false}; // a refresh was asked for while one was running
    bool loaded_{false};
};
