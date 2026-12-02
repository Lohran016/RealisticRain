#pragma once
// Minimal, locale-independent INI reader/writer.
//  - "[Section]" headers, "Key=Value" pairs, ';' or '#' comments (full line or trailing after whitespace)
//  - section and key lookup is case-insensitive; insertion order is preserved for writing
//  - numbers are parsed with std::from_chars, so a user locale with ',' decimals never breaks the file

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace rr {

class IniDocument {
public:
    struct Entry {
        std::string key;
        std::string value;
        int line = 0;
    };
    struct Section {
        std::string name;
        std::vector<Entry> entries;
    };

    static IniDocument Parse(std::string_view text, std::vector<std::string>* warnings = nullptr);

    const std::string* Find(std::string_view section, std::string_view key) const;
    void Set(std::string_view section, std::string_view key, std::string_view value);
    const std::vector<Section>& Sections() const { return sections_; }
    std::string Serialize() const;

private:
    Section* FindSection(std::string_view name);
    const Section* FindSection(std::string_view name) const;
    std::vector<Section> sections_;
};

bool IEquals(std::string_view a, std::string_view b);
std::string_view Trim(std::string_view s);

std::optional<bool> ParseBoolValue(std::string_view text);
std::optional<double> ParseDoubleValue(std::string_view text);
std::optional<long long> ParseIntValue(std::string_view text);
std::string FormatFloatValue(double value, int maxDecimals = 4); // shortest form, '.' decimal separator

} // namespace rr
