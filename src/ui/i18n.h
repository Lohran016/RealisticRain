#pragma once
// Language of the Alt+R panel ([General] Language): Brazilian Portuguese, English, Russian, Chinese (Simplified), Japanese,
// Spanish, Polish, German, Turkish, Korean or Italian. Texts are written in place as Tr("pt-BR", "en"); the other languages are looked up by the English text in
// the table of i18n_table.cpp (English when a text has no row). Numbers follow the language's decimal separator
// (number_format.h). No ImGui here.

#include <cstddef>
#include <span>
#include <string_view>

namespace rr::ui {

enum class Lang { PtBR, En, Ru, Zh, Ja, Es, Pl, De, Tr, Ko, It };
inline constexpr int kLangCount = 11;

// The panel's language for the frame being drawn (also sets the decimal separator of FormatFixed).
void SetLang(Lang lang);
Lang CurrentLang();

// Languages in the order the panel lists them, the [General] Language value of each ("pt-BR", "en", "ru", "zh", "ja", "es", "pl", "de", "tr", "ko", "it")
// and the name of each in its own language.
Lang LangAt(int index);
const char* LangSetting(Lang lang);
const char* LangNativeName(Lang lang);

// Language of a [General] Language value (case-insensitive): the eleven values above; anything else Brazilian Portuguese.
Lang LangFromSetting(std::string_view setting);

// The language of the Windows user interface when it is one of the eleven, else English.
Lang SystemLang();

// One text of the table: the English key and its translations in Lang::Ru, Zh, Ja, Es, Pl, De, Tr, Ko, It order (columns a row leaves out are nullptr: English - rows are
// added by other work in parallel, and the last columns, Korean and Italian, may be missing).
struct TextRow {
    const char* en;
    const char* other[9];
};
std::span<const TextRow> TextRows();
// The translation of `row` in `lang` (the English text for Portuguese and English).
const char* RowText(const TextRow& row, Lang lang);

// The text for Russian, Chinese, Japanese, Spanish, Polish, German, Turkish, Korean and Italian: looked up by its English text; the English text itself when it
// has no row. nullptr stays nullptr.
const char* TrOther(const char* en);

inline const char* Tr(const char* ptBR, const char* en) {
    const Lang l = CurrentLang();
    return l == Lang::PtBR ? ptBR : (l == Lang::En ? en : TrOther(en));
}

} // namespace rr::ui
