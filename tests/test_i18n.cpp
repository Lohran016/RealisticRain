#include "test_framework.h"

#include "config/config.h"
#include "ui/i18n.h"
#include "ui/number_format.h"
#include "ui/panel_fields.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <vector>

using namespace rr;
using namespace rr::ui;

namespace {

// The conversions of a printf / std::format string in order ("%s", "%d", "%.1f" -> s, d, f; "{}" and "{:.1f}" kept as they are).
// A Windows variable written between percent signs ("%USERPROFILE%") is text, not a conversion.
std::vector<std::string> Placeholders(const char* text) {
    std::vector<std::string> out;
    const std::string s = text;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%') {
            if (i + 1 < s.size() && s[i + 1] == '%') {
                ++i;
                continue;
            }
            size_t name = i + 1;
            while (name < s.size() && ((s[name] >= 'A' && s[name] <= 'Z') || s[name] == '_')) ++name;
            if (name >= i + 3 && name < s.size() && s[name] == '%') {
                i = name;
                continue;
            }
            size_t j = i + 1;
            while (j < s.size() && std::strchr("-+ 0#.123456789hlzjtLI", s[j])) ++j;
            out.push_back(std::string("%") + (j < s.size() ? s[j] : '?'));
            i = j;
        } else if (s[i] == '{') {
            if (i + 1 < s.size() && s[i + 1] == '{') {
                ++i;
                continue;
            }
            const size_t close = s.find('}', i);
            out.push_back(s.substr(i, close == std::string::npos ? std::string::npos : close - i + 1));
            if (close == std::string::npos) break;
            i = close;
        }
    }
    return out;
}

std::string IdSuffix(const char* text) {
    const char* p = std::strstr(text, "##");
    return p ? p : "";
}

const TextRow* FindRow(const char* en) {
    for (const TextRow& r : TextRows())
        if (!std::strcmp(r.en, en)) return &r;
    return nullptr;
}

constexpr Lang kOthers[] = {Lang::Ru, Lang::Zh, Lang::Ja, Lang::Es, Lang::Pl, Lang::De, Lang::Tr, Lang::Ko, Lang::It};

} // namespace

RR_TEST(I18n_SettingValuesRoundTripForEveryLanguage) {
    const char* values[] = {"pt-BR", "en", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it"};
    static_assert(sizeof(values) / sizeof(values[0]) == kLangCount);
    for (int i = 0; i < kLangCount; ++i) {
        const Lang l = LangFromSetting(values[i]);
        RR_CHECK(static_cast<int>(l) == i);
        RR_CHECK(std::strcmp(LangSetting(l), values[i]) == 0);
        RR_CHECK(LangAt(i) == l);
        RR_CHECK(LangNativeName(l) && *LangNativeName(l));
    }
    RR_CHECK(LangFromSetting("EN") == Lang::En && LangFromSetting(" ru ") == Lang::Ru && LangFromSetting("PT-br") == Lang::PtBR);
    RR_CHECK(LangFromSetting(" DE ") == Lang::De && std::strcmp(LangNativeName(Lang::De), "Deutsch") == 0);
    RR_CHECK(LangFromSetting("") == Lang::PtBR && LangFromSetting("xx") == Lang::PtBR);
    std::set<std::string> names;
    for (int i = 0; i < kLangCount; ++i) names.insert(LangNativeName(LangAt(i)));
    RR_CHECK(static_cast<int>(names.size()) == kLangCount);
    RR_CHECK(std::strcmp(LangNativeName(Lang::Ja), "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E") == 0); // 日本語
    RR_CHECK(std::strcmp(LangNativeName(Lang::Ko), "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4") == 0); // 한국어
    RR_CHECK(LangFromSetting(" KO ") == Lang::Ko);
    RR_CHECK(LangFromSetting(" IT ") == Lang::It && std::strcmp(LangNativeName(Lang::It), "Italiano") == 0);
}

RR_TEST(I18n_ConfigAcceptsTheElevenLanguages) {
    for (const char* v : {"pt-BR", "en", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it", "ZH", "KO", "IT", ""}) {
        Config c;
        const auto r = ParseConfigText(std::string("[General]\nLanguage=") + v + "\n", c);
        RR_CHECK(r.warnings.empty());
        RR_CHECK(c.language == v);
    }
    Config c;
    const auto r = ParseConfigText("[General]\nLanguage=fr\n", c);
    RR_CHECK(!r.warnings.empty());
    RR_CHECK(c.language.empty());
}

RR_TEST(I18n_NumbersFollowTheLanguage) {
    struct Case {
        Lang lang;
        const char* expected;
    } cases[] = {{Lang::PtBR, "1.234,50"}, {Lang::En, "1,234.50"}, {Lang::Ru, "1 234,50"}, {Lang::Zh, "1,234.50"},
                 {Lang::Ja, "1,234.50"},   {Lang::Es, "1.234,50"}, {Lang::Pl, "1 234,50"}, {Lang::De, "1.234,50"},
                 {Lang::Tr, "1.234,50"}, {Lang::Ko, "1,234.50"}, {Lang::It, "1.234,50"}};
    char b[32];
    for (const Case& c : cases) {
        SetLang(c.lang);
        RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 1234.5, 2, true), c.expected) == 0);
        const bool comma = c.lang == Lang::PtBR || c.lang == Lang::Ru || c.lang == Lang::Es || c.lang == Lang::Pl || c.lang == Lang::De ||
                           c.lang == Lang::Tr || c.lang == Lang::It;
        RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 0.75, 2), comma ? "0,75" : "0.75") == 0);
    }
    SetLang(Lang::PtBR);
}

