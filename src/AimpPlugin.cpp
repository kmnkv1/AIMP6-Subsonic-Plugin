#include "AimpPlugin.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

#include "apiMUI.h"
#include "apiOptions.h"
#include "apiPlayer.h"

#include "Config.h"
#include "Diagnostics.h"
#include "PlaylistBridge.h"
#include "SubsonicOptionsFrame.h"
#include "Url.h"
#include "Version.h"
#include "i18n.h"

using L10n::Tr;

namespace {

constexpr std::chrono::minutes kAutoRefreshInterval{10};
constexpr int kMinAimpVersionId = 6000; // XYYZ, i.e. 6.00.0

class LambdaTask final : public IAIMPTask, public ComBase {
public:
    explicit LambdaTask(std::function<void()> action) : action_(std::move(action)) {}

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IAIMPTask) {
            *ppvObject = static_cast<IAIMPTask*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }
    void WINAPI Execute(IAIMPTaskOwner*) override { action_(); }

private:
    std::function<void()> action_;
};

class MenuAction final : public IAIMPActionEvent, public ComBase {
public:
    explicit MenuAction(std::function<void()> action) : action_(std::move(action)) {}

    HRESULT WINAPI QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) {
            return E_POINTER;
        }
        if (riid == IID_IUnknown || riid == IID_IAIMPActionEvent) {
            *ppvObject = static_cast<IAIMPActionEvent*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return AddRefImpl(); }
    ULONG WINAPI Release() override { return ReleaseImpl(); }
    void WINAPI OnExecute(IUnknown*) override { action_(); }

private:
    std::function<void()> action_;
};

std::wstring GetPropertyString(IUnknown* object, int propId) {
    std::wstring result;
    IAIMPPropertyList* props = nullptr;
    if (object && SUCCEEDED(object->QueryInterface(IID_IAIMPPropertyList, reinterpret_cast<void**>(&props))) && props) {
        IAIMPString* value = nullptr;
        if (SUCCEEDED(props->GetValueAsObject(propId, IID_IAIMPString, reinterpret_cast<void**>(&value))) && value) {
            result = FromAimpString(value);
            value->Release();
        }
        props->Release();
    }
    return result;
}

void SetPropertyString(IAIMPCore* core, IAIMPPropertyList* props, int propId, const std::wstring& value) {
    if (IAIMPString* str = MakeAimpString(core, value)) {
        props->SetValueAsObject(propId, str);
        str->Release();
    }
}

// Server playlist id -> AIMP playlist id, for playlists created by "Import server playlists".
// Same file and format as 1.0.0.
std::filesystem::path PlaylistLinksPath(const SubsonicClient& client) {
    return DataDirectory() / L"cache" / L"metadata" / (client.MetadataCacheKey() + L".playlists.json");
}

std::map<std::wstring, std::wstring> LoadPlaylistLinks(const std::filesystem::path& path) {
    std::map<std::wstring, std::wstring> links;
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return links;
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    const std::string text = buffer.str();
    const auto serverIds = JsonGetStringArray(text, "serverIds");
    const auto aimpIds = JsonGetStringArray(text, "aimpIds");
    for (size_t i = 0; i < serverIds.size() && i < aimpIds.size(); ++i) {
        links[Utf8ToWideString(serverIds[i])] = Utf8ToWideString(aimpIds[i]);
    }
    return links;
}

void SavePlaylistLinks(const std::filesystem::path& path, const std::map<std::wstring, std::wstring>& links) {
    // Playlist ids are GUIDs and server ids are alphanumeric: no JSON escaping is needed.
    std::string serverIds;
    std::string aimpIds;
    for (const auto& [serverId, aimpId] : links) {
        serverIds += (serverIds.empty() ? "\"" : ",\"") + WideToUtf8(serverId) + "\"";
        aimpIds += (aimpIds.empty() ? "\"" : ",\"") + WideToUtf8(aimpId) + "\"";
    }
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "{\"version\":1,\"serverIds\":[" << serverIds << "],\"aimpIds\":[" << aimpIds << "]}";
}

