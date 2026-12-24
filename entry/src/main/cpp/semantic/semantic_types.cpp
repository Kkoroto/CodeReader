#include "semantic/semantic_types.h"

#include <algorithm>
#include <sstream>

#include "common/json_util.h"
#include "common/project_scope.h"

namespace codereader::semantic {

const char* SymbolKindToString(SymbolKind kind) {
    switch (kind) {
        case SymbolKind::CLASS: return "CLASS";
        case SymbolKind::STRUCT: return "STRUCT";
        case SymbolKind::INTERFACE: return "INTERFACE";
        case SymbolKind::ENUM: return "ENUM";
        case SymbolKind::ENUM_MEMBER: return "ENUM_MEMBER";
        case SymbolKind::FUNCTION: return "FUNCTION";
        case SymbolKind::METHOD: return "METHOD";
        case SymbolKind::CONSTRUCTOR: return "CONSTRUCTOR";
        case SymbolKind::VARIABLE: return "VARIABLE";
        case SymbolKind::FIELD: return "FIELD";
        case SymbolKind::PROPERTY: return "PROPERTY";
        case SymbolKind::CONSTANT: return "CONSTANT";
        case SymbolKind::SIGNAL: return "SIGNAL";
        case SymbolKind::MODULE_OR_NAMESPACE: return "NAMESPACE";
        case SymbolKind::TRAIT: return "TRAIT";
        case SymbolKind::TYPE_ALIAS: return "TYPE_ALIAS";
        case SymbolKind::MACRO: return "MACRO";
        case SymbolKind::JSON_KEY: return "JSON_KEY";
    }
    return "CLASS";
}

const char* SemanticStatusToString(SemanticStatus status) {
    switch (status) {
        case SemanticStatus::OK_SINGLE_TARGET: return "OK_SINGLE_TARGET";
        case SemanticStatus::OK_MULTIPLE_CANDIDATES: return "OK_MULTIPLE_CANDIDATES";
        case SemanticStatus::OK_REFERENCES_LIST: return "OK_REFERENCES_LIST";
        case SemanticStatus::ALREADY_AT_DEFINITION: return "ALREADY_AT_DEFINITION";
        case SemanticStatus::NO_IMPLEMENTATION_FOUND: return "NO_IMPLEMENTATION_FOUND";
        case SemanticStatus::UNRESOLVED_DYNAMIC_TYPE: return "UNRESOLVED_DYNAMIC_TYPE";
        case SemanticStatus::EXTERNAL_DEPENDENCY_NO_SOURCE: return "EXTERNAL_DEPENDENCY_NO_SOURCE";
        case SemanticStatus::NOT_APPLICABLE_DATA_FORMAT: return "NOT_APPLICABLE_DATA_FORMAT";
        case SemanticStatus::NOT_A_SYMBOL_TOKEN: return "NOT_A_SYMBOL_TOKEN";
        case SemanticStatus::FILE_IN_LITE_OR_ERROR_MODE: return "FILE_IN_LITE_OR_ERROR_MODE";
        case SemanticStatus::INDEX_BUILDING_TRY_AGAIN: return "INDEX_BUILDING_TRY_AGAIN";
        case SemanticStatus::LANGUAGE_PENDING_MILESTONE: return "LANGUAGE_PENDING_MILESTONE";
        case SemanticStatus::MISSING_COMPILE_CONTEXT: return "MISSING_COMPILE_CONTEXT";
    }
    return "NOT_A_SYMBOL_TOKEN";
}

std::string SemanticNavResponse::ToJson() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"status\":" << json::QuoteJsonString(SemanticStatusToString(status))
        << ",\"symbolName\":" << json::QuoteJsonString(symbol_name)
        << ",\"userHintMessage\":" << json::QuoteJsonString(user_hint_message)
        << ",\"locations\":[";
    for (size_t i = 0; i < locations.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& loc = locations[i];
        oss << "{\"relPath\":" << json::QuoteJsonString(loc.rel_path)
            << ",\"line\":" << loc.line
            << ",\"startCol\":" << loc.start_col
            << ",\"endCol\":" << loc.end_col
            << ",\"kind\":" << json::QuoteJsonString(SymbolKindToString(loc.kind))
            << ",\"containerName\":" << json::QuoteJsonString(loc.container_name)
            << ",\"displayLabel\":" << json::QuoteJsonString(loc.display_label)
            << "}";
    }
    oss << "]}";
    return oss.str();
}

