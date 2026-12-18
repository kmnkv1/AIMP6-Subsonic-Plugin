#pragma once

#include <functional>
#include <string>
#include <vector>

#include <windows.h>

#include "apiOptions.h"

#include "Aimp.h"
#include "Common.h"

// The "Subsonic" page of AIMP's options dialog, built from plain Win32 controls.
class SubsonicOptionsFrame : public ComObject<IAIMPOptionsDialogFrame> {
public:
    using TestDone = std::function<void(bool ok, std::wstring error)>;
    // apply: the settings were saved. test: check these settings without blocking, then call back on this thread.
    // checkUpdates, installUpdate: the two update buttons; the answer comes through SetUpdateStatus.
    SubsonicOptionsFrame(IAIMPCore* core, std::function<void(const SubsonicConfig&)> apply,
        std::function<void(const SubsonicConfig&, TestDone)> test,
        std::function<void()> checkUpdates = {}, std::function<void()> installUpdate = {});
    ~SubsonicOptionsFrame() override;

    HRESULT WINAPI GetName(IAIMPString** S) override;
    HWND WINAPI CreateFrame(HWND ParentWnd) override;
    void WINAPI DestroyFrame() override;
    void WINAPI Notification(int ID) override;
    // The line next to "Check now", and whether there is an update to install. Kept while the page is closed.
    void SetUpdateStatus(const std::wstring& text, bool canInstall);
    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);

private:
    LRESULT HandleMessage(UINT message, WPARAM wParam, LPARAM lParam);

    void CreateControls();
    void LayoutControls();
    void LoadIntoControls(const SubsonicConfig& config);
    SubsonicConfig ReadFromControls() const;
    void SaveFromControls();
    void TestConnection();
    enum class Status { Neutral, Ok, Error };
    void SetStatus(Status status, const std::wstring& text);
    void UpdateBitRateEnabled();
    void MarkModified();
    void UpdateTheme(COLORREF background);
    void UpdateFonts(int height);

    HWND CreateControl(const wchar_t* className, const std::wstring& caption, DWORD style, int id = 0, DWORD exStyle = 0);
    HWND CreateLabel(const std::wstring& caption);
    HWND CreateCheck(int id, const std::wstring& caption);

    ComPtr<IAIMPCore> core_;
    std::function<void(const SubsonicConfig&)> apply_;
    std::function<void(const SubsonicConfig&, TestDone)> test_;
    std::function<void()> checkUpdates_;
    std::function<void()> installUpdate_;
    std::wstring updateText_;
    bool canInstall_{false};
    HWND host_{nullptr};
    HWND serverUrlEdit_{nullptr};
    HWND usernameEdit_{nullptr};
    HWND passwordEdit_{nullptr};
    HWND showPasswordCheck_{nullptr};
    HWND streamFormatCombo_{nullptr};
    HWND maxBitRateLabel_{nullptr};
    HWND maxBitRateEdit_{nullptr};
    HWND scrobbleCheck_{nullptr};
    HWND autoRefreshCheck_{nullptr};
    HWND ignoreTlsCertificateErrorsCheck_{nullptr};
    HWND debugLoggingCheck_{nullptr};
    HWND checkUpdatesCheck_{nullptr};
    HWND checkNowButton_{nullptr};
    HWND updateLabel_{nullptr};
    HWND installButton_{nullptr};
    HWND testButton_{nullptr};
    HWND statusLabel_{nullptr};
    HWND groups_[4]{};       // the captions; the frames are drawn by the page
    RECT groupFrames_[4]{};
    RECT statusArea_{};      // where the test result may go, next to the button
    std::vector<HWND> labels_;
    std::vector<std::wstring> streamFormats_; // what each drop-down line stands for
    HFONT font_{nullptr};
    HFONT boldFont_{nullptr};
    int fontHeight_{0};
    int testGeneration_{0}; // tells a late test result that it is no longer wanted
    Status status_{Status::Neutral};
    bool dark_{false};
    COLORREF backgroundColor_{RGB(255, 255, 255)};
    COLORREF textColor_{RGB(0, 0, 0)};
    COLORREF editBackgroundColor_{RGB(255, 255, 255)};
    HBRUSH backgroundBrush_{nullptr};
    HBRUSH editBackgroundBrush_{nullptr};
    bool loading_{false};
};
