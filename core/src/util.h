#pragma once
// Внутренние утилиты ядра (НЕ публичный API).
#include "grogar/types.h"
#include <random>
#include <string>

namespace grogar {
namespace detail {

// Криптостойкая случайность: std::random_device (на Linux — getrandom(2)).
inline Result<std::string> randomBytes(int n) {
    std::random_device rd;
    std::string out;
    out.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) out.push_back(static_cast<char>(rd() & 0xFFu));
    return out;
}

// bytes байт → hex-строка (2*bytes символов).
inline Result<std::string> randomHex(int bytes) {
    auto raw = randomBytes(bytes);
    if (!raw.ok()) return std::move(raw).error();
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(static_cast<std::size_t>(bytes) * 2);
    for (unsigned char c : raw.value()) { out.push_back(hex[c >> 4]); out.push_back(hex[c & 0xF]); }
    return out;
}

// Экранирование строки для плоских JSON-payload аудита (без nlohmann в коммите 2).
inline std::string jsonEscape(std::string_view s) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
        else if (c < 0x20) {
            out += "\\u00";
            out.push_back(hex[c >> 4]); out.push_back(hex[c & 0xF]);
        } else out.push_back(static_cast<char>(c));
    }
    return out;
}
inline std::string jsonStr(std::string_view s) { return "\"" + jsonEscape(s) + "\""; }

// Обрезка пробелов по краям (ASCII). Значения внутри строки не трогаются.
inline std::string trim(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && (s[b]==' '||s[b]=='\t'||s[b]=='\n'||s[b]=='\r')) ++b;
    while (e > b && (s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\n'||s[e-1]=='\r')) --e;
    return std::string(s.substr(b, e - b));
}

} // namespace detail
} // namespace grogar