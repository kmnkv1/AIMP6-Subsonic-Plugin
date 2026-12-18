#include "Common.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <vector>

#include <windows.h>
#include <wincrypt.h>

#include "Aimp.h"
#include "Version.h"

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }
    const int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string result(length, '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length, nullptr, nullptr);
    return result;
}

std::wstring Utf8ToWideString(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    std::wstring result(length, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), result.data(), length);
    return result;
}

static std::wstring BytesToHex(const unsigned char* data, size_t size, bool upper = false) {
    const wchar_t* digits = upper ? L"0123456789ABCDEF" : L"0123456789abcdef";
    std::wstring result;
    result.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        result.push_back(digits[data[i] >> 4]);
        result.push_back(digits[data[i] & 0x0F]);
    }
    return result;
}

std::wstring UrlEncode(const std::wstring& value) {
    std::wstring result;
    for (const unsigned char ch : WideToUtf8(value)) {
        const bool unreserved =
            (ch >= 'A' && ch <= 'Z') ||
            (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~';
        if (unreserved) {
            result.push_back(ch);
        } else {
            result += L'%' + BytesToHex(&ch, 1, true);
        }
    }
    return result;
}

std::wstring UrlDecode(const std::wstring& value) {
    std::string bytes;
    bytes.reserve(value.size());
    for (size_t i = 0; i < value.size(); ++i) {
        const wchar_t ch = value[i];
        if (ch == L'%' && i + 2 < value.size()) {
            const wchar_t hexChars[3] = { value[i + 1], value[i + 2], 0 };
            wchar_t* end = nullptr;
            const unsigned long decoded = wcstoul(hexChars, &end, 16);
            if (end == hexChars + 2 && decoded <= 0xFF) {
                bytes.push_back(static_cast<char>(decoded));
                i += 2;
                continue;
            }
        }
        if (ch == L'+') {
            bytes.push_back(' ');
        } else if (ch <= 0x7F) {
            bytes.push_back(static_cast<char>(ch));
        } else {
            const std::wstring one(1, ch);
            bytes += WideToUtf8(one);
        }
    }
    return Utf8ToWideString(bytes);
}

// Despite its name CryptHashCertificate hashes any bytes, in one call and with nothing to clean up.
static std::wstring HashHex(ALG_ID algorithm, const std::string& bytes) {
    BYTE hash[32]{};
    DWORD size = sizeof(hash);
    if (!CryptHashCertificate(0, algorithm, 0, reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), hash, &size)) {
        return {};
    }
    return BytesToHex(hash, size);
}

std::wstring Md5Hex(const std::wstring& value) {
    return HashHex(CALG_MD5, WideToUtf8(value));
}

std::wstring Sha256Hex(const std::string& bytes) {
    return HashHex(CALG_SHA_256, bytes);
}

namespace {

std::atomic_bool g_debugLoggingEnabled{false};

std::wstring NowText() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &time);
    std::wostringstream out;
    out << std::put_time(&tm, L"%Y-%m-%d %H:%M:%S");
    return out.str();
}

std::wstring Lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    return value;
}

bool IsQueryParamStart(const std::wstring& value, size_t keyPos) {
    return keyPos == 0 || value[keyPos - 1] == L'?' || value[keyPos - 1] == L'&';
}

void RedactQueryParam(std::wstring& value, const std::wstring& key) {
    const std::wstring needle = key + L"=";
    std::wstring lower = Lowercase(value);
    const std::wstring lowerNeedle = Lowercase(needle);
    size_t searchFrom = 0;
    while (true) {
        const size_t keyPos = lower.find(lowerNeedle, searchFrom);
        if (keyPos == std::wstring::npos) {
            break;
        }
        if (!IsQueryParamStart(value, keyPos)) {
            searchFrom = keyPos + lowerNeedle.size();
            continue;
        }
        const size_t valueStart = keyPos + needle.size();
        const size_t valueEnd = value.find(L'&', valueStart);
        value.replace(valueStart, valueEnd == std::wstring::npos ? std::wstring::npos : valueEnd - valueStart, L"<redacted>");
        lower = Lowercase(value);
        searchFrom = valueStart + 10;
    }
}