RR_TEST(I18n_TrPicksTheLanguage) {
    SetLang(Lang::PtBR);
    RR_CHECK(std::strcmp(Tr("Idioma", "Language"), "Idioma") == 0);
    SetLang(Lang::En);
    RR_CHECK(std::strcmp(Tr("Idioma", "Language"), "Language") == 0);
    const TextRow* row = FindRow("Language");
    RR_CHECK(row != nullptr);
    for (Lang l : kOthers) {
        SetLang(l);
        RR_CHECK(std::strcmp(Tr("Idioma", "Language"), RowText(*row, l)) == 0);
        RR_CHECK(std::strcmp(Tr("x", "No such text anywhere"), "No such text anywhere") == 0); // no row: English
        RR_CHECK(TrOther(nullptr) == nullptr);
    }
    SetLang(Lang::Ru);
    RR_CHECK(std::strcmp(Tr("Idioma", "Language"), "\xD0\xAF\xD0\xB7\xD1\x8B\xD0\xBA") == 0); // Язык
    SetLang(Lang::PtBR);
}

RR_TEST(I18n_EveryRowHasAllTranslationsWithTheSamePlaceholders) {
    std::set<std::string> keys;
    RR_CHECK(!TextRows().empty());
    for (const TextRow& r : TextRows()) {
        RR_CHECK(keys.insert(r.en).second); // one row per English text
        const auto ph = Placeholders(r.en);
        for (Lang l : kOthers) {
            const char* t = RowText(r, l);
            RR_CHECK(t && *t);
            RR_CHECK(Placeholders(t) == ph);
            RR_CHECK(IdSuffix(t) == IdSuffix(r.en));
            // (the same lines: a Turkish row had "\\n", a backslash and an n on the screen, until 2026-11-16)
            RR_CHECK(std::count(t, t + std::strlen(t), '\n') == std::count(r.en, r.en + std::strlen(r.en), '\n'));
            RR_CHECK(std::count(t, t + std::strlen(t), '\\') == std::count(r.en, r.en + std::strlen(r.en), '\\'));
        }
    }
}

