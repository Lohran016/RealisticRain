#pragma once
// Numbers as the panel shows them: in Portuguese (and Spanish, German, Turkish, Italian) a decimal comma and '.' between thousands, in English (and Korean) the reverse, in
// Space style (Russian, Polish) a decimal comma and a space between thousands (SetNumberStyle, set with the panel's
// language); hyphen as minus sign. Never allocates. The .cfg file keeps the '.'
// decimal point (config.cpp is not involved).

#include <cstddef>

namespace rr::ui {

enum class NumberStyle { Portuguese, English, Space };
void SetNumberStyle(NumberStyle style);

// Writes `v` with `decimals` digits after the decimal separator into out[n]; `thousands` groups the integer part.
// "-0,00" is written "0,00". Returns out.
const char* FormatFixed(char* out, std::size_t n, double v, int decimals, bool thousands = false);

// Digits after the point of a printf float format ("%.2f" -> 2, "%.0f" -> 0); 2 when it cannot be read.
int DecimalsOf(const char* printfFormat);

} // namespace rr::ui