bool IsKeyBoundary(const std::wstring& value, size_t pos) {
    if (pos == 0) {
        return true;
    }
    const wchar_t previous = value[pos - 1];
    return iswspace(previous) || previous == L'"' || previous == L'\'' ||
        previous == L'{' || previous == L',' || previous == L';' || previous == L'&';
}

void RedactKeyValue(std::wstring& value, const std::wstring& key) {
    std::wstring lower = Lowercase(value);
    const std::wstring lowerKey = Lowercase(key);
    size_t searchFrom = 0;
    while (true) {
        const size_t keyPos = lower.find(lowerKey, searchFrom);
        if (keyPos == std::wstring::npos) {
            break;
        }
        if (!IsKeyBoundary(value, keyPos)) {
            searchFrom = keyPos + lowerKey.size();
            continue;
        }

        size_t separator = keyPos + key.size();
        while (separator < value.size() && iswspace(value[separator])) {
            ++separator;
        }
        if (separator >= value.size() || (value[separator] != L'=' && value[separator] != L':')) {
            searchFrom = keyPos + lowerKey.size();
            continue;
        }

        size_t valueStart = separator + 1;
        while (valueStart < value.size() && iswspace(value[valueStart])) {
            ++valueStart;
        }
        const bool quoted = valueStart < value.size() && (value[valueStart] == L'"' || value[valueStart] == L'\'');
        const bool redactToLineEnd = lowerKey.contains(L"authorization");
        const wchar_t quote = quoted ? value[valueStart++] : 0;
        size_t valueEnd = valueStart;
        while (valueEnd < value.size()) {
            const wchar_t ch = value[valueEnd];
            if ((quoted && ch == quote) ||
                (!quoted && redactToLineEnd && (ch == L'\r' || ch == L'\n')) ||
                (!quoted && !redactToLineEnd && (iswspace(ch) || ch == L'&' || ch == L',' || ch == L';'))) {
                break;
            }
            ++valueEnd;
        }
        value.replace(valueStart, valueEnd - valueStart, L"<redacted>");
        lower = Lowercase(value);
        searchFrom = valueStart + 10;
    }
}

} // namespace

static void WriteLog(const std::wstring& message) {
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    const auto path = DataDirectory() / L"aimp_subsonic.log";
    static bool trimmed = false;
    if (!trimmed) {
        trimmed = true;
        std::error_code ec;
        if (std::filesystem::file_size(path, ec) > 4 * 1024 * 1024 && !ec) {
            std::filesystem::remove(path, ec);
        }
    }
    std::ofstream file(path, std::ios::binary | std::ios::app);
    if (!file) {
        return;
    }
    file << WideToUtf8(L"[" + NowText() + L"] " + RedactSensitiveText(message) + L"\r\n");
}

void LogInfo(const std::wstring& message) {
    if (g_debugLoggingEnabled.load()) {
        WriteLog(message);
    }
}

void LogCurrentException(const char* where) noexcept {
    try {
        std::string what = "unknown exception";
        try {
            throw;
        } catch (const std::exception& error) {
            what = error.what();
        } catch (...) {
        }
        WriteLog(L"Exception stopped in " + Utf8ToWideString(where) + L": " + Utf8ToWideString(what));
    } catch (...) {
        // Out of memory or no log file: there is nothing left to report with.
    }
}

void SetDebugLoggingEnabled(bool enabled) {
    g_debugLoggingEnabled.store(enabled);
}

bool IsDebugLoggingEnabled() {
    return g_debugLoggingEnabled.load();
}

void ShowPluginMessage(const std::wstring& message) {
    LogInfo(message);
    MessageBoxW(nullptr, message.c_str(), L"AIMP Subsonic " AIMP_SUBSONIC_VERSION, MB_OK | MB_ICONINFORMATION);
}

std::wstring FormatLastWindowsError(const std::wstring& prefix) {
    const DWORD error = GetLastError();
    wchar_t* buffer = nullptr;
    FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        error,
        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
        reinterpret_cast<LPWSTR>(&buffer),
        0,
        nullptr);

    std::wstring result = prefix + L" (Win32 " + std::to_wstring(error) + L")";
    if (buffer) {
        result += L": ";
        result += buffer;
        LocalFree(buffer);
    }
    return result;
}

std::wstring RedactSensitiveUrl(const std::wstring& url) {
    std::wstring result = url;
    const wchar_t* keys[] = {
        L"u", L"p", L"t", L"s",
        L"username", L"password", L"token", L"salt", L"authorization", L"auth"
    };
    for (const wchar_t* key : keys) {
        RedactQueryParam(result, key);
    }
    return result;
}