RR_TEST(I18n_ARowWithoutKoreanShowsEnglish) {
    // Rows are added by other work in parallel; one written with the seven older translations only still compiles and gives
    // English in Korean.
    constexpr TextRow r = {"Hello", "ru", "zh", "ja", "es", "pl", "de", "tr"};
    RR_CHECK(std::strcmp(RowText(r, Lang::Ko), "Hello") == 0);
    RR_CHECK(std::strcmp(RowText(r, Lang::It), "Hello") == 0);
    RR_CHECK(std::strcmp(RowText(r, Lang::Tr), "tr") == 0);
    RR_CHECK(std::strcmp(RowText(r, Lang::Ru), "ru") == 0);
    // ...and one with Korean but written before Italian (2026-11-18) gives English in Italian.
    constexpr TextRow k = {"Hello", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko"};
    RR_CHECK(std::strcmp(RowText(k, Lang::It), "Hello") == 0);
    RR_CHECK(std::strcmp(RowText(k, Lang::Ko), "ko") == 0);
    constexpr TextRow i = {"Hello", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it"};
    RR_CHECK(std::strcmp(RowText(i, Lang::It), "it") == 0);
}

RR_TEST(I18n_PlaceholdersLeaveWindowsVariablesOut) {
    // "%USERPROFILE% olarak" must not read as the conversion "% o" (the diagnostic pack's text in Turkish).
    const auto ph = Placeholders("the folder is written as %USERPROFILE% olarak, %d of them");
    RR_CHECK(ph.size() == 1 && ph[0] == "%d");
    RR_CHECK(Placeholders("%USERPROFILE%. Send that file").empty());
    RR_CHECK(Placeholders("100%% of %s").size() == 1);
}

RR_TEST(I18n_DescriptorTextsAreTranslated) {
    // English texts of the descriptor tables (panel_fields.cpp) all have a row.
    SetLang(Lang::En);
    std::vector<std::string> english;
    for (const auto& f : FloatFields()) {
        english.push_back(LabelOf(f));
        english.push_back(TipOf(f));
        if (LabelIdleOf(f)) english.push_back(LabelIdleOf(f));
    }
    for (const auto& f : BoolFields()) {
        english.push_back(LabelOf(f));
        english.push_back(TipOf(f));
    }
    for (const auto& f : EnumFields()) {
        english.push_back(LabelOf(f));
        english.push_back(TipOf(f));
        for (int i = 0; i < f.count; ++i) english.push_back(OptionOf(f, i));
    }
    for (const std::string& e : english) RR_CHECK(FindRow(e.c_str()) != nullptr);
    // And the lookups reach them in every language.
    for (Lang l : kOthers) {
        SetLang(l);
        for (const auto& f : FloatFields()) {
            RR_CHECK(LabelOf(f) && *LabelOf(f));
            RR_CHECK(TipOf(f) && *TipOf(f));
        }
        RR_CHECK(std::strcmp(LabelOf(*FindField(&Config::intensity)), "Intensity") != 0);
        const auto* q = FindEnum("Visual", "Quality");
        RR_CHECK(q && OptionOf(*q, 0) && *OptionOf(*q, 0));
        SetLang(Lang::En);
        const std::string en = OptionOf(*q, 0);
        SetLang(l);
        RR_CHECK(en != OptionOf(*q, 0));
    }
    SetLang(Lang::PtBR);
}

RR_TEST(I18n_TurkishLookup) {
    SetLang(Lang::Tr);
    RR_CHECK(std::strcmp(LangNativeName(Lang::Tr), "T\xC3\xBCrk\xC3\xA7""e") == 0); // Türkçe
    RR_CHECK(std::strcmp(Tr("Idioma", "Language"), "Dil") == 0);
    RR_CHECK(std::strcmp(Tr("x", "No such text anywhere"), "No such text anywhere") == 0);
    // Dotted and dotless i, g with breve, s with cedilla are stored as UTF-8 and upper-cased by hand: "ÇİSENTİ" (drizzle).
    RR_CHECK(std::strcmp(Tr("x", "DRIZZLE"), "\xC3\x87\xC4\xB0SENT\xC4\xB0") == 0);
    RR_CHECK(std::strcmp(Tr("x", "NE"), "KD") == 0 && std::strcmp(Tr("x", "E"), "D") == 0);
    char b[32];
    RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 1234.5, 1, true), "1.234,5") == 0);
    SetLang(Lang::PtBR);
}

RR_TEST(I18n_GermanLookup) {
    SetLang(Lang::De);
    RR_CHECK(std::strcmp(Tr("Idioma", "Language"), "Sprache") == 0);
    RR_CHECK(std::strcmp(Tr("x", "No such text anywhere"), "No such text anywhere") == 0);
    // Umlauts and sharp s are stored as UTF-8: "mäßiger Regen" (moderate rain).
    RR_CHECK(std::strcmp(Tr("x", "moderate rain"), "m\xC3\xA4\xC3\x9F""iger Regen") == 0);
    // The compass uses Ost (O), not E.
    RR_CHECK(std::strcmp(Tr("x", "NE"), "NO") == 0 && std::strcmp(Tr("x", "E"), "O") == 0);
    char b[32];
    RR_CHECK(std::strcmp(FormatFixed(b, sizeof(b), 1234.5, 1, true), "1.234,5") == 0);
    SetLang(Lang::PtBR);
}

