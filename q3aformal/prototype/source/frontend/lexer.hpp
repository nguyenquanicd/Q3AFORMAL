#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace q3a::frontend {

inline bool is_shift_operator(std::string_view op) {
    return op == "<<" || op == ">>" || op == "<<<" || op == ">>>";
}

inline int binary_operator_precedence(std::string_view op) {
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "|") return 3;
    if (op == "^" || op == "~^" || op == "^~") return 4;
    if (op == "&") return 5;
    if (op == "==" || op == "!=" || op == "===" || op == "!==" ||
        op == "==?" || op == "!=?") return 6;
    if (op == "<" || op == "<=" || op == ">" || op == ">=" || op == "inside") return 7;
    if (is_shift_operator(op)) return 8;
    if (op == "+" || op == "-") return 9;
    if (op == "*" || op == "/" || op == "%") return 10;
    if (op == "**") return 11;
    return -1;
}


inline bool is_reduction_operator(std::string_view op) {
    return op == "&" || op == "|" || op == "^" || op == "~&" || op == "~|" || op == "~^" || op == "^~";
}

enum class TokenKind { Identifier, Number, String, MacroQuoted, Symbol, End };
enum class InputDiagnosticKind { Invalid, Unsupported };

struct SourceLocation {
    std::string file;
    std::size_t line = 1;
    std::size_t column = 1;
    std::size_t byte_offset = 0;
};

struct PortSyntax;

struct PackedCastType {
    std::string width_constant;
    std::optional<std::string> enum_type;
    bool is_signed = false;
    std::shared_ptr<const PortSyntax> aggregate_type{};
};

struct AssignmentPatternSyntax;

struct Token {
    TokenKind kind = TokenKind::End;
    std::string text;
    SourceLocation location;
    std::size_t leading_space = 0;
    std::shared_ptr<const PackedCastType> packed_cast = {};
    std::shared_ptr<const AssignmentPatternSyntax> assignment_pattern = {};
    // Number of tokens in a size cast's constant prefix, excluding the apostrophe.
    std::size_t size_cast_prefix = 0;
    bool implicit_net_disabled = false;
    bool property_declaration_scope = false;
};

class LexError : public std::runtime_error {
public:
    LexError(SourceLocation location, const std::string& message);
    const SourceLocation& location() const noexcept { return location_; }

private:
    SourceLocation location_;
};

std::vector<Token> tokenize(const std::string& source,
                            const std::string& source_name);
std::vector<Token> tokenize_macro_text(const std::string& source,
                                       const std::string& source_name);
const char* token_kind_name(TokenKind kind) noexcept;

} // namespace q3a::frontend
