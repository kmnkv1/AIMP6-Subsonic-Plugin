#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "apiCore.h"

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
};

SubsonicConfig DefaultSubsonicConfig();
std::optional<SubsonicConfig> LoadPluginConfig(IAIMPCore* core);
bool SavePluginConfig(IAIMPCore* core, const SubsonicConfig& config);
std::wstring PluginDirectory();

// Writable per-user directory for the index cache, covers and the log:
// <AIMP profile>\aimp_subsonic, falling back to %LOCALAPPDATA%\aimp_subsonic and
// finally to the plugin directory. Data left next to the DLL by 1.0.0 is copied over once.
void InitDataDirectory(IAIMPCore* core);
std::filesystem::path DataDirectory();
