#ifndef CODEREADER_COMMON_JSON_UTIL_H
#define CODEREADER_COMMON_JSON_UTIL_H

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace codereader::json {

inline void AppendUtf8Replacement(std::string& out) {
    out.push_back(static_cast<char>(0xEF));
    out.push_back(static_cast<char>(0xBF));
    out.push_back(static_cast<char>(0xBD));
}

inline void AppendHexEscape(std::string& out, uint8_t b) {
    static constexpr char kHex[] = "0123456789abcdef";
    out.append("\\u00");
    out.push_back(kHex[(b >> 4) & 0x0F]);
    out.push_back(kHex[b & 0x0F]);
}

// Escapes a string for JSON output and replaces any invalid UTF-8 sequences with U+FFFD
// so JSON.parse in ArkTS never fails on malformed file names or decoded fragments.
inline std::string EscapeJsonString(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    const size_t n = input.size();
    size_t i = 0;
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(input[i]);
        if (b0 < 0x80) {
            switch (b0) {
                case '"': out.append("\\\""); break;
                case '\\': out.append("\\\\"); break;
                case '\b': out.append("\\b"); break;
                case '\f': out.append("\\f"); break;
                case '\n': out.append("\\n"); break;
                case '\r': out.append("\\r"); break;
                case '\t': out.append("\\t"); break;
                default:
                    if (b0 < 0x20) {
                        AppendHexEscape(out, b0);
                    } else {
                        out.push_back(static_cast<char>(b0));
                    }
                    break;
            }
            ++i;
        } else if (b0 >= 0xC2 && b0 <= 0xDF && i + 1 < n &&
                   (static_cast<uint8_t>(input[i + 1]) & 0xC0) == 0x80) {
            out.append(input.data() + i, 2);
            i += 2;
        } else if (b0 >= 0xE0 && b0 <= 0xEF && i + 2 < n &&
                   (static_cast<uint8_t>(input[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(input[i + 2]) & 0xC0) == 0x80 &&
                   !(b0 == 0xE0 && static_cast<uint8_t>(input[i + 1]) < 0xA0) &&
                   !(b0 == 0xED && static_cast<uint8_t>(input[i + 1]) >= 0xA0)) {
            out.append(input.data() + i, 3);
            i += 3;
        } else if (b0 >= 0xF0 && b0 <= 0xF4 && i + 3 < n &&
                   (static_cast<uint8_t>(input[i + 1]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(input[i + 2]) & 0xC0) == 0x80 &&
                   (static_cast<uint8_t>(input[i + 3]) & 0xC0) == 0x80 &&
                   !(b0 == 0xF0 && static_cast<uint8_t>(input[i + 1]) < 0x90) &&
                   !(b0 == 0xF4 && static_cast<uint8_t>(input[i + 1]) >= 0x90)) {
            out.append(input.data() + i, 4);
            i += 4;
        } else {
            AppendUtf8Replacement(out);
            ++i;
        }
    }
    return out;
}

inline std::string QuoteJsonString(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 10);
    out.push_back('"');
    out.append(EscapeJsonString(input));
    out.push_back('"');
    return out;
}

namespace detail {

inline void AppendCodepointUtf8(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline bool ParseHex4(const std::string& s, size_t pos, uint16_t& val) {
    if (pos + 4 > s.size()) return false;
    uint16_t v = 0;
    for (size_t k = 0; k < 4; ++k) {
        int d = HexDigit(s[pos + k]);
        if (d < 0) return false;
        v = static_cast<uint16_t>((v << 4) | d);
    }
    val = v;
    return true;
}

inline bool ParseQuotedString(const std::string& s, size_t& i, std::string& out) {
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') {
            return true;
        }
        if (static_cast<unsigned char>(c) < 0x20) {
            return false;
        }
        if (c == '\\') {
            if (i >= s.size()) return false;
            char esc = s[i++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint16_t u1 = 0;
                    if (!ParseHex4(s, i, u1)) return false;
                    i += 4;
                    if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 6 <= s.size() &&
                        s[i] == '\\' && s[i + 1] == 'u') {
                        uint16_t u2 = 0;
                        if (ParseHex4(s, i + 2, u2) && u2 >= 0xDC00 && u2 <= 0xDFFF) {
                            i += 6;
                            uint32_t cp = 0x10000U + (((u1 - 0xD800U) << 10) | (u2 - 0xDC00U));
                            AppendCodepointUtf8(out, cp);
                            break;
                        }
                    }
                    AppendCodepointUtf8(out, u1);
                    break;
                }
                default:
                    return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

inline void SkipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) {
        ++i;
    }
}

} // namespace detail

// Parses a JSON array of strings (e.g., ["proj-1", "proj-2"]). Returns false on syntax error.
inline bool ParseJsonStringArray(const std::string& json_str, std::vector<std::string>& out) {
    out.clear();
    size_t i = 0;
    detail::SkipWs(json_str, i);
    if (i >= json_str.size() || json_str[i] != '[') {
        return false;
    }
    ++i;
    detail::SkipWs(json_str, i);
    if (i < json_str.size() && json_str[i] == ']') {
        ++i;
        detail::SkipWs(json_str, i);
        return i == json_str.size();
    }
    while (i < json_str.size()) {
        std::string item;
        if (!detail::ParseQuotedString(json_str, i, item)) {
            out.clear();
            return false;
        }
        out.push_back(std::move(item));
        detail::SkipWs(json_str, i);
        if (i >= json_str.size()) {
            out.clear();
            return false;
        }
        if (json_str[i] == ']') {
            ++i;
            detail::SkipWs(json_str, i);
            return i == json_str.size();
        }
        if (json_str[i] != ',') {
            out.clear();
            return false;
        }
        ++i;
        detail::SkipWs(json_str, i);
    }
    out.clear();
    return false;
}

} // namespace codereader::json

#endif // CODEREADER_COMMON_JSON_UTIL_H