std::wstring RedactSensitiveText(const std::wstring& text) {
    std::wstring result = RedactSensitiveUrl(text);
    const wchar_t* keys[] = {
        L"password",
        L"passwordProtected",
        L"token",
        L"salt",
        L"authorization"
    };
    for (const wchar_t* key : keys) {
        RedactKeyValue(result, key);
        RedactKeyValue(result, std::wstring(L"\"") + key + L"\"");
    }
    return result;
}

namespace L10n {

namespace {

Lang WindowsLanguage() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
    case LANG_RUSSIAN:
    case LANG_BELARUSIAN:
    case LANG_UKRAINIAN:
    case LANG_KAZAK:
        return Lang::Ru;
    case LANG_CHINESE:
        return Lang::Zh;
    default:
        return Lang::En;
    }
}

Lang g_language = WindowsLanguage();

} // namespace

Lang Detect(const std::wstring& aimpLanguage) {
    const std::wstring name = Lowercase(aimpLanguage);
    if (name.empty()) {
        return WindowsLanguage();
    }
    if (name.contains(L"chinese") || name.contains(L"hongkong")) {
        return Lang::Zh;
    }
    // Languages whose speakers are generally better served by Russian than by English.
    for (const wchar_t* ru : { L"russian", L"belarusian", L"ukrainian", L"kazakh", L"tatar" }) {
        if (name.contains(ru)) {
            return Lang::Ru;
        }
    }
    return Lang::En;
}

void SetLanguage(Lang lang) {
    g_language = lang;
}

const wchar_t* Tr(const wchar_t* en, const wchar_t* ru, const wchar_t* zh) {
    switch (g_language) {
    case Lang::Ru: return ru;
    case Lang::Zh: return zh;
    default: return en;
    }
}

} // namespace L10n

