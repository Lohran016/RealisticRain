#include "ui/i18n.h"

#include <windows.h>

#include <string>
#include <unordered_map>

#include "config/ini.h"
#include "ui/number_format.h"

namespace rr::ui {
namespace {
Lang g_lang = Lang::PtBR;

constexpr Lang kOrder[kLangCount] = {Lang::PtBR, Lang::En, Lang::Ru, Lang::Zh, Lang::Ja, Lang::Es, Lang::Pl, Lang::De, Lang::Tr, Lang::Ko, Lang::It};
constexpr const char* kSettings[kLangCount] = {"pt-BR", "en", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it"};
// UTF-8 (the source is compiled with /utf-8).
constexpr const char* kNames[kLangCount] = {"Português (Brasil)", "English", "Русский", "简体中文", "日本語", "Español", "Polski", "Deutsch", "Türkçe", "한국어", "Italiano"};

NumberStyle StyleOf(Lang lang) {
    switch (lang) {
    case Lang::PtBR:
    case Lang::Es:
    case Lang::De:
    case Lang::Tr:
    case Lang::It: return NumberStyle::Portuguese; // 1.234,5
    case Lang::Ru:
    case Lang::Pl: return NumberStyle::Space;      // 1 234,5
    default: return NumberStyle::English;          // 1,234.5
    }
}

// English text -> row, built once on first use.
const std::unordered_map<std::string_view, const TextRow*>& Index() {
    static const auto index = [] {
        std::unordered_map<std::string_view, const TextRow*> m;
        const auto rows = TextRows();
        m.reserve(rows.size() * 2);
        for (const TextRow& r : rows) m.emplace(r.en, &r);
        return m;
    }();
    return index;
}
} // namespace

void SetLang(Lang lang) {
    g_lang = lang;
    SetNumberStyle(StyleOf(lang));
}

Lang CurrentLang() { return g_lang; }

Lang LangAt(int index) { return index >= 0 && index < kLangCount ? kOrder[index] : Lang::En; }
const char* LangSetting(Lang lang) { return kSettings[static_cast<int>(lang)]; }
const char* LangNativeName(Lang lang) { return kNames[static_cast<int>(lang)]; }

Lang LangFromSetting(std::string_view setting) {
    const std::string_view s = Trim(setting);
    for (int i = 0; i < kLangCount; ++i)
        if (IEquals(s, kSettings[i])) return static_cast<Lang>(i);
    return Lang::PtBR;
}

Lang SystemLang() {
    const LANGID id = GetUserDefaultUILanguage();
    switch (PRIMARYLANGID(id)) {
    case LANG_PORTUGUESE: return Lang::PtBR;
    case LANG_RUSSIAN: return Lang::Ru;
    case LANG_JAPANESE: return Lang::Ja;
    case LANG_SPANISH: return Lang::Es;
    case LANG_POLISH: return Lang::Pl;
    case LANG_GERMAN: return Lang::De;
    case LANG_TURKISH: return Lang::Tr;
    case LANG_KOREAN: return Lang::Ko;
    case LANG_ITALIAN: return Lang::It;
    case LANG_CHINESE:
        return SUBLANGID(id) == SUBLANG_CHINESE_SIMPLIFIED || SUBLANGID(id) == SUBLANG_CHINESE_SINGAPORE ? Lang::Zh : Lang::En;
    default: return Lang::En;
    }
}

const char* RowText(const TextRow& row, Lang lang) {
    const int i = static_cast<int>(lang) - static_cast<int>(Lang::Ru);
    return i >= 0 && i < 9 && row.other[i] && *row.other[i] ? row.other[i] : row.en;
}

const char* TrOther(const char* en) {
    if (!en) return en;
    const auto& index = Index();
    const auto it = index.find(std::string_view(en));
    return it == index.end() ? en : RowText(*it->second, g_lang);
}

} // namespace rr::ui
