// PS5 File Explorer - French / English UI strings.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/localization.hpp"
#include <string>
#include <string_view>
namespace hui::lang
{
// The application ships French (default) and English; selecting a language
// goes through i18n::Locale so persisted settings and font discovery agree.
inline bool french()
{
    return i18n::current().base() == "fr";
}
inline const char *t(const char *fr, const char *en)
{
    return french() ? fr : en;
}
inline std::string ts(std::string_view fr, std::string_view en)
{
    return french() ? std::string(fr) : std::string(en);
}
inline std::string toggle_target()
{
    return french() ? "en" : "fr";
}
inline const char *language_name()
{
    return french() ? "Français" : "English";
}
} // namespace hui::lang