namespace {

const wchar_t* kKeyPassword = L"AIMPSubsonic\\Password"; // plain text, read from 1.x settings only
const wchar_t* kKeyPasswordProtected = L"AIMPSubsonic\\PasswordProtected";
const wchar_t* kProtectedSecretPrefix = L"dpapi:v1:";

int HexValue(wchar_t ch) {
    if (ch >= L'0' && ch <= L'9') return ch - L'0';
    if (ch >= L'a' && ch <= L'f') return ch - L'a' + 10;
    if (ch >= L'A' && ch <= L'F') return ch - L'A' + 10;
    return -1;
}

std::optional<std::vector<BYTE>> HexToBytes(const std::wstring& text) {
    if (text.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<BYTE> bytes;
    bytes.reserve(text.size() / 2);
    for (size_t i = 0; i < text.size(); i += 2) {
        const int high = HexValue(text[i]);
        const int low = HexValue(text[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        bytes.push_back(static_cast<BYTE>((high << 4) | low));
    }
    return bytes;
}

std::wstring ProtectSecret(const std::wstring& secret) {
    if (secret.empty()) {
        return {};
    }

    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<wchar_t*>(secret.data()));
    input.cbData = static_cast<DWORD>(secret.size() * sizeof(wchar_t));

    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"AIMP Subsonic password", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        LogInfo(FormatLastWindowsError(L"DPAPI password protection failed"));
        return {};
    }

    std::wstring protectedText = kProtectedSecretPrefix;
    protectedText += BytesToHex(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return protectedText;
}

std::optional<std::wstring> UnprotectSecret(const std::wstring& protectedText) {
    if (protectedText.empty()) {
        return std::wstring();
    }
    const std::wstring_view prefix = kProtectedSecretPrefix;
    if (!protectedText.starts_with(prefix)) {
        return std::nullopt;
    }

    auto bytes = HexToBytes(protectedText.substr(prefix.size()));
    if (!bytes) {
        LogInfo(L"DPAPI password unprotect skipped: invalid protected payload.");
        return std::nullopt;
    }

    DATA_BLOB input{};
    input.pbData = bytes->data();
    input.cbData = static_cast<DWORD>(bytes->size());
    DATA_BLOB output{};
    LPWSTR description = nullptr;
    if (!CryptUnprotectData(&input, &description, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        LogInfo(FormatLastWindowsError(L"DPAPI password unprotect failed"));
        return std::nullopt;
    }
    if (description) {
        LocalFree(description);
    }

    std::optional<std::wstring> result;
    if (output.cbData % sizeof(wchar_t) == 0) {
        result = std::wstring(reinterpret_cast<wchar_t*>(output.pbData), output.cbData / sizeof(wchar_t));
    } else {
        LogInfo(L"DPAPI password unprotect failed: invalid decoded payload size.");
    }
    LocalFree(output.pbData);
    return result;
}

void NormalizeConfig(SubsonicConfig& config) {
    while (!config.serverUrl.empty() && config.serverUrl.back() == L'/') {
        config.serverUrl.pop_back();
    }
    if (config.streamFormat.empty()) {
        config.streamFormat = L"mp3";
    }
    if (config.maxBitRate <= 0) {
        config.maxBitRate = 320;
    }
    if (config.libraryPageSize <= 0 || config.libraryPageSize > 500) {
        config.libraryPageSize = 500;
    }
}

bool HasConnectionSettings(const SubsonicConfig& config) {
    return !config.serverUrl.empty() && !config.username.empty() && !config.password.empty();
}

// Every setting but the password, once: its key in AIMP.ini and where it lives.
template <typename Config, typename Visit>
void ForEachSetting(Config& config, Visit visit) {
    visit(L"AIMPSubsonic\\ServerUrl", config.serverUrl);
    visit(L"AIMPSubsonic\\Username", config.username);
    visit(L"AIMPSubsonic\\StreamFormat", config.streamFormat);
    visit(L"AIMPSubsonic\\MaxBitRate", config.maxBitRate);
    visit(L"AIMPSubsonic\\LibraryPageSize", config.libraryPageSize);
    visit(L"AIMPSubsonic\\DebugLogging", config.debugLogging);
    visit(L"AIMPSubsonic\\IgnoreTlsCertificateErrors", config.ignoreTlsCertificateErrors);
    visit(L"AIMPSubsonic\\Scrobble", config.scrobble);
    visit(L"AIMPSubsonic\\AutoRefresh", config.autoRefresh);
    visit(kSettingCheckUpdates, config.checkUpdates);
}

// AIMP's settings store. A value that is not there leaves a number as it was and a string empty.
struct Settings {
    IAIMPCore* core;
    IAIMPConfig* config;

    void Read(const wchar_t* key, std::wstring& value) const {
        ComPtr<IAIMPString> text;
        if (const auto name = MakeAimpString(core, key); !name || FAILED(config->GetValueAsString(name.Get(), &text))) {
            text.Detach();
        }
        value = FromAimpString(text.Get());
    }
    void Read(const wchar_t* key, int& value) const {
        if (const auto name = MakeAimpString(core, key)) {
            config->GetValueAsInt32(name.Get(), &value);
        }
    }
    void Read(const wchar_t* key, bool& value) const {
        int number = value;
        Read(key, number);
        value = number != 0;
    }
    void Write(const wchar_t* key, const std::wstring& value) const {
        const auto name = MakeAimpString(core, key);
        const auto text = MakeAimpString(core, value);
        if (name && text) {
            config->SetValueAsString(name.Get(), text.Get());
        }
    }
    void Write(const wchar_t* key, int value) const { // and bool
        if (const auto name = MakeAimpString(core, key)) {
            config->SetValueAsInt32(name.Get(), value);
        }
    }
};

std::filesystem::path PluginDirectory() {
    wchar_t path[MAX_PATH]{};
    if (!GetModuleFileNameW(g_moduleHandle, path, MAX_PATH)) {
        std::error_code ec;
        return std::filesystem::current_path(ec);
    }
    return std::filesystem::path(path).parent_path();
}

std::filesystem::path g_dataDirectory;

bool IsWritableDirectory(const std::filesystem::path& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto probe = dir / L".write-test";
    HANDLE file = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(file);
    return true;
}

} // namespace

void InitDataDirectory(IAIMPCore* core) {
    const std::filesystem::path legacy = PluginDirectory();
    std::vector<std::filesystem::path> candidates;
    ComPtr<IAIMPString> profile;
    if (core && SUCCEEDED(core->GetPath(AIMP_CORE_PATH_PROFILE, &profile)) && profile) {
        if (const std::wstring path = FromAimpString(profile.Get()); !path.empty()) {
            candidates.push_back(std::filesystem::path(path) / L"aimp_subsonic");
        }
    }
    wchar_t localAppData[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH) > 0) {
        candidates.push_back(std::filesystem::path(localAppData) / L"aimp_subsonic");
    }
    candidates.push_back(legacy);

    for (const auto& candidate : candidates) {
        if (IsWritableDirectory(candidate)) {
            g_dataDirectory = candidate;
            break;
        }
    }
    if (g_dataDirectory.empty()) {
        g_dataDirectory = legacy;
    }

    // One-time migration of the 1.0.0 layout (cache next to the DLL).
    std::error_code ec;
    const auto oldCache = legacy / L"cache";
    const auto newCache = g_dataDirectory / L"cache";
    if (g_dataDirectory != legacy && std::filesystem::exists(oldCache, ec) && !std::filesystem::exists(newCache, ec)) {
        std::filesystem::copy(oldCache, newCache, std::filesystem::copy_options::recursive, ec);
    }
}

std::filesystem::path DataDirectory() {
    return g_dataDirectory.empty() ? PluginDirectory() : g_dataDirectory;
}

std::string ReadFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    std::string bytes(file ? static_cast<size_t>(file.tellg()) : 0, '\0');
    file.seekg(0).read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<size_t>(file.gcount()));
    return bytes;
}