std::vector<std::wstring> PlaylistSongIds(IAIMPPlaylist* playlist);

// A playlist that holds anything but Subsonic tracks is the user's own: never rewrite it.
bool HasForeignItems(IAIMPPlaylist* playlist) {
    const auto ids = PlaylistSongIds(playlist);
    return std::find(ids.begin(), ids.end(), std::wstring()) != ids.end();
}

std::vector<std::wstring> PlaylistSongIds(IAIMPPlaylist* playlist) {
    std::vector<std::wstring> ids;
    const int count = playlist->GetItemCount();
    ids.reserve(count);
    for (int i = 0; i < count; ++i) {
        IAIMPPlaylistItem* item = nullptr;
        if (SUCCEEDED(playlist->GetItem(i, IID_IAIMPPlaylistItem, reinterpret_cast<void**>(&item))) && item) {
            ids.push_back(PlaylistBridge::ExtractSubsonicSongId(GetPropertyString(item, AIMP_PLAYLISTITEM_PROPID_FILENAME)));
            item->Release();
        }
    }
    return ids;
}

} // namespace

void Worker::Start(std::function<void()> tick, std::chrono::seconds interval) {
    tick_ = std::move(tick);
    interval_ = interval;
    thread_ = std::thread([this] { Run(); });
}

void Worker::Post(std::function<void()> job) {
    {
        std::lock_guard lock(mutex_);
        if (stopping_) {
            return;
        }
        jobs_.push_back(std::move(job));
    }
    wake_.notify_one();
}

void Worker::Stop() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
        jobs_.clear();
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void Worker::Run() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        if (jobs_.empty()) {
            const bool woken = wake_.wait_for(lock, interval_, [this] { return stopping_ || !jobs_.empty(); });
            if (!woken && tick_) {
                lock.unlock();
                tick_();
                lock.lock();
            }
            continue;
        }
        auto job = std::move(jobs_.front());
        jobs_.pop_front();
        lock.unlock();
        job();
        lock.lock();
    }
}

AimpSubsonicPlugin::~AimpSubsonicPlugin() {
    Finalize();
}

