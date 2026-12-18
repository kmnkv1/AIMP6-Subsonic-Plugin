#include "Options.h"

#include <algorithm>
#include <utility>

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>

#include "Common.h"
#include "Version.h"

using L10n::Tr;

namespace {

const wchar_t* kFrameClassName = L"AIMPSubsonicOptionsFrame";
const wchar_t* kMessageTitle = L"AIMP Subsonic " AIMP_SUBSONIC_VERSION;

enum ControlId {
    kIdEdit = 1001, // every edit box: any change marks the page modified
    kIdCheck,       // every check box that is a setting
    kIdShowPassword,
    kIdStreamFormat,
    kIdTestConnection,
    kIdCheckUpdates,
    kIdInstallUpdate,
};

std::wstring GetText(HWND hwnd) {
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(hwnd)), L'\0');
    if (!text.empty()) {
        text.resize(static_cast<size_t>(GetWindowTextW(hwnd, text.data(), static_cast<int>(text.size()) + 1)));
    }
    return text;
}

std::wstring Trimmed(std::wstring text) {
    const auto isSpace = [](wchar_t ch) { return ch == L' ' || ch == L'\t'; };
    text.erase(text.begin(), std::find_if_not(text.begin(), text.end(), isSpace));
    text.erase(std::find_if_not(text.rbegin(), text.rend(), isSpace).base(), text.end());
    return text;
}

// AIMP's dialog handles Tab before a plain Win32 control sees it and jumps straight to its own
// buttons. This hook on the UI thread moves the focus inside the page first; past the last
// control (or before the first) the key goes to AIMP as usual.
HWND g_tabHost = nullptr;
HHOOK g_tabHook = nullptr;

LRESULT CALLBACK TabHook(int code, WPARAM wParam, LPARAM lParam) try {
    auto* message = reinterpret_cast<MSG*>(lParam);
    if (code == HC_ACTION && wParam == PM_REMOVE && message->message == WM_KEYDOWN && message->wParam == VK_TAB &&
        g_tabHost && IsChild(g_tabHost, message->hwnd) && GetKeyState(VK_CONTROL) >= 0) {
        const bool back = GetKeyState(VK_SHIFT) < 0;
        const HWND first = GetNextDlgTabItem(g_tabHost, nullptr, FALSE);
        const HWND next = GetNextDlgTabItem(g_tabHost, message->hwnd, back);
        if (next && (back ? message->hwnd != first : next != first)) {
            SetFocus(next);
            SendMessageW(next, EM_SETSEL, 0, -1); // like a dialog: the whole field is selected; other controls ignore it
            SendMessageW(g_tabHost, WM_CHANGEUISTATE, MAKEWPARAM(UIS_CLEAR, UISF_HIDEFOCUS), 0);
            message->message = WM_NULL;
        }
    }
    return CallNextHookEx(g_tabHook, code, wParam, lParam);
} catch (...) {
    LogCurrentException("TabHook");
    return CallNextHookEx(g_tabHook, code, wParam, lParam);
}

// DeleteObject ignores a null handle.
template <typename... Handles>
void DeleteObjects(Handles&... handles) {
    (DeleteObject(std::exchange(handles, nullptr)), ...);
}