SubsonicConfig LoadSavedConfig(IAIMPCore* core) {
    SubsonicConfig config;
    if (const auto serviceConfig = As<IAIMPServiceConfig>(core, IID_IAIMPServiceConfig)) {
        const Settings settings{core, serviceConfig.Get()};
        ForEachSetting(config, [&](const wchar_t* key, auto& value) { settings.Read(key, value); });
        std::wstring protectedPassword;
        settings.Read(kKeyPasswordProtected, protectedPassword);
        if (const auto password = UnprotectSecret(protectedPassword)) {
            config.password = *password;
        } else {
            settings.Read(kKeyPassword, config.password);
        }
        NormalizeConfig(config);
    }
    return config;
}

std::optional<SubsonicConfig> LoadPluginConfig(IAIMPCore* core) {
    SubsonicConfig config = LoadSavedConfig(core);
    if (!HasConnectionSettings(config)) {
        return std::nullopt;
    }
    LogInfo(L"Config loaded from AIMP settings. Server: " + config.serverUrl);
    return config;
}

int LoadIntSetting(IAIMPCore* core, const wchar_t* key, int fallback) {
    if (const auto serviceConfig = As<IAIMPServiceConfig>(core, IID_IAIMPServiceConfig)) {
        Settings{core, serviceConfig.Get()}.Read(key, fallback);
    }
    return fallback;
}

void SaveIntSetting(IAIMPCore* core, const wchar_t* key, int value) {
    if (const auto serviceConfig = As<IAIMPServiceConfig>(core, IID_IAIMPServiceConfig)) {
        Settings{core, serviceConfig.Get()}.Write(key, value);
    }
}

bool SavePluginConfig(IAIMPCore* core, const SubsonicConfig& input) {
    const auto serviceConfig = As<IAIMPServiceConfig>(core, IID_IAIMPServiceConfig);
    if (!serviceConfig) {
        LogInfo(L"SavePluginConfig failed: IAIMPServiceConfig unavailable.");
        return false;
    }

    SubsonicConfig config = input;
    NormalizeConfig(config);
    // Protected before anything is written: a failure leaves the saved settings as they were.
    const std::wstring protectedPassword = ProtectSecret(config.password);
    if (protectedPassword.empty() && !config.password.empty()) {
        LogInfo(L"SavePluginConfig failed: password could not be protected.");
        return false;
    }
    const Settings settings{core, serviceConfig.Get()};
    ForEachSetting(config, [&](const wchar_t* key, const auto& value) { settings.Write(key, value); });
    settings.Write(kKeyPasswordProtected, protectedPassword);
    settings.Write(kKeyPassword, std::wstring());
    serviceConfig->FlushCache();
    LogInfo(L"Config saved to AIMP settings. Server: " + config.serverUrl +
        L", StreamFormat=" + config.streamFormat +
        L", MaxBitRate=" + std::to_wstring(config.maxBitRate));
    return true;
}