HRESULT WINAPI AimpSubsonicPlugin::QueryInterface(REFIID riid, void** ppvObject) {
    if (!ppvObject) {
        return E_POINTER;
    }
    if (riid == IID_IUnknown) {
        *ppvObject = static_cast<IAIMPPlugin*>(this);
    } else if (riid == IID_IAIMPMessageHook) {
        *ppvObject = static_cast<IAIMPMessageHook*>(this);
    } else {
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
}

TChar* WINAPI AimpSubsonicPlugin::InfoGet(int Index) {
    switch (Index) {
    case AIMP_PLUGIN_INFO_NAME:
        return const_cast<TChar*>(L"AIMP Subsonic " AIMP_SUBSONIC_VERSION);
    case AIMP_PLUGIN_INFO_AUTHOR:
        return const_cast<TChar*>(L"Astra");
    case AIMP_PLUGIN_INFO_SHORT_DESCRIPTION:
        return const_cast<TChar*>(Tr(L"Navidrome / Subsonic library inside AIMP.",
            L"Медиатека Navidrome / Subsonic в AIMP.", L"在 AIMP 中使用 Navidrome / Subsonic 音乐库。"));
    case AIMP_PLUGIN_INFO_FULL_DESCRIPTION:
        return const_cast<TChar*>(Tr(L"Browse, search and stream a Navidrome or other Subsonic-compatible server from the Music Library.",
            L"Просмотр, поиск и воспроизведение с сервера Navidrome или другого Subsonic-совместимого сервера прямо из фонотеки.",
            L"在音乐库中浏览、搜索并播放 Navidrome 或其他 Subsonic 兼容服务器上的音乐。"));
    default:
        return const_cast<TChar*>(L"");
    }
}

DWORD WINAPI AimpSubsonicPlugin::InfoGetCategories() {
    return AIMP_PLUGIN_CATEGORY_ADDONS;
}

HRESULT WINAPI AimpSubsonicPlugin::Initialize(IAIMPCore* Core) {
    if (!Core) {
        return E_POINTER;
    }
    // Built against the 6.00 SDK and only ever run on AIMP 6: an older player gets a clean refusal.
    IAIMPServiceVersionInfo* version = nullptr;
    const bool supported = SUCCEEDED(Core->QueryInterface(IID_IAIMPServiceVersionInfo, reinterpret_cast<void**>(&version))) &&
        version && version->GetVersionID() >= kMinAimpVersionId;
    SafeRelease(version);
    if (!supported) {
        return E_FAIL;
    }
    core_.reset(Core);
    InitDataDirectory(Core);

    IAIMPServiceMUI* mui = nullptr;
    if (SUCCEEDED(Core->QueryInterface(IID_IAIMPServiceMUI, reinterpret_cast<void**>(&mui))) && mui) {
        IAIMPString* name = nullptr;
        if (SUCCEEDED(mui->GetName(&name)) && name) {
            L10n::SetLanguage(L10n::Detect(FromAimpString(name)));
            name->Release();
        }
        mui->Release();
    }

    if (FAILED(Core->QueryInterface(IID_IAIMPServiceThreads, reinterpret_cast<void**>(&threads_)))) {
        threads_ = nullptr;
    }
    if (SUCCEEDED(Core->QueryInterface(IID_IAIMPServiceMessageDispatcher, reinterpret_cast<void**>(&dispatcher_))) && dispatcher_) {
        dispatcher_->Hook(static_cast<IAIMPMessageHook*>(this));
    }

    tracker_ = std::make_unique<PlaybackTracker>([this](const std::wstring& songId, bool submission) {
        if (config_.scrobble && client_) {
            worker_.Post([client = client_, songId, submission] { client->Scrobble(songId, submission); });
        }
    });

    albumArt_ = new SubsonicAlbumArtProvider(Core, &store_);
    musicLibrary_ = new SubsonicMusicLibraryStorage(Core, &store_, albumArt_);
    fileInfo_ = new SubsonicFileInfoProvider(Core, &store_);
    optionsFrame_ = new SubsonicOptionsFrame(Core,
        [this](const SubsonicConfig& config) { ApplyConfig(config); },
        [this](const SubsonicConfig& config, SubsonicOptionsFrame::TestDone done) { TestConnection(config, std::move(done)); });

    // The cached index is loaded before AIMP first asks for data, so the library is there at once.
    if (const auto config = LoadPluginConfig(Core)) {
        ApplyConfig(*config);
    }

    RegisterExtension(IID_IAIMPServiceMusicLibrary, static_cast<IAIMPMLExtensionDataStorage*>(musicLibrary_));
    RegisterExtension(IID_IAIMPServiceAlbumArt, static_cast<IAIMPExtensionAlbumArtProvider3*>(albumArt_));
    RegisterExtension(IID_IAIMPServiceFileInfo, static_cast<IAIMPExtensionFileInfoProvider*>(fileInfo_));
    RegisterExtension(IID_IAIMPServiceOptionsDialog, static_cast<IAIMPOptionsDialogFrame*>(optionsFrame_));
    RegisterMenu();

    worker_.Start([this] {
        RunOnMainThread([this] {
            if (config_.autoRefresh) {
                RefreshLibrary(RefreshReason::Automatic);
            }
        });
    }, kAutoRefreshInterval);
    return S_OK;
}

HRESULT WINAPI AimpSubsonicPlugin::Finalize() {
    if (!core_.get()) {
        return S_OK;
    }
    *alive_ = false;
    if (client_) {
        client_->Abort(); // unblocks the worker if it is waiting for the server
    }
    worker_.Stop();
    StopConnectionTest();
    if (dispatcher_) {
        dispatcher_->Unhook(static_cast<IAIMPMessageHook*>(this));
    }
    SafeRelease(dispatcher_);
    for (IUnknown* extension : extensions_) {
        core_.get()->UnregisterExtension(extension);
        extension->Release();
    }
    extensions_.clear();
    SafeRelease(optionsFrame_);
    SafeRelease(fileInfo_);
    SafeRelease(albumArt_);
    SafeRelease(musicLibrary_);
    SafeRelease(threads_);
    tracker_.reset();
    client_.reset();
    core_.reset(nullptr);
    return S_OK;
}

void WINAPI AimpSubsonicPlugin::SystemNotification(int, IUnknown*) {
}

void WINAPI AimpSubsonicPlugin::CoreMessage(DWORD AMessage, int, void*, HRESULT*) {
    switch (AMessage) {
    case AIMP_MSG_EVENT_LOADED:
        loaded_ = true;
        musicLibrary_->SelectBuiltInTree();
        if (config_.autoRefresh || store_.Get()->tracks.empty()) {
            RefreshLibrary(RefreshReason::Automatic);
        }
        break;
    case AIMP_MSG_EVENT_STREAM_START:
    case AIMP_MSG_EVENT_STREAM_START_SUBTRACK:
    case AIMP_MSG_EVENT_PLAYING_FILE_INFO:
        OnPlaybackEvent(true);
        break;
    case AIMP_MSG_EVENT_STREAM_END:
        if (tracker_) {
            tracker_->OnTrackEnded();
        }
        break;
    case AIMP_MSG_EVENT_PLAYER_UPDATE_POSITION:
        if (tracker_ && tracker_->IsTracking()) {
            OnPlaybackEvent(false);
        }
        break;
    default:
        break;
    }
}

void AimpSubsonicPlugin::OnPlaybackEvent(bool started) {
    IAIMPServicePlayer* player = nullptr;
    if (!tracker_ || FAILED(core_.get()->QueryInterface(IID_IAIMPServicePlayer, reinterpret_cast<void**>(&player))) || !player) {
        return;
    }
    double duration = 0.0;
    double position = 0.0;
    player->GetDuration(&duration);
    player->GetPosition(&position);
    if (started) {
        IAIMPFileInfo* info = nullptr;
        std::wstring songId;
        if (SUCCEEDED(player->GetInfo(&info)) && info) {
            songId = PlaylistBridge::ExtractSubsonicSongId(info);
            info->Release();
        }
        tracker_->OnTrackStarted(songId, duration, position);
    } else {
        tracker_->OnPosition(position, duration);
    }
    player->Release();
}

void AimpSubsonicPlugin::ApplyConfig(const SubsonicConfig& config) {
    config_ = config;
    SetDebugLoggingEnabled(config.debugLogging);
    if (client_) {
        client_->Abort();
    }
    const bool configured = !config.serverUrl.empty() && !config.username.empty() && !config.password.empty();
    client_ = configured ? std::make_shared<SubsonicClient>(config) : nullptr;
    store_.Load(client_ ? client_->MetadataCacheKey() : std::wstring());
    LogInfo(L"AIMP Subsonic " AIMP_SUBSONIC_VERSION L". Server=" + config.serverUrl +
        L", StreamFormat=" + config.streamFormat + L", Data=" + DataDirectory().wstring());

    musicLibrary_->SetClient(client_);
    albumArt_->SetClient(client_);
    if (loaded_) {
        // Settings were changed while AIMP is running.
        musicLibrary_->NotifyChanged();
        RefreshLibrary(RefreshReason::Automatic);
    }
}

void AimpSubsonicPlugin::TestConnection(const SubsonicConfig& config, std::function<void(bool ok, std::wstring error)> done) {
    StopConnectionTest();
    testClient_ = std::make_shared<SubsonicClient>(config);
    testThread_ = std::thread([this, client = testClient_, done = std::move(done)] {
        std::wstring error;
        const bool ok = client->Ping(&error);
        RunOnMainThread([done, ok, error] { done(ok, error); });
    });
}

void AimpSubsonicPlugin::StopConnectionTest() {
    if (testThread_.joinable()) {
        testClient_->Abort(); // returns the pending request at once
        testThread_.join();
    }
}

void AimpSubsonicPlugin::RefreshLibrary(RefreshReason reason) {
    const bool interactive = reason != RefreshReason::Automatic;
    if (!client_) {
        if (interactive) {
            ShowPluginMessage(Tr(L"Set up the server first: Options \x2192 Plugins \x2192 Subsonic.",
                L"Сначала укажите сервер: Настройки \x2192 Плагины \x2192 Subsonic.",
                L"请先配置服务器：选项 \x2192 插件 \x2192 Subsonic。"));
        }
        return;
    }
    if (refreshRunning_) {
        if (interactive) {
            ShowPluginMessage(Tr(L"The library is being refreshed already.", L"Медиатека уже обновляется.", L"音乐库正在刷新中。"));
        } else {
            refreshAgain_ = true;
        }
        return;
    }
    refreshRunning_ = true;
    musicLibrary_->SetRefreshing(true);
    worker_.Post([this, reason, client = client_, previous = store_.Get()] {
        std::wstring error;
        auto index = FetchLibraryIndex(*client, previous.get(), reason == RefreshReason::Manual, &error);
        const bool ok = index != nullptr;
        const bool changed = ok && store_.Publish(std::move(index), client->MetadataCacheKey());
        RunOnMainThread([this, reason, ok, changed, error] { OnRefreshFinished(reason, ok, changed, error); });
    });
}

void AimpSubsonicPlugin::OnRefreshFinished(RefreshReason reason, bool ok, bool changed, const std::wstring& error) {
    refreshRunning_ = false;
    musicLibrary_->SetRefreshing(false);
    const LibraryIndexPtr index = store_.Get();
    if (changed || index->tracks.empty()) {
        musicLibrary_->NotifyChanged();
    }

    int created = 0;
    int updated = 0;
    if (ok && (changed || reason == RefreshReason::ImportPlaylists)) {
        SyncPlaylists(reason == RefreshReason::ImportPlaylists, &created, &updated);
    }

    if (reason != RefreshReason::Automatic) {
        std::wstring message;
        if (!ok) {
            message = std::wstring(Tr(L"Could not refresh the library from the server.",
                L"Не удалось обновить медиатеку с сервера.", L"无法从服务器刷新音乐库。")) + L"\r\n" + error;
        } else if (reason == RefreshReason::ImportPlaylists) {
            message = std::wstring(Tr(L"Server playlists imported. Created: ", L"Плейлисты сервера импортированы. Создано: ", L"已导入服务器播放列表。新建：")) +
                std::to_wstring(created) + Tr(L", updated: ", L", обновлено: ", L"，更新：") + std::to_wstring(updated) + L".";
        } else {
            message = std::wstring(Tr(L"Library refreshed.", L"Медиатека обновлена.", L"音乐库已刷新。")) + L"\r\n" +
                Tr(L"Tracks: ", L"Треков: ", L"曲目：") + std::to_wstring(index->tracks.size()) +
                Tr(L", albums: ", L", альбомов: ", L"，专辑：") + std::to_wstring(index->albums.size()) +
                Tr(L", artists: ", L", исполнителей: ", L"，艺术家：") + std::to_wstring(index->artists.size()) +
                Tr(L", playlists: ", L", плейлистов: ", L"，播放列表：") + std::to_wstring(index->playlists.size()) + L".";
        }
        ShowPluginMessage(message);
    }

    if (refreshAgain_) {
        refreshAgain_ = false;
        RefreshLibrary(RefreshReason::Automatic);
    }
}

// Brings AIMP playlists created by "Import server playlists" in line with the server.
// A playlist is rewritten only when its tracks really differ, so playback and the
// user's position in an unchanged playlist are left alone.
void AimpSubsonicPlugin::SyncPlaylists(bool createMissing, int* created, int* updated) {
    IAIMPServicePlaylistManager* manager = nullptr;
    if (!client_ || FAILED(core_.get()->QueryInterface(IID_IAIMPServicePlaylistManager, reinterpret_cast<void**>(&manager))) || !manager) {
        return;
    }
    const auto linksPath = PlaylistLinksPath(*client_);
    auto links = LoadPlaylistLinks(linksPath);
    const auto savedLinks = links;
    const LibraryIndexPtr index = store_.Get();

    for (const auto& serverPlaylist : index->playlists) {
        if (!createMissing && links.find(serverPlaylist.id) == links.end()) {
            continue;
        }
        IAIMPPlaylist* playlist = nullptr;
        const auto link = links.find(serverPlaylist.id);
        if (link != links.end()) {
            if (IAIMPString* id = MakeAimpString(core_.get(), link->second)) {
                manager->GetLoadedPlaylistByID(id, &playlist);
                id->Release();
            }
        }
        bool isNew = false;
        if (!playlist && createMissing) {
            if (IAIMPString* name = MakeAimpString(core_.get(), serverPlaylist.name.empty() ? serverPlaylist.id : serverPlaylist.name)) {
                if (SUCCEEDED(manager->GetLoadedPlaylistByName(name, &playlist)) && playlist && HasForeignItems(playlist)) {
                    playlist->Release();
                    playlist = nullptr;
                }
                if (!playlist) {
                    isNew = SUCCEEDED(manager->CreatePlaylist(name, FALSE, &playlist)) && playlist;
                    if (isNew) {
                        // AIMP groups by folder by default, which puts every stream under "Radio".
                        IAIMPPropertyList* props = nullptr;
                        if (SUCCEEDED(playlist->QueryInterface(IID_IAIMPPropertyList, reinterpret_cast<void**>(&props))) && props) {
                            props->SetValueAsInt32(AIMP_PLAYLIST_PROPID_GROUPPING_OVERRIDEN, 1);
                            SetPropertyString(core_.get(), props, AIMP_PLAYLIST_PROPID_GROUPPING_TEMPLATE, L"%Album");
                            props->Release();
                        }
                    }
                }
                name->Release();
            }
        }
        if (!playlist) {
            continue; // the user closed it: do not bring it back uninvited
        }
        if (!isNew && HasForeignItems(playlist)) {
            playlist->Release(); // the user added other files to a linked playlist: leave it alone
            continue;
        }

        // Only the songs the index knows can be written, so only those are compared.
        std::vector<std::wstring> songIds;
        for (const auto& songId : serverPlaylist.songIds) {
            if (index->FindTrack(songId)) {
                songIds.push_back(songId);
            }
        }
        if (isNew || PlaylistSongIds(playlist) != songIds) {
            IAIMPObjectList* list = nullptr;
            if (SUCCEEDED(core_.get()->CreateObject(IID_IAIMPObjectList, reinterpret_cast<void**>(&list))) && list) {
                for (const auto& songId : songIds) {
                    const TrackInfo* track = index->FindTrack(songId);
                    IAIMPFileInfo* info = nullptr;
                    if (SUCCEEDED(core_.get()->CreateObject(IID_IAIMPFileInfo, reinterpret_cast<void**>(&info))) && info) {
                        PlaylistBridge::SetFileInfo(core_.get(), info, client_->BuildStreamUrl(songId), *track);
                        list->Add(info);
                        info->Release();
                    }
                }
                playlist->BeginUpdate();
                playlist->DeleteAll();
                if (list->GetCount() > 0) {
                    playlist->AddList(list, AIMP_PLAYLIST_ADD_FLAGS_NOCHECKFORMAT | AIMP_PLAYLIST_ADD_FLAGS_FILEINFO, -1);
                }
                playlist->EndUpdate();
                list->Release();
                ++*(isNew ? created : updated);
            }
        }
        const std::wstring aimpId = GetPropertyString(playlist, AIMP_PLAYLIST_PROPID_ID);
        if (!aimpId.empty()) {
            links[serverPlaylist.id] = aimpId;
        }
        playlist->Release();
    }
    manager->Release();
    if (links != savedLinks) {
        SavePlaylistLinks(linksPath, links);
    }
}

void AimpSubsonicPlugin::OpenSettings() {
    IAIMPServiceOptionsDialog* options = nullptr;
    if (optionsFrame_ && SUCCEEDED(core_.get()->QueryInterface(IID_IAIMPServiceOptionsDialog, reinterpret_cast<void**>(&options))) && options) {
        options->FrameShow(static_cast<IAIMPOptionsDialogFrame*>(optionsFrame_), TRUE);
        options->Release();
    }
}

void AimpSubsonicPlugin::RegisterExtension(REFIID serviceId, IUnknown* extension) {
    const HRESULT hr = extension ? core_.get()->RegisterExtension(serviceId, extension) : E_POINTER;
    if (SUCCEEDED(hr)) {
        extension->AddRef();
        extensions_.push_back(extension);
    } else {
        LogInfo(L"RegisterExtension failed. Service data1=" + std::to_wstring(serviceId.Data1) + L"/" +
            std::to_wstring(serviceId.Data2) + L"/" + std::to_wstring(serviceId.Data3) + L", hr=" + std::to_wstring(hr));
    }
}

void AimpSubsonicPlugin::RegisterMenu() {
    IAIMPServiceMenuManager* menus = nullptr;
    if (FAILED(core_.get()->QueryInterface(IID_IAIMPServiceMenuManager, reinterpret_cast<void**>(&menus))) || !menus) {
        return;
    }
    auto addItem = [&](IAIMPMenuItem* parent, const std::wstring& id, const std::wstring& caption,
        std::function<void()> action) -> IAIMPMenuItem* {
        IAIMPMenuItem* item = nullptr;
        if (FAILED(core_.get()->CreateObject(IID_IAIMPMenuItem, reinterpret_cast<void**>(&item))) || !item) {
            return nullptr;
        }
        SetPropertyString(core_.get(), item, AIMP_MENUITEM_PROPID_ID, id);
        SetPropertyString(core_.get(), item, AIMP_MENUITEM_PROPID_NAME, caption);
        item->SetValueAsObject(AIMP_MENUITEM_PROPID_PARENT, parent);
        if (action) {
            auto* event = new MenuAction(std::move(action));
            item->SetValueAsObject(AIMP_MENUITEM_PROPID_EVENT, static_cast<IAIMPActionEvent*>(event));
            event->Release();
        }
        core_.get()->RegisterExtension(IID_IAIMPServiceMenuManager, item);
        return item;
    };

    auto addLeaf = [&](IAIMPMenuItem* parent, const std::wstring& id, const std::wstring& caption, std::function<void()> action) {
        if (IAIMPMenuItem* item = addItem(parent, id, caption, std::move(action))) {
            item->Release();
        }
    };

    // One "Subsonic" submenu in the main menu's Utilities and one in the Music Library menu.
    const std::pair<int, const wchar_t*> places[] = {
        { AIMP_MENUID_COMMON_UTILITIES, L"aimp_subsonic.utilities" },
        { AIMP_MENUID_ML_MAIN_FUNCTIONS, L"aimp_subsonic.ml_main" },
    };
    for (const auto& [menuId, prefix] : places) {
        IAIMPMenuItem* parent = nullptr;
        if (FAILED(menus->GetBuiltIn(menuId, &parent)) || !parent) {
            continue;
        }
        const std::wstring id = prefix;
        if (IAIMPMenuItem* submenu = addItem(parent, id + L".root", L"Subsonic", nullptr)) {
            addLeaf(submenu, id + L".refresh",
                Tr(L"Refresh library", L"Обновить медиатеку", L"刷新音乐库"),
                [this] { RefreshLibrary(RefreshReason::Manual); });
            addLeaf(submenu, id + L".import_playlists",
                Tr(L"Import server playlists", L"Импортировать плейлисты сервера", L"导入服务器播放列表"),
                [this] { RefreshLibrary(RefreshReason::ImportPlaylists); });
            addLeaf(submenu, id + L".settings",
                Tr(L"Settings", L"Настройки", L"设置"), [this] { OpenSettings(); });
            submenu->Release();
        }
        parent->Release();
    }
    menus->Release();
}

void AimpSubsonicPlugin::RunOnMainThread(std::function<void()> action) {
    if (!threads_) {
        return;
    }
    auto* task = new LambdaTask([alive = alive_, action = std::move(action)] {
        if (*alive) {
            action();
        }
    });
    threads_->ExecuteInMainThread(task, 0);
    task->Release();
}
