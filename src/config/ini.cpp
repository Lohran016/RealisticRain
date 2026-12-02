#include "config/ini.h"

#include <cctype>
#include <charconv>
#include <cmath>
#include <format>

namespace rr {

bool IEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

std::string_view Trim(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

IniDocument IniDocument::Parse(std::string_view text, std::vector<std::string>* warnings) {
    IniDocument doc;
    doc.sections_.push_back({"", {}}); // entries before the first header
    size_t current = 0;
    int lineNo = 0;
    size_t pos = 0;
    // Skip a UTF-8 BOM written by some editors.
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        pos = 3;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNo;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') {
            if (end == text.size()) break;
            continue;
        }
        if (line.front() == '[') {
            const size_t close = line.find(']');
            if (close == std::string_view::npos) {
                if (warnings) warnings->push_back(std::format("line {}: unterminated section header", lineNo));
            } else {
                // A re-opened section keeps appending to its first occurrence.
                const std::string name(Trim(line.substr(1, close - 1)));
                if (const Section* existing = doc.FindSection(name)) {
                    current = static_cast<size_t>(existing - doc.sections_.data());
                } else {
                    doc.sections_.push_back({name, {}});
                    current = doc.sections_.size() - 1;
                }
            }
        } else {
            const size_t eq = line.find('=');
            if (eq == std::string_view::npos) {
                if (warnings) warnings->push_back(std::format("line {}: expected Key=Value", lineNo));
            } else {
                std::string_view key = Trim(line.substr(0, eq));
                std::string_view value = Trim(line.substr(eq + 1));
                // Trailing comment: " ;" or " #" after the value.
                for (size_t i = 1; i < value.size(); ++i) {
                    if ((value[i] == ';' || value[i] == '#') && std::isspace(static_cast<unsigned char>(value[i - 1]))) {
                        value = Trim(value.substr(0, i));
                        break;
                    }
                }
                if (value.size() >= 2 && value.front() == '"' && value.back() == '"') value = value.substr(1, value.size() - 2);
                Section& sec = doc.sections_[current];
                bool replaced = false;
                for (auto& e : sec.entries) {
                    if (IEquals(e.key, key)) {
                        if (warnings) warnings->push_back(std::format("line {}: duplicate key '{}' (last one wins)", lineNo, key));
                        e.value = std::string(value);
                        e.line = lineNo;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) sec.entries.push_back({std::string(key), std::string(value), lineNo});
            }
        }
        if (end == text.size()) break;
    }
    return doc;
}

IniDocument::Section* IniDocument::FindSection(std::string_view name) {
    for (auto& s : sections_)
        if (IEquals(s.name, name)) return &s;
    return nullptr;
}

const IniDocument::Section* IniDocument::FindSection(std::string_view name) const {
    for (const auto& s : sections_)
        if (IEquals(s.name, name)) return &s;
    return nullptr;
}

const std::string* IniDocument::Find(std::string_view section, std::string_view key) const {
    const Section* sec = FindSection(section);
    if (!sec) return nullptr;
    for (const auto& e : sec->entries)
        if (IEquals(e.key, key)) return &e.value;
    return nullptr;
}

void IniDocument::Set(std::string_view section, std::string_view key, std::string_view value) {
    Section* sec = FindSection(section);
    if (!sec) {
        sections_.push_back({std::string(section), {}});
        sec = &sections_.back();
    }
    for (auto& e : sec->entries) {
        if (IEquals(e.key, key)) {
            e.value = std::string(value);
            return;
        }
    }
    sec->entries.push_back({std::string(key), std::string(value), 0});
}

std::string IniDocument::Serialize() const {
    std::string out;
    for (const auto& s : sections_) {
        if (s.name.empty() && s.entries.empty()) continue;
        if (!s.name.empty()) out += std::format("[{}]\n", s.name);
        for (const auto& e : s.entries) out += std::format("{}={}\n", e.key, e.value);
        out += "\n";
    }
    return out;
}

std::optional<bool> ParseBoolValue(std::string_view text) {
    text = Trim(text);
    if (IEquals(text, "true") || IEquals(text, "1") || IEquals(text, "yes") || IEquals(text, "on")) return true;
    if (IEquals(text, "false") || IEquals(text, "0") || IEquals(text, "no") || IEquals(text, "off")) return false;
    return std::nullopt;
}

std::optional<double> ParseDoubleValue(std::string_view text) {
    text = Trim(text);
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    std::string normalized(text);
    // Accept a single ',' as decimal separator (users editing the file in pt-BR), but never thousands separators.
    if (normalized.find('.') == std::string::npos) {
        const size_t comma = normalized.find(',');
        if (comma != std::string::npos && normalized.find(',', comma + 1) == std::string::npos) normalized[comma] = '.';
    }
    double value = 0.0;
    const char* b = normalized.data();
    const char* e = b + normalized.size();
    auto [ptr, ec] = std::from_chars(b, e, value);
    if (ec != std::errc() || ptr != e || !std::isfinite(value)) return std::nullopt;
    return value;
}

std::optional<long long> ParseIntValue(std::string_view text) {
    text = Trim(text);
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    long long value = 0;
    auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc() || ptr != text.data() + text.size()) return std::nullopt;
    return value;
}

std::string FormatFloatValue(double value, int maxDecimals) {
    std::string s = std::format("{:.{}f}", value, maxDecimals);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

} // namespace rr
