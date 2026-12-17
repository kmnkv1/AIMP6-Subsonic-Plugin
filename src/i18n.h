#pragma once

#include <string>

// UI strings in English, Russian and Chinese. The language follows AIMP's
// own interface language and falls back to the Windows UI language.

namespace L10n {

enum class Lang { En, Ru, Zh };

// aimpLanguage is the name of AIMP's language file, e.g. "russian.lng"; empty means unknown.
Lang Detect(const std::wstring& aimpLanguage);
void SetLanguage(Lang lang);
Lang Language();

const wchar_t* Tr(const wchar_t* en, const wchar_t* ru, const wchar_t* zh);

} // namespace L10n
