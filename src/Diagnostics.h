#pragma once

#include <string>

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