bool IsChecked(HWND hwnd) {
    return SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

void SetChecked(HWND hwnd, bool checked) {
    SendMessageW(hwnd, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

} // namespace

SubsonicOptionsFrame::SubsonicOptionsFrame(IAIMPCore* core, std::function<void(const SubsonicConfig&)> apply,
    std::function<void(const SubsonicConfig&, TestDone)> test, std::function<void()> checkUpdates, std::function<void()> installUpdate)
    : ComObject(IID_IAIMPOptionsDialogFrame), core_(core), apply_(std::move(apply)), test_(std::move(test)),
      checkUpdates_(std::move(checkUpdates)), installUpdate_(std::move(installUpdate)) {
}

SubsonicOptionsFrame::~SubsonicOptionsFrame() {
    DestroyFrame();
}

HRESULT WINAPI SubsonicOptionsFrame::GetName(IAIMPString** S) try {
    if (!S) {
        return E_POINTER;
    }
    *S = MakeAimpString(core_.Get(), L"Subsonic").Detach();
    return *S ? S_OK : E_FAIL;
} catch (...) {
    LogCurrentException("SubsonicOptionsFrame::GetName");
    return E_FAIL;
}

HWND WINAPI SubsonicOptionsFrame::CreateFrame(HWND ParentWnd) try {
    DestroyFrame();
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SubsonicOptionsFrame::WindowProc;
    wc.hInstance = g_moduleHandle;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kFrameClassName;
    RegisterClassExW(&wc); // fails harmlessly when already registered

    UpdateTheme(GetSysColor(COLOR_WINDOW));
    host_ = CreateWindowExW(WS_EX_CONTROLPARENT, kFrameClassName, L"", WS_CHILD | WS_VISIBLE,
        0, 0, 640, 480, ParentWnd, nullptr, g_moduleHandle, this);
    if (!host_) {
        LogInfo(FormatLastWindowsError(L"Options frame CreateWindowEx failed"));
        return nullptr;
    }
    g_tabHost = host_;
    g_tabHook = SetWindowsHookExW(WH_GETMESSAGE, TabHook, nullptr, GetCurrentThreadId());
    CreateControls();
    LayoutControls();
    SetUpdateStatus(updateText_, canInstall_);
    LoadIntoControls(LoadSavedConfig(core_.Get()));
    return host_;
} catch (...) {
    LogCurrentException("SubsonicOptionsFrame::CreateFrame");
    DestroyFrame();
    return nullptr;
}

void WINAPI SubsonicOptionsFrame::DestroyFrame() try {
    if (host_) {
        UnhookWindowsHookEx(g_tabHook);
        g_tabHook = nullptr;
        g_tabHost = nullptr;
        DestroyWindow(host_); // takes the child controls with it
        host_ = nullptr;
    }
    ++testGeneration_;
    labels_.clear();
    DeleteObjects(font_, boldFont_, backgroundBrush_, editBackgroundBrush_);
    fontHeight_ = 0;
} catch (...) {
    LogCurrentException("SubsonicOptionsFrame::DestroyFrame");
}

void WINAPI SubsonicOptionsFrame::Notification(int ID) try {
    if (!host_) {
        return;
    }
    switch (ID) {
    case AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_LOAD:
        LoadIntoControls(LoadSavedConfig(core_.Get()));
        break;
    case AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_SAVE:
        SaveFromControls();
        break;
    case AIMP_SERVICE_OPTIONSDIALOG_NOTIFICATION_RESET:
        LoadIntoControls(SubsonicConfig{});
        MarkModified();
        break;
    default:
        break;
    }
} catch (...) {
    LogCurrentException("SubsonicOptionsFrame::Notification");
}

LRESULT CALLBACK SubsonicOptionsFrame::WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) try {
    if (message == WM_NCCREATE) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
            reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
    }
    auto* frame = reinterpret_cast<SubsonicOptionsFrame*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (frame && frame->host_ == hwnd) {
        return frame->HandleMessage(message, wParam, lParam);
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
} catch (...) {
    LogCurrentException("SubsonicOptionsFrame::WindowProc");
    return 0;
}

LRESULT SubsonicOptionsFrame::HandleMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    const HDC dc = reinterpret_cast<HDC>(wParam);
    switch (message) {
    case WM_ERASEBKGND: {
        // The page takes its colours from whatever AIMP's options dialog paints behind it,
        // so it matches the dialog in a light and in a dark setup alike.
        RECT rect{};
        GetClientRect(host_, &rect);
        if (SUCCEEDED(DrawThemeParentBackground(host_, dc, nullptr))) {
            const COLORREF parentColor = GetPixel(dc, rect.right / 2, 1);
            if (parentColor != CLR_INVALID && parentColor != backgroundColor_) {
                UpdateTheme(parentColor);
                RedrawWindow(host_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
            }
        }
        FillRect(dc, &rect, backgroundBrush_);
        // Group frames like on AIMP's own pages: one thin grey line, which a Win32 group box cannot do.
        SetDCBrushColor(dc, dark_ ? RGB(110, 110, 110) : RGB(188, 188, 188));
        for (const RECT& frame : groupFrames_) {
            FrameRect(dc, &frame, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        return 1;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor(dc, textColor_);
        SetBkColor(dc, editBackgroundColor_);
        return reinterpret_cast<LRESULT>(editBackgroundBrush_);
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        const HWND control = reinterpret_cast<HWND>(lParam);
        COLORREF color = textColor_;
        if (control == statusLabel_) {
            color = status_ == Status::Ok ? (dark_ ? RGB(120, 220, 150) : RGB(0, 110, 50))
                : status_ == Status::Error ? (dark_ ? RGB(255, 140, 140) : RGB(180, 30, 30))
                : (dark_ ? RGB(170, 170, 170) : RGB(90, 90, 90));
        } else if (!dark_ && std::find(std::begin(groups_), std::end(groups_), control) != std::end(groups_)) {
            color = RGB(128, 67, 0); // the colour of group captions on AIMP's own pages
        }
        SetTextColor(dc, color);
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(backgroundBrush_);
    }
    case WM_SIZE:
        LayoutControls();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wParam)) {
        case kIdTestConnection:
            TestConnection();
            return 0;
        case kIdShowPassword:
            SendMessageW(passwordEdit_, EM_SETPASSWORDCHAR, IsChecked(showPasswordCheck_) ? 0 : L'\x25CF', 0);
            InvalidateRect(passwordEdit_, nullptr, TRUE);
            return 0;
        case kIdCheck:
            MarkModified();
            return 0;
        case kIdCheckUpdates:
            if (checkUpdates_) {
                SetUpdateStatus(Tr(L"Checking\x2026", L"Проверка\x2026", L"正在检查\x2026"), canInstall_);
                checkUpdates_();
            }
            return 0;
        case kIdInstallUpdate:
            if (installUpdate_) {
                installUpdate_();
            }
            return 0;
        case kIdStreamFormat:
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                UpdateBitRateEnabled();
                MarkModified();
            }
            return 0;
        case kIdEdit:
            if (HIWORD(wParam) == EN_CHANGE && !loading_) {
                SetStatus(Status::Neutral, L""); // a test result says nothing about the new values
                MarkModified();
            }
            return 0;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return DefWindowProcW(host_, message, wParam, lParam);
}

HWND SubsonicOptionsFrame::CreateControl(const wchar_t* className, const std::wstring& caption, DWORD style, int id, DWORD exStyle) {
    return CreateWindowExW(exStyle, className, caption.c_str(), WS_CHILD | WS_VISIBLE | style,
        0, 0, 0, 0, host_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_moduleHandle, nullptr);
}

HWND SubsonicOptionsFrame::CreateLabel(const std::wstring& caption) {
    labels_.push_back(CreateControl(L"STATIC", caption, 0));
    return labels_.back();
}

HWND SubsonicOptionsFrame::CreateCheck(int id, const std::wstring& caption) {
    return CreateControl(L"BUTTON", caption, WS_TABSTOP | BS_AUTOCHECKBOX, id);
}

void SubsonicOptionsFrame::CreateControls() {
    const auto edit = [this](DWORD style = 0) {
        return CreateControl(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | style, kIdEdit, WS_EX_CLIENTEDGE);
    };
    const auto group = [this](const wchar_t* caption) { return CreateControl(L"STATIC", caption, SS_CENTER); };

    // Creation order is tab order, and a label right before its field is that field's name for screen readers.
    groups_[0] = group(Tr(L"Connection", L"Подключение", L"连接"));
    CreateLabel(Tr(L"Server address:", L"Адрес сервера:", L"服务器地址："));
    serverUrlEdit_ = edit();
    SendMessageW(serverUrlEdit_, EM_SETCUEBANNER, FALSE, reinterpret_cast<LPARAM>(L"https://music.example.com"));
    CreateLabel(Tr(L"Username:", L"Имя пользователя:", L"用户名："));
    usernameEdit_ = edit();
    CreateLabel(Tr(L"Password:", L"Пароль:", L"密码："));
    passwordEdit_ = edit(ES_PASSWORD);
    showPasswordCheck_ = CreateCheck(kIdShowPassword, Tr(L"Show password", L"Показать пароль", L"显示密码"));
    testButton_ = CreateControl(L"BUTTON", Tr(L"Test connection", L"Проверить подключение", L"测试连接"),
        WS_TABSTOP | BS_PUSHBUTTON, kIdTestConnection);
    statusLabel_ = CreateControl(L"STATIC", L"", SS_NOPREFIX);

    groups_[1] = group(Tr(L"Playback", L"Воспроизведение", L"播放"));
    CreateLabel(Tr(L"Stream format:", L"Формат потока:", L"流格式："));
    streamFormatCombo_ = CreateControl(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, kIdStreamFormat);
    maxBitRateLabel_ = CreateLabel(Tr(L"Max bitrate, kbps:", L"Макс. битрейт, кбит/с:", L"最大比特率 kbps："));
    maxBitRateEdit_ = edit(ES_NUMBER);
    SendMessageW(maxBitRateEdit_, EM_SETLIMITTEXT, 4, 0);
    scrobbleCheck_ = CreateCheck(kIdCheck, Tr(L"Report played tracks to the server (play counts, scrobbling)",
        L"Сообщать серверу о прослушанных треках (счётчик, скробблинг)", L"向服务器报告已播放的曲目（播放次数、Scrobble）"));

    groups_[2] = group(Tr(L"Library", L"Медиатека", L"音乐库"));
    autoRefreshCheck_ = CreateCheck(kIdCheck, Tr(L"Keep the library up to date automatically",
        L"Автоматически обновлять медиатеку", L"自动保持音乐库最新"));

    groups_[3] = group(Tr(L"Advanced", L"Дополнительно", L"高级"));
    ignoreTlsCertificateErrorsCheck_ = CreateCheck(kIdCheck, Tr(L"Allow self-signed HTTPS certificates",
        L"Разрешить самоподписанные сертификаты HTTPS", L"允许自签名 HTTPS 证书"));
    debugLoggingCheck_ = CreateCheck(kIdCheck, Tr(L"Write a debug log", L"Вести отладочный журнал", L"写入调试日志"));
    checkUpdatesCheck_ = CreateCheck(kIdCheck, Tr(L"Check for plugin updates once a day", L"Проверять обновления плагина раз в сутки", L"每天检查一次插件更新"));
    checkNowButton_ = CreateControl(L"BUTTON", Tr(L"Check now", L"Проверить сейчас", L"立即检查"), WS_TABSTOP | BS_PUSHBUTTON, kIdCheckUpdates);
    updateLabel_ = CreateControl(L"STATIC", L"", SS_NOPREFIX | SS_ENDELLIPSIS);
    installButton_ = CreateControl(L"BUTTON", Tr(L"Install", L"Установить", L"安装"), WS_TABSTOP | BS_PUSHBUTTON, kIdInstallUpdate);
}

void SubsonicOptionsFrame::UpdateFonts(int height) {
    if (height == fontHeight_) {
        return;
    }
    fontHeight_ = height;
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    LOGFONTW face = metrics.lfMessageFont; // the system's UI face, which AIMP's dialog uses too
    face.lfHeight = -height;
    const HFONT oldFont = font_;
    const HFONT oldBoldFont = boldFont_;
    font_ = CreateFontIndirectW(&face);
    face.lfWeight = FW_BOLD;
    boldFont_ = CreateFontIndirectW(&face);
    for (HWND child = GetWindow(host_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const bool isGroup = std::find(std::begin(groups_), std::end(groups_), child) != std::end(groups_);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(isGroup ? boldFont_ : font_), TRUE);
    }
    DeleteObject(oldFont);
    DeleteObject(oldBoldFont);
}

void SubsonicOptionsFrame::LayoutControls() {
    if (!host_ || !installButton_) {
        return;
    }
    RECT rect{};
    GetClientRect(host_, &rect);
    // AIMP has its own interface scale setting, so the window's DPI does not say how big the dialog
    // is drawn. The page AIMP gives a plugin is 496 x 467 at 100 %: scale to it, and all of it fits.
    const int scale = std::max<int>(500, std::min<int>(MulDiv(rect.right, 1000, 496), MulDiv(rect.bottom, 1000, 467)));
    const auto px = [scale](int value) { return MulDiv(value, scale, 1000); };
    UpdateFonts(px(12));

    const int pad = px(10);
    const int rowHeight = px(22);
    const int rowGap = px(5);
    const int checkHeight = px(21);
    const int labelWidth = px(170);
    const int groupWidth = rect.right - px(1);
    const int labelX = pad;
    const int editX = labelX + labelWidth;
    const int editWidth = groupWidth - pad * 2 - labelWidth;
    int y = px(1);
    int groupTop = 0;
    size_t label = 0;
    const HDC dc = GetDC(host_);
    const HGDIOBJ previousFont = SelectObject(dc, boldFont_);

    const auto move = [](HWND hwnd, int x, int top, int width, int height) { MoveWindow(hwnd, x, top, width, height, TRUE); };
    const auto begin = [&] { groupTop = y; y += px(22); };
    const auto end = [&](size_t group) {
        const std::wstring caption = GetText(groups_[group]);
        SIZE size{};
        GetTextExtentPoint32W(dc, caption.c_str(), static_cast<int>(caption.size()), &size);
        // The caption sits on the frame's top line and hides the piece under it.
        move(groups_[group], pad - px(3), groupTop, size.cx + px(6), size.cy);
        groupFrames_[group] = {0, groupTop + size.cy / 2, groupWidth, y + px(6)};
        y += px(6) + px(6);
    };
    const auto row = [&](HWND control, int width, int height) {
        move(labels_[label++], labelX, y + px(3), labelWidth - px(6), rowHeight - px(3));
        move(control, editX, y, width, height);
        y += rowHeight + rowGap;
    };
    const auto check = [&](HWND control, int x) {
        move(control, x, y, groupWidth - pad - x, checkHeight);
        y += checkHeight;
    };

    begin();
    row(serverUrlEdit_, editWidth, rowHeight);
    row(usernameEdit_, editWidth, rowHeight);
    row(passwordEdit_, editWidth, rowHeight);
    y -= rowGap - px(1);
    check(showPasswordCheck_, editX);
    y += rowGap;
    move(testButton_, labelX, y, labelWidth - px(8), px(26));
    statusArea_ = {editX, y - px(3), editX + editWidth, y + px(29)}; // two lines for a long reason
    y += px(28);
    end(0);

    begin();
    SendMessageW(streamFormatCombo_, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), rowHeight - px(6));
    row(streamFormatCombo_, editWidth, px(200)); // for a combo box the height is that of the open list
    row(maxBitRateEdit_, px(70), rowHeight);
    y -= rowGap - px(1);
    check(scrobbleCheck_, labelX);
    end(1);

    begin();
    check(autoRefreshCheck_, labelX);
    end(2);

    begin();
    check(ignoreTlsCertificateErrorsCheck_, labelX);
    check(debugLoggingCheck_, labelX);
    check(checkUpdatesCheck_, labelX);
    y += rowGap;
    const int installWidth = px(96);
    move(checkNowButton_, labelX, y, labelWidth - px(8), px(26));
    move(updateLabel_, editX, y + px(5), editWidth - installWidth - px(6), px(17));
    move(installButton_, editX + editWidth - installWidth, y, installWidth, px(26));
    y += px(28);
    end(3);
    SelectObject(dc, previousFont);
    ReleaseDC(host_, dc);
    SetStatus(status_, GetText(statusLabel_));
    InvalidateRect(host_, nullptr, TRUE);
}

void SubsonicOptionsFrame::LoadIntoControls(const SubsonicConfig& config) {
    loading_ = true;
    SetWindowTextW(serverUrlEdit_, config.serverUrl.c_str());
    SetWindowTextW(usernameEdit_, config.username.c_str());
    SetWindowTextW(passwordEdit_, config.password.c_str());
    SetWindowTextW(maxBitRateEdit_, std::to_wstring(config.maxBitRate).c_str());

    streamFormats_ = {L"raw", L"mp3", L"opus"};
    SendMessageW(streamFormatCombo_, CB_RESETCONTENT, 0, 0);
    for (const wchar_t* name : {Tr(L"Original files, no transcoding", L"Исходные файлы, без перекодирования", L"原始文件，不转码"),
             L"MP3", L"Opus"}) {
        SendMessageW(streamFormatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
    }
    auto format = std::find_if(streamFormats_.begin(), streamFormats_.end(),
        [&](const std::wstring& known) { return _wcsicmp(known.c_str(), config.streamFormat.c_str()) == 0; });
    if (format == streamFormats_.end()) {
        // A format someone typed into an earlier version (aac, flac, a custom transcoding): keep it as it is.
        SendMessageW(streamFormatCombo_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(config.streamFormat.c_str()));
        format = streamFormats_.insert(streamFormats_.end(), config.streamFormat);
    }
    SendMessageW(streamFormatCombo_, CB_SETCURSEL, static_cast<WPARAM>(format - streamFormats_.begin()), 0);
    UpdateBitRateEnabled();

    SetChecked(scrobbleCheck_, config.scrobble);
    SetChecked(autoRefreshCheck_, config.autoRefresh);
    SetChecked(ignoreTlsCertificateErrorsCheck_, config.ignoreTlsCertificateErrors);
    SetChecked(debugLoggingCheck_, config.debugLogging);
    SetChecked(checkUpdatesCheck_, config.checkUpdates);
    SetChecked(showPasswordCheck_, false);
    SendMessageW(passwordEdit_, EM_SETPASSWORDCHAR, L'\x25CF', 0);
    SetStatus(Status::Neutral, L"");
    loading_ = false;
}

SubsonicConfig SubsonicOptionsFrame::ReadFromControls() const {
    const SubsonicConfig defaults = SubsonicConfig{};
    // Start from what is saved: settings without a control here (LibraryPageSize) stay as they are.
    SubsonicConfig config = LoadSavedConfig(core_.Get());
    config.serverUrl = Trimmed(GetText(serverUrlEdit_));
    while (!config.serverUrl.empty() && config.serverUrl.back() == L'/') {
        config.serverUrl.pop_back();
    }
    config.username = Trimmed(GetText(usernameEdit_));
    config.password = GetText(passwordEdit_);
    const auto format = static_cast<size_t>(SendMessageW(streamFormatCombo_, CB_GETCURSEL, 0, 0));
    config.streamFormat = format < streamFormats_.size() ? streamFormats_[format] : defaults.streamFormat;
    const int maxBitRate = _wtoi(GetText(maxBitRateEdit_).c_str());
    config.maxBitRate = maxBitRate > 0 ? maxBitRate : defaults.maxBitRate;
    config.scrobble = IsChecked(scrobbleCheck_);
    config.autoRefresh = IsChecked(autoRefreshCheck_);
    config.ignoreTlsCertificateErrors = IsChecked(ignoreTlsCertificateErrorsCheck_);
    config.debugLogging = IsChecked(debugLoggingCheck_);
    config.checkUpdates = IsChecked(checkUpdatesCheck_);
    return config;
}

void SubsonicOptionsFrame::SaveFromControls() {
    const SubsonicConfig config = ReadFromControls();
    const SubsonicConfig previous = LoadSavedConfig(core_.Get());
    if (!previous.ignoreTlsCertificateErrors && config.ignoreTlsCertificateErrors) {
        MessageBoxW(host_, Tr(L"HTTPS certificate checks are now off. Use this only with your own server on a network you trust.",
            L"Проверка сертификатов HTTPS отключена. Используйте это только со своим сервером в доверенной сети.",
            L"已禁用 HTTPS 证书校验。请仅在受信任网络中的自有服务器上使用。"), kMessageTitle, MB_OK | MB_ICONWARNING);
    }
    if (SavePluginConfig(core_.Get(), config)) {
        apply_(config);
    } else {
        SetStatus(Status::Error, Tr(L"Could not save the settings.", L"Не удалось сохранить настройки.", L"保存失败。"));
    }
}

void SubsonicOptionsFrame::TestConnection() {
    const SubsonicConfig config = ReadFromControls();
    if (config.serverUrl.empty() || config.username.empty() || config.password.empty()) {
        SetStatus(Status::Error, Tr(L"Fill in the server address, username and password.",
            L"Укажите адрес сервера, имя пользователя и пароль.", L"请填写服务器地址、用户名和密码。"));
        return;
    }
    SetStatus(Status::Neutral, Tr(L"Connecting\x2026", L"Подключение\x2026", L"正在连接\x2026"));
    EnableWindow(testButton_, FALSE);
    try {
        test_(config, [this, generation = ++testGeneration_](bool ok, std::wstring error) {
            if (!host_ || generation != testGeneration_) {
                return; // the page was closed or reloaded meanwhile
            }
            EnableWindow(testButton_, TRUE);
            SetStatus(ok ? Status::Ok : Status::Error,
                ok ? Tr(L"Connected.", L"Подключение установлено.", L"连接成功。") : error);
        });
    } catch (...) {
        // The test could not even start (no thread, no memory): the button must not stay disabled.
        LogCurrentException("SubsonicOptionsFrame::TestConnection");
        EnableWindow(testButton_, TRUE);
        SetStatus(Status::Error, Tr(L"The test could not be started.", L"Не удалось запустить проверку.", L"无法开始测试。"));
    }
}

void SubsonicOptionsFrame::SetStatus(Status status, const std::wstring& text) {
    status_ = status;
    SetWindowTextW(statusLabel_, text.c_str());
    // One line or two, centred on the button's row.
    RECT need{0, 0, statusArea_.right - statusArea_.left, 0};
    const HDC dc = GetDC(host_);
    const HGDIOBJ previousFont = SelectObject(dc, font_);
    DrawTextW(dc, text.c_str(), -1, &need, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, previousFont);
    ReleaseDC(host_, dc);
    const int height = std::min<int>(need.bottom, statusArea_.bottom - statusArea_.top);
    MoveWindow(statusLabel_, statusArea_.left, (statusArea_.top + statusArea_.bottom - height) / 2,
        statusArea_.right - statusArea_.left, height, TRUE);
    InvalidateRect(host_, &statusArea_, TRUE); // the label is transparent: the page wipes the old text
}

void SubsonicOptionsFrame::SetUpdateStatus(const std::wstring& text, bool canInstall) {
    updateText_ = text;
    canInstall_ = canInstall;
    if (host_) {
        SetWindowTextW(updateLabel_, text.c_str());
        ShowWindow(installButton_, canInstall ? SW_SHOW : SW_HIDE);
        RECT area{};
        GetWindowRect(updateLabel_, &area);
        MapWindowPoints(nullptr, host_, reinterpret_cast<POINT*>(&area), 2);
        InvalidateRect(host_, &area, TRUE); // the label is transparent: the page wipes the old text
    }
}

void SubsonicOptionsFrame::UpdateBitRateEnabled() {
    // Original files are sent as they are; a bitrate limit applies to transcoding only.
    const auto format = static_cast<size_t>(SendMessageW(streamFormatCombo_, CB_GETCURSEL, 0, 0));
    const BOOL transcoding = format >= streamFormats_.size() || _wcsicmp(streamFormats_[format].c_str(), L"raw") != 0;
    EnableWindow(maxBitRateLabel_, transcoding);
    EnableWindow(maxBitRateEdit_, transcoding);
}

void SubsonicOptionsFrame::MarkModified() {
    if (loading_) {
        return;
    }
    if (const auto options = As<IAIMPServiceOptionsDialog>(core_.Get(), IID_IAIMPServiceOptionsDialog)) {
        options->FrameModified(this);
    }
}

void SubsonicOptionsFrame::UpdateTheme(COLORREF background) {
    const int r = GetRValue(background);
    const int g = GetGValue(background);
    const int b = GetBValue(background);
    const bool dark = dark_ = r * 299 + g * 587 + b * 114 < 128 * 1000;
    backgroundColor_ = background;
    textColor_ = dark ? RGB(240, 240, 240) : RGB(0, 0, 0);
    // Themed check boxes look like AIMP's, but draw black text whatever the page says: on a dark page they go plain.
    for (HWND check : {showPasswordCheck_, scrobbleCheck_, autoRefreshCheck_, ignoreTlsCertificateErrorsCheck_, debugLoggingCheck_, checkUpdatesCheck_}) {
        if (check) {
            SetWindowTheme(check, dark ? L"" : nullptr, dark ? L"" : nullptr);
        }
    }
    editBackgroundColor_ = dark ? RGB(std::min(r + 16, 255), std::min(g + 16, 255), std::min(b + 16, 255)) : RGB(255, 255, 255);
    DeleteObjects(backgroundBrush_, editBackgroundBrush_);
    backgroundBrush_ = CreateSolidBrush(backgroundColor_);
    editBackgroundBrush_ = CreateSolidBrush(editBackgroundColor_);
}
