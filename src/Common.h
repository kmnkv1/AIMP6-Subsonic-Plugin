#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include <windows.h>

#include "apiCore.h"

// The plugin DLL (or, in a test, the test program).
extern HMODULE g_moduleHandle;

std::string WideToUtf8(const std::wstring& value);
std::wstring Utf8ToWideString(const std::string& value);
std::wstring UrlEncode(const std::wstring& value);
std::wstring UrlDecode(const std::wstring& value);
std::wstring Md5Hex(const std::wstring& value);
std::wstring Sha256Hex(const std::string& bytes);

void LogInfo(const std::wstring& message);
// For the catch (...) block at every entry point from AIMP, Windows or a thread start: writes the
// place and the exception's what() to the log, whether or not debug logging is on. Never throws.
// Call it only while an exception is being handled. Access violations are not C++ exceptions
// and are deliberately not caught anywhere: they are bugs and have to surface.
void LogCurrentException(const char* where) noexcept;
void SetDebugLoggingEnabled(bool enabled);
bool IsDebugLoggingEnabled();
void ShowPluginMessage(const std::wstring& message);
std::wstring FormatLastWindowsError(const std::wstring& prefix);
std::wstring RedactSensitiveText(const std::wstring& text);
std::wstring RedactSensitiveUrl(const std::wstring& url);

// UI strings in English, Russian and Chinese. The language follows AIMP's
// own interface language and falls back to the Windows UI language.

namespace L10n {

enum class Lang { En, Ru, Zh };

// aimpLanguage is the name of AIMP's language file, e.g. "russian.lng"; empty means unknown.
Lang Detect(const std::wstring& aimpLanguage);
void SetLanguage(Lang lang);

const wchar_t* Tr(const wchar_t* en, const wchar_t* ru, const wchar_t* zh);

} // namespace L10n

struct SubsonicConfig {
    std::wstring serverUrl;
    std::wstring username;
    std::wstring password;
    std::wstring streamFormat{L"mp3"};
    int maxBitRate{320};
    int libraryPageSize{500};
    bool debugLogging{false};
    bool ignoreTlsCertificateErrors{false};
    bool scrobble{true};
    bool autoRefresh{true};
    bool checkUpdates{true};
};

// What is saved, complete or not: the options page shows it as it is.
SubsonicConfig LoadSavedConfig(IAIMPCore* core);
// The same, if it names a server, a user and a password.
std::optional<SubsonicConfig> LoadPluginConfig(IAIMPCore* core);
bool SavePluginConfig(IAIMPCore* core, const SubsonicConfig& config);

// Read on their own, because they matter before a server is set up.
inline constexpr wchar_t kSettingCheckUpdates[] = L"AIMPSubsonic\\CheckUpdates";
inline constexpr wchar_t kSettingLastUpdateCheck[] = L"AIMPSubsonic\\LastUpdateCheck"; // hours since 1970
int LoadIntSetting(IAIMPCore* core, const wchar_t* key, int fallback);
void SaveIntSetting(IAIMPCore* core, const wchar_t* key, int value);

// Writable per-user directory for the index cache, covers and the log:
// <AIMP profile>\aimp_subsonic, falling back to %LOCALAPPDATA%\aimp_subsonic and
// finally to the plugin directory. Data left next to the DLL by 1.0.0 is copied over once.
void InitDataDirectory(IAIMPCore* core);
std::filesystem::path DataDirectory();
// The whole file, or nothing if it cannot be read.
std::string ReadFile(const std::filesystem::path& path);