LanguageId DetectLanguageId(const std::string& file_name_or_rel_path) {
    size_t slash = file_name_or_rel_path.find_last_of("/\\");
    std::string base = (slash == std::string::npos)
                           ? file_name_or_rel_path
                           : file_name_or_rel_path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot == std::string::npos) return LanguageId::UNKNOWN;
    std::string ext = common::FoldAsciiLower(base.substr(dot));

    if (ext == ".gd") return LanguageId::GDSCRIPT;
    if (ext == ".cs") return LanguageId::CSHARP;
    if (ext == ".json") return LanguageId::JSON;
    if (ext == ".json5") return LanguageId::JSON5;
    if (ext == ".cpp" || ext == ".cc" || ext == ".cxx" || ext == ".hpp" || ext == ".hh" || ext == ".hxx") {
        return LanguageId::CPP;
    }
    if (ext == ".c" || ext == ".h") return LanguageId::C_LANG;
    if (ext == ".py" || ext == ".pyw" || ext == ".pyi") return LanguageId::PYTHON;
    if (ext == ".java") return LanguageId::JAVA;
    if (ext == ".rs") return LanguageId::RUST;
    if (ext == ".js" || ext == ".jsx" || ext == ".mjs" || ext == ".cjs") return LanguageId::JAVASCRIPT;
    if (ext == ".ts" || ext == ".tsx" || ext == ".mts" || ext == ".cts") return LanguageId::TYPESCRIPT;
    return LanguageId::UNKNOWN;
}

LineIndexTable LineIndexTable::Build(const std::string& utf8) {
    LineIndexTable t;
    uint32_t ls = 0;
    const uint32_t n = static_cast<uint32_t>(utf8.size());
    for (uint32_t i = 0; i < n; ++i) {
        if (utf8[i] == '\n') {
            t.line_starts.push_back(ls);
            t.line_lengths.push_back(i - ls);
            ls = i + 1;
        }
    }
    t.line_starts.push_back(ls);
    t.line_lengths.push_back(n - ls);
    return t;
}

uint32_t LineIndexTable::CharColToByteOffset(
    const std::string& utf8,
    uint32_t line_1based,
    uint32_t char_col_0based) const {
    if (line_1based == 0 || line_1based > line_starts.size()) {
        return UINT32_MAX;
    }
    uint32_t ls = line_starts[line_1based - 1];
    uint32_t le = ls + line_lengths[line_1based - 1];
    uint32_t limit = std::min<uint32_t>(le, static_cast<uint32_t>(utf8.size()));
    uint32_t pos = ls;
    uint32_t col = 0;
    while (pos < limit && col < char_col_0based) {
        uint8_t b = static_cast<uint8_t>(utf8[pos]);
        uint32_t adv = 1;
        if ((b & 0x80) == 0) adv = 1;
        else if ((b & 0xE0) == 0xC0) adv = 2;
        else if ((b & 0xF0) == 0xE0) adv = 3;
        else if ((b & 0xF8) == 0xF0) adv = 4;
        pos = std::min<uint32_t>(limit, pos + adv);
        col++;
    }
    return pos;
}

uint32_t LineIndexTable::ByteOffsetToCharCol(
    const std::string& utf8,
    uint32_t line_0based,
    uint32_t abs_byte) const {
    if (line_0based >= line_starts.size()) return 0;
    uint32_t ls = line_starts[line_0based];
    if (abs_byte <= ls) return 0;
    uint32_t limit = std::min<uint32_t>(abs_byte, static_cast<uint32_t>(utf8.size()));
    uint32_t col = 0;
    for (uint32_t i = ls; i < limit; ++i) {
        if ((static_cast<uint8_t>(utf8[i]) & 0xC0) != 0x80) {
            col++;
        }
    }
    return col;
}

std::string LineIndexTable::GetLineSnippet(
    const std::string& utf8,
    uint32_t line_1based,
    size_t max_chars) const {
    if (line_1based == 0 || line_1based > line_starts.size()) return "";
    uint32_t ls = line_starts[line_1based - 1];
    uint32_t ll = line_lengths[line_1based - 1];
    if (ls >= utf8.size()) return "";
    std::string raw = utf8.substr(ls, std::min<uint32_t>(ll, static_cast<uint32_t>(utf8.size() - ls)));
    size_t trim_l = 0;
    while (trim_l < raw.size() && (raw[trim_l] == ' ' || raw[trim_l] == '\t')) {
        trim_l++;
    }
    raw = raw.substr(trim_l);
    size_t b = 0;
    size_t chars = 0;
    while (b < raw.size() && chars < max_chars) {
        uint8_t c = static_cast<uint8_t>(raw[b]);
        size_t adv = 1;
        if ((c & 0x80) == 0) adv = 1;
        else if ((c & 0xE0) == 0xC0) adv = 2;
        else if ((c & 0xF0) == 0xE0) adv = 3;
        else if ((c & 0xF8) == 0xF0) adv = 4;
        if (b + adv > raw.size()) break;
        b += adv;
        chars++;
    }
    if (b < raw.size()) {
        return raw.substr(0, b) + "...";
    }
    return raw;
}

} // namespace codereader::semantic
