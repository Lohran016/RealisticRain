#include "ui/i18n.h"

// The panel's texts in Russian, Chinese (Simplified), Japanese, Spanish, Polish, German, Turkish, Korean and Italian, keyed by the English text of Tr(pt-BR, en).
// A translation keeps every placeholder of its English text ({} / %s / %d ... in the same count, order and type) and its
// "##id" suffix; tools/i18n_check.py checks both and that every English text of src/ui has a row.

namespace rr::ui {
namespace {
constexpr TextRow kRows[] = {
#include "ui/i18n_rows_1.inc"
#include "ui/i18n_rows_2.inc"
#include "ui/i18n_rows_3.inc"
#include "ui/i18n_rows_4.inc"
#include "ui/i18n_rows_5.inc"
#include "ui/i18n_rows_6.inc"
};
} // namespace

std::span<const TextRow> TextRows() { return kRows; }

} // namespace rr::ui
