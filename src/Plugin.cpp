#include "Plugin.h"

#include <algorithm>
#include <fstream>
#include <map>

#include <windows.h>
#include <shellapi.h>

#include "apiMUI.h"
#include "apiOptions.h"
#include "apiPlayer.h"

#include "Common.h"
#include "Library.h"
#include "Options.h"
#include "Version.h"

using L10n::Tr;

namespace {

constexpr std::chrono::minutes kAutoRefreshInterval{10};
constexpr int kMinAimpVersionId = 5400; // XYYZ, i.e. 5.40.0

class LambdaTask final : public ComObject<IAIMPTask> {
public:
    explicit LambdaTask(std::function<void()> action) : ComObject(IID_IAIMPTask), action_(std::move(action)) {}

    void WINAPI Execute(IAIMPTaskOwner*) override try {
        action_();
    } catch (...) {
        LogCurrentException("main-thread task");
    }

private:
    std::function<void()> action_;
};

class MenuAction final : public ComObject<IAIMPActionEvent> {
public:
    explicit MenuAction(std::function<void()> action) : ComObject(IID_IAIMPActionEvent), action_(std::move(action)) {}

    void WINAPI OnExecute(IUnknown*) override try {
        action_();
    } catch (...) {
        LogCurrentException("menu command");
    }

private:
    std::function<void()> action_;
};

// Server playlist id -> AIMP playlist id, for playlists created by "Import server playlists".
// Same file and format as 1.0.0.
std::filesystem::path PlaylistLinksPath(const SubsonicClient& client) {
    return DataDirectory() / L"cache" / L"metadata" / (client.MetadataCacheKey() + L".playlists.json");
}

std::map<std::wstring, std::wstring> LoadPlaylistLinks(const std::filesystem::path& path) {
    std::map<std::wstring, std::wstring> links;
    const std::string text = ReadFile(path);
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

std::vector<std::wstring> PlaylistSongIds(IAIMPPlaylist* playlist) {
    std::vector<std::wstring> ids;
    const int count = playlist->GetItemCount();
    ids.reserve(count);
    for (int i = 0; i < count; ++i) {
        ComPtr<IAIMPPlaylistItem> item;
        if (SUCCEEDED(playlist->GetItem(i, IID_IAIMPPlaylistItem, &item)) && item) {
            ids.push_back(PlaylistBridge::ExtractSubsonicSongId(PropertyString(item.Get(), AIMP_PLAYLISTITEM_PROPID_FILENAME)));
        }
    }
    return ids;
}

// Lets go of each pointer, left to right.
template <typename... Pointers>
void ReleaseAll(Pointers&... pointers) {
    ((pointers = nullptr), ...);
}

// A playlist that holds anything but Subsonic tracks is the user's own: never rewrite it.
bool HasForeignItems(IAIMPPlaylist* playlist) {
    const auto ids = PlaylistSongIds(playlist);
    return std::find(ids.begin(), ids.end(), std::wstring()) != ids.end();
}

} // namespace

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

HRESULT WINAPI AimpSubsonicPlugin::Initialize(IAIMPCore* Core) try {
    if (!Core) {
        return E_POINTER;
    }
    // The 6.00 SDK is binary-compatible with AIMP 5.40 for everything used here; older players get a clean refusal.
    const auto version = As<IAIMPServiceVersionInfo>(Core, IID_IAIMPServiceVersionInfo);
    if (!version || version->GetVersionID() < kMinAimpVersionId) {
        return E_FAIL;
    }
    core_ = Core;
    InitDataDirectory(Core);

    if (const auto mui = As<IAIMPServiceMUI>(Core, IID_IAIMPServiceMUI)) {
        ComPtr<IAIMPString> name;
        if (SUCCEEDED(mui->GetName(&name)) && name) {
            L10n::SetLanguage(L10n::Detect(FromAimpString(name.Get())));
        }
    }

    threads_ = As<IAIMPServiceThreads>(Core, IID_IAIMPServiceThreads);
    dispatcher_ = As<IAIMPServiceMessageDispatcher>(Core, IID_IAIMPServiceMessageDispatcher);
    if (dispatcher_) {
        dispatcher_->Hook(static_cast<IAIMPMessageHook*>(this));
    }

    tracker_ = std::make_unique<PlaybackTracker>([this](const std::wstring& songId, bool submission) {
        if (config_.scrobble && client_) {
            worker_.Post([client = client_, songId, submission] { client->Scrobble(songId, submission); });
        }
    });

    albumArt_.Attach(new SubsonicAlbumArtProvider(Core, &store_));
    musicLibrary_.Attach(new SubsonicMusicLibraryStorage(Core, &store_, albumArt_.Get()));
    fileInfo_.Attach(new SubsonicFileInfoProvider(Core, &store_));
    optionsFrame_.Attach(new SubsonicOptionsFrame(Core,
        [this](const SubsonicConfig& config) { ApplyConfig(config); },
        [this](const SubsonicConfig& config, SubsonicOptionsFrame::TestDone done) { TestConnection(config, std::move(done)); },
        [this] { CheckForUpdates(true); }, [this] { InstallUpdate(); }));

    // The cached index is loaded before AIMP first asks for data, so the library is there at once.
    if (const auto config = LoadPluginConfig(Core)) {
        ApplyConfig(*config);
    }

    RegisterExtension(IID_IAIMPServiceMusicLibrary, static_cast<IAIMPMLExtensionDataStorage*>(musicLibrary_.Get()));
    RegisterExtension(IID_IAIMPServiceAlbumArt, albumArt_.Get());
    RegisterExtension(IID_IAIMPServiceFileInfo, fileInfo_.Get());
    RegisterExtension(IID_IAIMPServiceOptionsDialog, optionsFrame_.Get());
    RegisterMenu();

    worker_.Start([this] {
        RunOnMainThread([this] {
            if (config_.autoRefresh) {
                RefreshLibrary(RefreshReason::Automatic);
            }
            CheckForUpdates(false);
        });
    }, kAutoRefreshInterval);
    return S_OK;
} catch (...) {
    LogCurrentException("AimpSubsonicPlugin::Initialize");
    Finalize(); // whatever was set up is taken down again
    return E_FAIL;
}

HRESULT WINAPI AimpSubsonicPlugin::Finalize() try {
    if (!core_) {
        return S_OK;
    }
    *alive_ = false;
    if (client_) {
        client_->Abort(); // unblocks the worker if it is waiting for the server
    }
    updater_.Abort();
    worker_.Stop();
    StopConnectionTest();
    if (dispatcher_) {
        dispatcher_->Unhook(static_cast<IAIMPMessageHook*>(this));
    }
    dispatcher_.Reset();
    for (const auto& extension : extensions_) {
        core_->UnregisterExtension(extension.Get());
    }
    extensions_.clear();
    updateMenuItems_.clear();
    ReleaseAll(optionsFrame_, fileInfo_, albumArt_, musicLibrary_, threads_, tracker_, client_, core_);
    return S_OK;
} catch (...) {
    LogCurrentException("AimpSubsonicPlugin::Finalize");
    return E_FAIL;
}

void WINAPI AimpSubsonicPlugin::SystemNotification(int, IUnknown*) {
}

void WINAPI AimpSubsonicPlugin::CoreMessage(DWORD AMessage, int, void*, HRESULT*) try {
    switch (AMessage) {
    case AIMP_MSG_EVENT_LOADED:
        loaded_ = true;
        musicLibrary_->SelectBuiltInTree();
        if (config_.autoRefresh || store_.Get()->tracks.empty()) {
            RefreshLibrary(RefreshReason::Automatic);
        }
        CheckForUpdates(false);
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
} catch (...) {
    LogCurrentException("AimpSubsonicPlugin::CoreMessage");
}

void AimpSubsonicPlugin::OnPlaybackEvent(bool started) {
    const auto player = As<IAIMPServicePlayer>(core_.Get(), IID_IAIMPServicePlayer);
    if (!tracker_ || !player) {
        return;
    }
    double duration = 0.0;
    double position = 0.0;
    player->GetDuration(&duration);
    player->GetPosition(&position);
    if (started) {
        ComPtr<IAIMPFileInfo> info;
        std::wstring songId;
        if (SUCCEEDED(player->GetInfo(&info)) && info) {
            songId = PlaylistBridge::ExtractSubsonicSongId(info.Get());
        }
        tracker_->OnTrackStarted(songId, duration, position);
    } else {
        tracker_->OnPosition(position, duration);
    }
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
        try {
            const auto result = client->Ping();
            RunOnMainThread([done, result] { done(result.has_value(), result.error_or({})); });
        } catch (...) {
            LogCurrentException("connection test");
        }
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
        bool ok = false;
        bool changed = false;
        try {
            auto index = FetchLibraryIndex(*client, previous.get(), reason == RefreshReason::Manual, &error);
            ok = index != nullptr;
            changed = ok && store_.Publish(std::move(index), client->MetadataCacheKey());
        } catch (...) {
            LogCurrentException("library refresh");
            ok = changed = false;
            error = Tr(L"Internal error; details are in aimp_subsonic.log.",
                L"Внутренняя ошибка; подробности в aimp_subsonic.log.", L"内部错误；详情见 aimp_subsonic.log。");
        }
        // Always reported, so the "refreshing" state ends even after a failure.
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
    const auto manager = As<IAIMPServicePlaylistManager>(core_.Get(), IID_IAIMPServicePlaylistManager);
    if (!client_ || !manager) {
        return;
    }
    const auto linksPath = PlaylistLinksPath(*client_);
    auto links = LoadPlaylistLinks(linksPath);
    const auto savedLinks = links;
    const LibraryIndexPtr index = store_.Get();

    for (const auto& serverPlaylist : index->playlists) {
        const auto link = links.find(serverPlaylist.id);
        if (!createMissing && link == links.end()) {
            continue;
        }
        ComPtr<IAIMPPlaylist> playlist;
        if (link != links.end()) {
            if (const auto id = MakeAimpString(core_.Get(), link->second)) {
                manager->GetLoadedPlaylistByID(id.Get(), &playlist);
            }
        }
        bool isNew = false;
        if (!playlist && createMissing) {
            if (const auto name = MakeAimpString(core_.Get(), serverPlaylist.name.empty() ? serverPlaylist.id : serverPlaylist.name)) {
                if (SUCCEEDED(manager->GetLoadedPlaylistByName(name.Get(), &playlist)) && playlist && HasForeignItems(playlist.Get())) {
                    playlist.Reset();
                }
                if (!playlist) {
                    isNew = SUCCEEDED(manager->CreatePlaylist(name.Get(), FALSE, &playlist)) && playlist;
                    const auto props = As<IAIMPPropertyList>(playlist.Get(), IID_IAIMPPropertyList);
                    if (isNew && props) {
                        // AIMP groups by folder by default, which puts every stream under "Radio".
                        props->SetValueAsInt32(AIMP_PLAYLIST_PROPID_GROUPPING_OVERRIDEN, 1);
                        SetPropertyString(core_.Get(), props.Get(), AIMP_PLAYLIST_PROPID_GROUPPING_TEMPLATE, L"%Album");
                    }
                }
            }
        }
        if (!playlist) {
            continue; // the user closed it: do not bring it back uninvited
        }
        if (!isNew && HasForeignItems(playlist.Get())) {
            continue; // the user added other files to a linked playlist: leave it alone
        }

        // Only the songs the index knows can be written, so only those are compared.
        std::vector<std::wstring> songIds;
        for (const auto& songId : serverPlaylist.songIds) {
            if (index->FindTrack(songId)) {
                songIds.push_back(songId);
            }
        }
        if (isNew || PlaylistSongIds(playlist.Get()) != songIds) {
            if (const auto list = Create<IAIMPObjectList>(core_.Get(), IID_IAIMPObjectList)) {
                for (const auto& songId : songIds) {
                    if (const auto info = Create<IAIMPFileInfo>(core_.Get(), IID_IAIMPFileInfo)) {
                        PlaylistBridge::SetFileInfo(core_.Get(), info.Get(), client_->BuildStreamUrl(songId), *index->FindTrack(songId));
                        list->Add(info.Get());
                    }
                }
                playlist->BeginUpdate();
                playlist->DeleteAll();
                if (list->GetCount() > 0) {
                    playlist->AddList(list.Get(), AIMP_PLAYLIST_ADD_FLAGS_NOCHECKFORMAT | AIMP_PLAYLIST_ADD_FLAGS_FILEINFO, -1);
                }
                playlist->EndUpdate();
                ++*(isNew ? created : updated);
            }
        }
        const std::wstring aimpId = PropertyString(
            As<IAIMPPropertyList>(playlist.Get(), IID_IAIMPPropertyList).Get(), AIMP_PLAYLIST_PROPID_ID);
        if (!aimpId.empty()) {
            links[serverPlaylist.id] = aimpId;
        }
    }
    if (links != savedLinks) {
        SavePlaylistLinks(linksPath, links);
    }
}

void AimpSubsonicPlugin::OpenSettings() {
    const auto options = As<IAIMPServiceOptionsDialog>(core_.Get(), IID_IAIMPServiceOptionsDialog);
    if (optionsFrame_ && options) {
        options->FrameShow(optionsFrame_.Get(), TRUE);
    }
}

void AimpSubsonicPlugin::RegisterExtension(REFIID serviceId, IUnknown* extension) {
    const HRESULT hr = core_->RegisterExtension(serviceId, extension);
    if (SUCCEEDED(hr)) {
        extensions_.emplace_back(extension);
    } else {
        LogInfo(L"RegisterExtension failed. Service data1=" + std::to_wstring(serviceId.Data1) + L"/" +
            std::to_wstring(serviceId.Data2) + L"/" + std::to_wstring(serviceId.Data3) + L", hr=" + std::to_wstring(hr));
    }
}

void AimpSubsonicPlugin::RegisterMenu() {
    const auto menus = As<IAIMPServiceMenuManager>(core_.Get(), IID_IAIMPServiceMenuManager);
    if (!menus) {
        return;
    }
    auto addItem = [&](IAIMPMenuItem* parent, const std::wstring& id, const std::wstring& caption, std::function<void()> action,
        bool visible = true) {
        auto item = Create<IAIMPMenuItem>(core_.Get(), IID_IAIMPMenuItem);
        if (item) {
            item->SetValueAsInt32(AIMP_MENUITEM_PROPID_VISIBLE, visible);
            SetPropertyString(core_.Get(), item.Get(), AIMP_MENUITEM_PROPID_ID, id);
            SetPropertyString(core_.Get(), item.Get(), AIMP_MENUITEM_PROPID_NAME, caption);
            item->SetValueAsObject(AIMP_MENUITEM_PROPID_PARENT, parent);
            if (action) {
                ComPtr<IAIMPActionEvent> event;
                event.Attach(new MenuAction(std::move(action)));
                item->SetValueAsObject(AIMP_MENUITEM_PROPID_EVENT, event.Get());
            }
            core_->RegisterExtension(IID_IAIMPServiceMenuManager, item.Get());
        }
        return item;
    };

    // One "Subsonic" submenu in the main menu's Utilities and one in the Music Library menu.
    const std::pair<int, const wchar_t*> places[] = {
        { AIMP_MENUID_COMMON_UTILITIES, L"aimp_subsonic.utilities" },
        { AIMP_MENUID_ML_MAIN_FUNCTIONS, L"aimp_subsonic.ml_main" },
    };
    for (const auto& [menuId, prefix] : places) {
        ComPtr<IAIMPMenuItem> parent;
        if (FAILED(menus->GetBuiltIn(menuId, &parent)) || !parent) {
            continue;
        }
        const std::wstring id = prefix;
        if (const auto submenu = addItem(parent.Get(), id + L".root", L"Subsonic", nullptr)) {
            addItem(submenu.Get(), id + L".refresh",
                Tr(L"Refresh library", L"Обновить медиатеку", L"刷新音乐库"),
                [this] { RefreshLibrary(RefreshReason::Manual); });
            addItem(submenu.Get(), id + L".import_playlists",
                Tr(L"Import server playlists", L"Импортировать плейлисты сервера", L"导入服务器播放列表"),
                [this] { RefreshLibrary(RefreshReason::ImportPlaylists); });
            addItem(submenu.Get(), id + L".settings",
                Tr(L"Settings", L"Настройки", L"设置"), [this] { OpenSettings(); });
            if (auto update = addItem(submenu.Get(), id + L".update", L"", [this] { InstallUpdate(); }, false)) {
                updateMenuItems_.push_back(std::move(update));
            }
        }
    }
}

void AimpSubsonicPlugin::CheckForUpdates(bool manual) {
    const int now = static_cast<int>(std::chrono::duration_cast<std::chrono::hours>(
        std::chrono::system_clock::now().time_since_epoch()).count());
    if (!manual && (LoadIntSetting(core_.Get(), kSettingCheckUpdates, 1) == 0 ||
        std::abs(now - LoadIntSetting(core_.Get(), kSettingLastUpdateCheck, 0)) < 24)) {
        return;
    }
    SaveIntSetting(core_.Get(), kSettingLastUpdateCheck, now);
    manualChecks_ += manual;
    worker_.Post([this, manual] {
        std::expected<std::optional<UpdateInfo>, std::wstring> result = std::unexpected(std::wstring(L"internal error"));
        try {
            result = updater_.Check();
        } catch (...) {
            LogCurrentException("update check");
        }
        RunOnMainThread([this, manual, result] {
            if (result) {
                update_ = *result;
            } else {
                LogInfo(L"Update check failed: " + result.error());
            }
            manualChecks_ -= manual;
            if (!manual && manualChecks_ > 0) {
                return; // the user's own check is still on its way and will say what there is
            }
            // Asked by hand: say what came of it. On its own: only an update is worth a word.
            ShowUpdate(update_ ? L"" : !manual ? L""
                : result ? Tr(L"You have the latest version.", L"Установлена последняя версия.", L"已是最新版本。") : result.error());
        });
    });
}

void AimpSubsonicPlugin::ShowUpdate(const std::wstring& status) {
    const std::wstring version = update_ ? update_->version : std::wstring();
    for (const auto& item : updateMenuItems_) {
        SetPropertyString(core_.Get(), item.Get(), AIMP_MENUITEM_PROPID_NAME,
            Tr(L"Install update ", L"Установить обновление ", L"安装更新 ") + version);
        item->SetValueAsInt32(AIMP_MENUITEM_PROPID_VISIBLE, update_.has_value());
    }
    optionsFrame_->SetUpdateStatus(!status.empty() || !update_ ? status
        : Tr(L"Version ", L"Доступна версия ", L"有新版本 ") + version + Tr(L" is available", L"", L""), update_.has_value());
}

void AimpSubsonicPlugin::InstallUpdate() {
    if (!update_ || installing_) {
        return;
    }
    installing_ = true;
    ShowUpdate(Tr(L"Downloading\x2026", L"Загрузка\x2026", L"正在下载\x2026"));
    worker_.Post([this, update = *update_] {
        std::expected<std::filesystem::path, std::wstring> package = std::unexpected(std::wstring(L"internal error"));
        try {
            package = updater_.Download(update);
        } catch (...) {
            LogCurrentException("update download");
        }
        RunOnMainThread([this, package] {
            installing_ = false;
            std::wstring error = package ? L"" : package.error();
            HWND mainWindow = nullptr;
            if (dispatcher_) {
                dispatcher_->Send(AIMP_MSG_PROPERTY_HWND, AIMP_MPH_MAINFORM, &mainWindow);
            }
            if (package) {
                // Handed to this very AIMP, whatever program .aimppack files are associated with:
                // a second AIMP.exe passes the file to the running one and leaves.
                wchar_t aimp[MAX_PATH]{};
                GetModuleFileNameW(nullptr, aimp, MAX_PATH);
                const std::wstring argument = L"\"" + package->wstring() + L"\"";
                if (reinterpret_cast<INT_PTR>(ShellExecuteW(mainWindow, L"open", aimp, argument.c_str(), nullptr, SW_SHOWNORMAL)) > 32) {
                    ShowUpdate(Tr(L"Installed. Restart AIMP to finish the update.", L"Установлено. Перезапустите AIMP, чтобы завершить обновление.", L"已安装。重启 AIMP 以完成更新。"));
                    return;
                }
                error = Tr(L"AIMP could not be asked to install the package: ", L"Не удалось передать пакет AIMP: ", L"无法让 AIMP 安装该安装包：") + package->wstring();
            }
            LogInfo(L"Update not installed: " + error);
            ShowUpdate(error);
            if (MessageBoxW(mainWindow, (error + L"\r\n\r\n" + Tr(L"Open the release page to install it by hand?",
                    L"Открыть страницу релиза, чтобы установить вручную?", L"是否打开发布页面以手动安装？")).c_str(),
                    L"AIMP Subsonic " AIMP_SUBSONIC_VERSION, MB_YESNO | MB_ICONWARNING) == IDYES) {
                ShellExecuteW(mainWindow, L"open", kReleasePageUrl, nullptr, nullptr, SW_SHOWNORMAL);
            }
        });
    });
}

void AimpSubsonicPlugin::RunOnMainThread(std::function<void()> action) {
    if (!threads_) {
        return;
    }
    ComPtr<IAIMPTask> task;
    task.Attach(new LambdaTask([alive = alive_, action = std::move(action)] {
        if (*alive) {
            action();
        }
    }));
    threads_->ExecuteInMainThread(task.Get(), 0);
}

void SubsonicAlbumArtProvider::SetClient(std::shared_ptr<SubsonicClient> client) {
    std::lock_guard lock(mutex_);
    client_ = std::move(client);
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

HMODULE g_moduleHandle = nullptr;

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_moduleHandle = hModule;
    }
    return TRUE;
}

// AIMP looks up the undecorated name, while MSVC decorates stdcall on x86.
#if defined(_MSC_VER) && defined(_M_IX86)
#pragma comment(linker, "/EXPORT:AIMPPluginGetHeader=_AIMPPluginGetHeader@4")
extern "C"
#else
extern "C" __declspec(dllexport)
#endif
HRESULT WINAPI AIMPPluginGetHeader(IAIMPPlugin** Header) try {
    if (!Header) {
        return E_POINTER;
    }
    *Header = new AimpSubsonicPlugin();
    return *Header ? S_OK : E_OUTOFMEMORY;
} catch (...) {
    LogCurrentException("AIMPPluginGetHeader");
    return E_OUTOFMEMORY;
}
