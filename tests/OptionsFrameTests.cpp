// The options page without AIMP: a window of the size AIMP gives a plugin page, a settings
// store in memory, and the same load / save notifications AIMP's dialog sends.
#include <windows.h>

#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <system_error>

#include "apiCore.h"
#include "apiOptions.h"

#include "Common.h"
#include "Options.h"

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

HMODULE g_moduleHandle = GetModuleHandleW(nullptr);

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& what) {
    if (!condition) {
        ++g_failures;
        std::cerr << "FAIL: " << what << '\n';
    }
}

// Only what the plugin calls is real; the rest of IAIMPString is not used by it.
struct FakeString final : IAIMPString {
    std::wstring text;
    ULONG references{1};
    HRESULT WINAPI QueryInterface(REFIID, void** object) override { *object = nullptr; return E_NOINTERFACE; }
    ULONG WINAPI AddRef() override { return ++references; }
    ULONG WINAPI Release() override { const ULONG left = --references; if (!left) delete this; return left; }
    HRESULT WINAPI Get(INT32, TChar*) override { return E_NOTIMPL; }
    PChar WINAPI GetData() override { return text.data(); }
    INT32 WINAPI GetLength() override { return static_cast<INT32>(text.size()); }
    INT32 WINAPI GetHashCode() override { return 0; }
    HRESULT WINAPI Set(INT32, TChar) override { return E_NOTIMPL; }
    HRESULT WINAPI SetData(PChar item, INT32 count) override { text.assign(item, static_cast<size_t>(count)); return S_OK; }
    HRESULT WINAPI Add(IAIMPString*) override { return E_NOTIMPL; }
    HRESULT WINAPI Add2(PChar, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI ChangeCase(INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Clone(IAIMPString**) override { return E_NOTIMPL; }
    HRESULT WINAPI Compare(IAIMPString*, INT32*, BOOL) override { return E_NOTIMPL; }
    HRESULT WINAPI Compare2(PChar, INT32, INT32*, BOOL) override { return E_NOTIMPL; }
    HRESULT WINAPI Delete(INT32, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Find(IAIMPString*, INT32*, INT32, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Find2(TChar*, INT32, INT32*, INT32, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Insert(INT32, IAIMPString*) override { return E_NOTIMPL; }
    HRESULT WINAPI Insert2(INT32, TChar*, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Replace(IAIMPString*, IAIMPString*, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI Replace2(TChar*, INT32, TChar*, INT32, INT32) override { return E_NOTIMPL; }
    HRESULT WINAPI SubString(INT32, INT32, IAIMPString**) override { return E_NOTIMPL; }
};

// AIMP's settings service and core in one object, backed by a map.
struct FakePlayer final : IAIMPCore, IAIMPServiceConfig {
    std::map<std::wstring, std::wstring> values;

    static std::wstring Key(IAIMPString* key) { return static_cast<FakeString*>(key)->text; }
    HRESULT WINAPI QueryInterface(REFIID id, void** object) override {
        *object = id == IID_IAIMPServiceConfig ? static_cast<IAIMPServiceConfig*>(this) : nullptr;
        return *object ? S_OK : E_NOINTERFACE;
    }
    ULONG WINAPI AddRef() override { return 1; }
    ULONG WINAPI Release() override { return 1; }
    HRESULT WINAPI CreateObject(CONSTIID id, void** object) override {
        *object = id == IID_IAIMPString ? new FakeString : nullptr;
        return *object ? S_OK : E_NOTIMPL;
    }
    HRESULT WINAPI GetPath(int, IAIMPString**) override { return E_NOTIMPL; }
    HRESULT WINAPI RegisterExtension(CONSTIID, IUnknown*) override { return E_NOTIMPL; }
    HRESULT WINAPI RegisterService(IUnknown*) override { return E_NOTIMPL; }
    HRESULT WINAPI UnregisterExtension(IUnknown*) override { return E_NOTIMPL; }

    HRESULT WINAPI Delete(IAIMPString* key) override { values.erase(Key(key)); return S_OK; }
    HRESULT WINAPI GetValueAsFloat(IAIMPString*, DOUBLE*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetValueAsInt32(IAIMPString* key, INT32* value) override {
        const auto found = values.find(Key(key));
        if (found == values.end()) return E_FAIL;
        *value = _wtoi(found->second.c_str());
        return S_OK;
    }
    HRESULT WINAPI GetValueAsInt64(IAIMPString*, INT64*) override { return E_NOTIMPL; }
    HRESULT WINAPI GetValueAsStream(IAIMPString*, IAIMPStream**) override { return E_NOTIMPL; }
    HRESULT WINAPI GetValueAsString(IAIMPString* key, IAIMPString** value) override {
        const auto found = values.find(Key(key));
        if (found == values.end()) return E_FAIL;
        auto* text = new FakeString;
        text->text = found->second;
        *value = text;
        return S_OK;
    }
    HRESULT WINAPI SetValueAsFloat(IAIMPString*, const DOUBLE) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsInt32(IAIMPString* key, INT32 value) override { values[Key(key)] = std::to_wstring(value); return S_OK; }
    HRESULT WINAPI SetValueAsInt64(IAIMPString*, const INT64) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsStream(IAIMPString*, IAIMPStream*) override { return E_NOTIMPL; }
    HRESULT WINAPI SetValueAsString(IAIMPString* key, IAIMPString* value) override { values[Key(key)] = Key(value); return S_OK; }
    HRESULT WINAPI FlushCache() override { return S_OK; }
};

HWND Child(HWND page, const wchar_t* className, int index) {
    for (HWND child = GetWindow(page, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        wchar_t name[32]{};
        GetClassNameW(child, name, 32);
        if (_wcsicmp(name, className) == 0 && index-- == 0) {
            return child;
        }
    }
    return nullptr;
}

} // namespace

// Usage: aimp_subsonic_options_tests.exe [percent seconds]
// With arguments the page stays on screen at that scale for a look (and a screenshot).
int wmain(int argc, wchar_t* argv[]) {
    FakePlayer player;
    SavePluginConfig(&player, [] {
        SubsonicConfig config;
        config.serverUrl = L"https://music.example.com";
        config.username = L"listener";
        config.password = L"correct horse";
        config.streamFormat = L"aac"; // typed into an earlier version; not in the list
        config.maxBitRate = 192;
        config.libraryPageSize = 400; // has no control on the page
        return config;
    }());
    Check(player.values[L"AIMPSubsonic\\Password"].empty() && player.values[L"AIMPSubsonic\\PasswordProtected"].size() > 20,
        "the password is stored protected only");
    SaveIntSetting(&player, kSettingLastUpdateCheck, 42);
    Check(LoadIntSetting(&player, kSettingLastUpdateCheck, 0) == 42 && LoadIntSetting(&player, L"AIMPSubsonic\\Absent", 7) == 7 &&
        LoadIntSetting(&player, kSettingCheckUpdates, 0) == 1 && LoadPluginConfig(&player)->checkUpdates,
        "single settings are read and written, and updates are checked unless switched off");
    FakePlayer unconfigured;
    SaveIntSetting(&unconfigured, kSettingCheckUpdates, 0);
    Check(!LoadPluginConfig(&unconfigured) && !LoadSavedConfig(&unconfigured).checkUpdates,
        "a setting saved before a server is set up is still shown as saved");

    int applied = 0;
    bool failing = false; // makes the plugin side throw, as it would without memory or threads
    SubsonicOptionsFrame::TestDone finishTest;
    auto* frame = new SubsonicOptionsFrame(&player,
        [&](const SubsonicConfig&) {
            ++applied;
            if (failing) throw std::runtime_error("made-up failure in apply");
        },
        [&](const SubsonicConfig&, SubsonicOptionsFrame::TestDone done) {
            if (failing) throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
            finishTest = std::move(done);
        });

    const int showPercent = argc > 2 ? _wtoi(argv[1]) : 0;
    HWND parent = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"AIMP Subsonic options test", WS_POPUP | (showPercent ? WS_VISIBLE : 0) /* off screen: PrintWindow still sees it */,
        -4000, 40, 496, 467, nullptr, nullptr, g_moduleHandle, nullptr);
    HWND page = frame->CreateFrame(parent);
    Check(page != nullptr, "the page is created");

    // Everything fits at 100, 125 and 150 %: the page scales itself to the room it gets.
    for (const int percent : {100, 125, 150, showPercent ? showPercent : 100}) {
        SetWindowPos(parent, nullptr, 0, 0, 496 * percent / 100, 467 * percent / 100, SWP_NOMOVE | SWP_NOZORDER);
        MoveWindow(page, 0, 0, 496 * percent / 100, 467 * percent / 100, TRUE);
        RECT room{};
        GetClientRect(page, &room);
        for (HWND child = GetWindow(page, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            RECT rect{};
            GetWindowRect(child, &rect);
            MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&rect), 2);
            Check(rect.left >= 0 && rect.top >= 0 && rect.right <= room.right && rect.bottom <= room.bottom,
                "a control is cut off at " + std::to_string(percent) + " %");
        }
    }

    HWND format = Child(page, L"ComboBox", 0);
    HWND bitRate = Child(page, L"Edit", 3);
    const auto select = [&](int index) {
        SendMessageW(format, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
        SendMessageW(page, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(format), CBN_SELCHANGE), reinterpret_cast<LPARAM>(format));
    };
    Check(SendMessageW(format, CB_GETCOUNT, 0, 0) == 4 && SendMessageW(format, CB_GETCURSEL, 0, 0) == 3,
        "an unusual saved format is offered and selected");
    Check(IsWindowEnabled(bitRate), "a transcoding format has a bitrate limit");

    // Saving an untouched page changes nothing.
    frame->Notification(AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_SAVE);
    Check(applied == 1, "saving tells the plugin");
    Check(player.values[L"AIMPSubsonic\\StreamFormat"] == L"aac", "the unusual format survives a save");
    Check(player.values[L"AIMPSubsonic\\LibraryPageSize"] == L"400", "a setting without a control survives a save");
    Check(player.values[L"AIMPSubsonic\\MaxBitRate"] == L"192", "the bitrate survives a save");
    Check(LoadPluginConfig(&player).value_or(SubsonicConfig{}).password == L"correct horse", "the password survives a save");

    // Change, then cancel: AIMP reloads the page and nothing was written.
    select(0);
    Check(!IsWindowEnabled(bitRate), "original files have no bitrate limit");
    SetWindowTextW(Child(page, L"Edit", 0), L"https://other.example.com/");
    frame->Notification(AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_LOAD);
    Check(SendMessageW(format, CB_GETCURSEL, 0, 0) == 3 && player.values[L"AIMPSubsonic\\ServerUrl"] == L"https://music.example.com",
        "cancel brings the saved values back");

    // Change, then apply.
    select(0);
    SetWindowTextW(Child(page, L"Edit", 0), L"  https://other.example.com/ ");
    frame->Notification(AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_SAVE);
    Check(player.values[L"AIMPSubsonic\\StreamFormat"] == L"raw", "the chosen format is saved");
    Check(player.values[L"AIMPSubsonic\\ServerUrl"] == L"https://other.example.com", "the address is saved trimmed, without the last slash");
    frame->Notification(AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_LOAD);
    Check(SendMessageW(format, CB_GETCOUNT, 0, 0) == 3 && SendMessageW(format, CB_GETCURSEL, 0, 0) == 0,
        "reopening shows the new format");

    // The connection test does not block: the button waits, the result arrives later.
    HWND testButton = Child(page, L"Button", 1);
    SendMessageW(testButton, BM_CLICK, 0, 0);
    Check(finishTest && !IsWindowEnabled(testButton), "a running test disables its button");
    if (finishTest) {
        finishTest(false, L"The server cannot be reached.");
        Check(IsWindowEnabled(testButton), "the button comes back with the result");
    }

    // Exceptions stop at the entry points AIMP and Windows call: no crash, and the page stays usable.
    failing = true;
    const int appliedBefore = applied;
    frame->Notification(AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_SAVE);
    Check(applied == appliedBefore + 1, "a throwing apply was reached and stopped at Notification");
    SendMessageW(testButton, BM_CLICK, 0, 0);
    Check(IsWindowEnabled(testButton), "a test that cannot start leaves its button enabled");
    failing = false;
    SendMessageW(testButton, BM_CLICK, 0, 0);
    Check(!IsWindowEnabled(testButton), "the page still works after the failures");

    if (showPercent) {
        const DWORD until = GetTickCount() + static_cast<DWORD>(_wtoi(argv[2])) * 1000;
        MSG message{};
        while (GetTickCount() < until) {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                DispatchMessageW(&message);
            }
            Sleep(20);
        }
    }

    frame->DestroyFrame();
    if (finishTest) {
        finishTest(true, L""); // a result for a closed page must be ignored, not crash
    }
    frame->Release();
    DestroyWindow(parent);
    std::cout << (g_failures ? "FAILED\n" : "PASS\n");
    return g_failures ? 1 : 0;
}
