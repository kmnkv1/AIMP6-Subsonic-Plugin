#include "i18n.h"

#include <cwctype>
#include <windows.h>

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
    std::wstring name = aimpLanguage;
    for (auto& ch : name) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    if (name.empty()) {
        return WindowsLanguage();
    }
    if (name.find(L"chinese") != std::wstring::npos || name.find(L"hongkong") != std::wstring::npos) {
        return Lang::Zh;
    }
    // Languages whose speakers are generally better served by Russian than by English.
    for (const wchar_t* ru : { L"russian", L"belarusian", L"ukrainian", L"kazakh", L"tatar" }) {
        if (name.find(ru) != std::wstring::npos) {
            return Lang::Ru;
        }
    }
    return Lang::En;
}

void SetLanguage(Lang lang) {
    g_language = lang;
}

Lang Language() {
    return g_language;
}

const wchar_t* Tr(const wchar_t* en, const wchar_t* ru, const wchar_t* zh) {
    switch (g_language) {
    case Lang::Ru: return ru;
    case Lang::Zh: return zh;
    default: return en;
    }
}

} // namespace L10n
