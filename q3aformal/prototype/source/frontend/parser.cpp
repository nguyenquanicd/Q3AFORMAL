#include "parser.hpp"
#include "packed_select.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <iterator>
#include <limits>
#include <optional>
#include <set>
#include <string_view>
#include <type_traits>
#include <utility>

namespace q3a::frontend {
namespace {

std::string packed_string_literal(const Token& token) {
    constexpr std::size_t max_bytes = 512;
    constexpr char hex[] = "0123456789abcdef";
    const auto text = std::string_view(token.text).substr(1, token.text.size() - 2);
    std::string digits;
    const auto digit_value = [](char ch) -> unsigned {
        if (ch >= '0' && ch <= '9') return static_cast<unsigned>(ch - '0');
        if (ch >= 'a' && ch <= 'f') return static_cast<unsigned>(ch - 'a' + 10);
        if (ch >= 'A' && ch <= 'F') return static_cast<unsigned>(ch - 'A' + 10);
        return 16;
    };
    for (std::size_t index = 0; index < text.size(); ++index) {
        auto byte = static_cast<unsigned char>(text[index]);
        if (byte == '\\') {
            const auto escape = text.at(++index);
            switch (escape) {
                case 'n': byte = '\n'; break;
                case 't': byte = '\t'; break;
                case 'v': byte = '\v'; break;
                case 'f': byte = '\f'; break;
                case 'a': byte = '\a'; break;
                case '\\': byte = '\\'; break;
                case '"': byte = '"'; break;
                case '\r':
                    if (index + 1 < text.size() && text[index + 1] == '\n') ++index;
                    continue;
                case '\n': continue;
                default: {
                    const bool hexadecimal = escape == 'x';
                    const unsigned radix = hexadecimal ? 16 : 8;
                    unsigned value = hexadecimal ? 0 : digit_value(escape);
                    unsigned count = hexadecimal ? 0 : 1;
                    for (const unsigned limit = hexadecimal ? 2 : 3;
                         count < limit && index + 1 < text.size(); ++count) {
                        const auto next = digit_value(text[index + 1]);
                        if (next >= radix) break;
                        value = value * radix + next;
                        ++index;
                    }
                    if (!count || (!hexadecimal && digit_value(escape) >= radix) || value > 255) {
                        throw ParseError(token.location, "invalid escape in packed string literal");
                    }
                    byte = static_cast<unsigned char>(value);
                    break;
                }
            }
        } else if (byte < 32 || byte > 126) {
            throw ParseError(token.location, "packed string literal requires printable ASCII or escaped bytes");
        }
        if (digits.size() == max_bytes * 2) {
            throw ParseError(token.location, "packed string literal exceeds 512 bytes", InputDiagnosticKind::Unsupported);
        }
        digits.push_back(hex[byte >> 4]);
        digits.push_back(hex[byte & 15]);
    }
    if (digits.empty()) digits = "00";
    return std::to_string(digits.size() * 4) + "'h" + digits;
}

class Parser {
public:
    Parser(std::vector<Token> tokens, SyntaxProfile profile, PackageTypeContext* packages)
        : tokens_(std::move(tokens)), profile_(profile), external_packages_(packages) {
        if (tokens_.empty() || tokens_.back().kind != TokenKind::End) {
            tokens_.push_back(Token{TokenKind::End, {}, {"<input>", 1, 1, 0}});
        }
        source_end_ = tokens_.size() - 1;
        if (external_packages_) {
            std::vector<PackageTypeContext::const_iterator> ordered_packages;
            for (auto it = external_packages_->cbegin(); it != external_packages_->cend(); ++it) {
                ordered_packages.push_back(it);
            }
            std::sort(ordered_packages.begin(), ordered_packages.end(), [](auto left, auto right) {
                return left->second.declaration_order < right->second.declaration_order;
            });
            for (auto it : ordered_packages) {
                const auto& [package, definition] = *it;
                package_names_.insert(package);
                for (const auto& [name, type] : definition.types) {
                    PackedType packed{type.scalar, type.is_signed, restore_bounds(type.bounds), type.enum_type};
                    packed.fields = restore_fields(type.fields);
                    packed.additional_ranges = restore_ranges(type.additional_bounds);
                    package_types_.emplace(package + "::" + name, std::move(packed));
                }
                for (const auto& item : definition.constants) {
                    auto declaration = item.declaration;
                    declaration.packed_range = restore_bounds(item.bounds);
                    declaration.packed_fields = restore_fields(item.fields);
                    declaration.additional_packed_ranges = restore_ranges(item.additional_bounds);
                    declaration.unpacked_range = restore_bounds(item.unpacked_bounds);
                    if (item.initializer) declaration.initializer = append_tokens(*item.initializer);
                    add_package_constant(std::move(declaration));
                }
            }
            for (auto it : ordered_packages) {
                restore_package_members(it->first, it->second.member_tokens);
            }
        }
    }

    SyntaxUnit run(bool allow_empty) {
        while (!at_end()) {
            const auto first = index_;
            try {
                parse_source_item();
            } catch (const ParseError& error) {
                collect(error);
                reset_item_context();
                current_module_active_ = false;
                active_package_.clear();
                index_ = std::max(index_, first + 1);
                while (!at_end() && !at("module") && !at("checker") && !at("package")) advance();
            }
        }
        if (!diagnostics_.empty()) throw ParseError(std::move(diagnostics_));
        if (index_ != source_end_) {
            fail(current(), "unexpected tokens after the end-of-source marker");
        }
        if (!dpi_stub_names_.empty()) {
            for (std::size_t index = 0; index < source_end_; ++index) {
                const auto& token = tokens_[index];
                if (token.kind == TokenKind::Identifier && dpi_stub_names_.count(token.text) &&
                    !dpi_stub_name_tokens_.count(index)) {
                    fail(token, "simulation-only DPI-C stub cannot be referenced by RTL or assertions",
                         InputDiagnosticKind::Unsupported);
                }
            }
        }
        if (!allow_empty && !declared_package_ && modules_.empty() && binds_.empty() && standalone_declarations_.empty() &&
            standalone_checks_.empty()) {
            fail(current(), "source file contains no module declaration");
        }
        return SyntaxUnit{std::move(tokens_), std::move(modules_), std::move(binds_),
            std::move(standalone_declarations_), std::move(standalone_checks_),
            std::move(hierarchical_operands_)};
    }

private:
    void parse_source_item() {
        if (at("module")) parse_module();
        else if (at("checker") && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) parse_module(true);
        else if (at("typedef")) parse_typedef();
        else if (at("package")) parse_package();
        else if (at("import")) parse_type_import();
        else if (at("bind")) binds_.push_back(parse_bind());
        else if (at("property")) parse_property_declaration();
        else if (at("sequence")) reject_sequence_declaration();
        else if (property_check_at()) parse_property_check();
        else if (labeled_property_check()) {
            const auto label = advance();
            expect(":");
            parse_property_check(label);
        } else if (at("interface") || at("class") || at("program") || at("checker") ||
                   at("primitive") || at("config")) {
            reject_declaration();
        } else fail(current(), "expected a module, package, typedef, bind or property");
    }

    void collect(const ParseError& error) {
        const auto& diagnostics = error.diagnostics();
        const auto available = max_parse_diagnostics - diagnostics_.size();
        diagnostics_.insert(diagnostics_.end(), diagnostics.begin(),
                            diagnostics.begin() + std::min(available, diagnostics.size()));
        if (diagnostics_.size() == max_parse_diagnostics) {
            index_ = source_end_;
        }
    }

    void reset_item_context() {
        in_sva_ = in_disable_condition_ = allow_case_equality_ = in_constant_expression_ = in_width_index_ = false;
        in_let_declaration_ = allow_runtime_assignment_pattern_ = inout_driver_expression_ = false;
        parsing_task_ = false;
        sva_formals_in_scope_ = nullptr;
        deferred_case_default_ = nullptr;
        active_subprogram_types_ = nullptr;
        active_size_cast_prefix_.reset();
        initializer_order_.reset();
        function_result_.reset();
        case_pattern_.clear();
        generate_depth_ = procedural_loop_depth_ = sva_conditional_depth_ = 0;
        runtime_assignment_pattern_depth_ = packed_struct_depth_ = 0;
        procedural_let_parse_scopes_.clear();
        generate_scopes_.clear();
        active_local_types_.clear();
    }

    void recover_module_item(std::size_t first, const std::string& end_keyword) {
        // Restart the scan at the item boundary so semicolons in a procedural
        // block or a for header cannot be mistaken for module item separators.
        const auto failed = index_;
        static const std::map<std::string, std::string> item_ends = {
            {"function", "endfunction"}, {"task", "endtask"}, {"property", "endproperty"},
            {"sequence", "endsequence"}, {"generate", "endgenerate"},
            {"clocking", "endclocking"}, {"covergroup", "endgroup"}
        };
        auto keyword = first;
        while (tokens_[keyword].text == "(*" && keyword < failed) {
            ++keyword;
            while (keyword < failed && tokens_[keyword].text != "*)") ++keyword;
            if (keyword < failed) ++keyword;
        }
        const bool qualified_clocking = keyword + 1 < source_end_ && (tokens_[keyword].text == "default" ||
            tokens_[keyword].text == "global") && tokens_[keyword + 1].text == "clocking";
        const bool clocking_reference = qualified_clocking && keyword + 3 < source_end_ &&
            tokens_[keyword].text == "default" &&
            tokens_[keyword + 2].kind == TokenKind::Identifier && tokens_[keyword + 3].text == ";";
        if (qualified_clocking && !clocking_reference) ++keyword;
        const auto terminator = item_ends.find(tokens_[keyword].text);
        std::size_t blocks = 0;
        std::size_t parentheses = 0;
        for (index_ = first; !at_end(); ++index_) {
            if (index_ != first && (at(end_keyword) || at("module") || at("package"))) return;
            if (index_ > first && index_ >= failed && !blocks && terminator == item_ends.end() &&
                (at("always") || at("always_ff") || at("always_comb") || at("always_latch") ||
                 at("assign") || at("generate"))) return;
            if (at("begin") || at("case") || at("casez") || at("casex") || at("fork")) ++blocks;
            if ((at("end") || at("endcase") || at("join") || at("join_any") || at("join_none")) && blocks) {
                --blocks;
                if (!blocks && !parentheses && index_ >= failed && terminator == item_ends.end()) {
                    ++index_;
                    if (accept(":") && current().kind == TokenKind::Identifier) advance();
                    if (!at("else")) return;
                }
            }
            if (at("(")) ++parentheses;
            if (at(")") && parentheses) --parentheses;
            if (index_ >= failed && terminator != item_ends.end() && at(terminator->second)) {
                ++index_;
                if (accept(":") && current().kind == TokenKind::Identifier) advance();
                return;
            }
            if (index_ >= failed && !blocks && !parentheses && terminator == item_ends.end() && at(";")) {
                ++index_;
                if (!at("else")) return;
            }
        }
    }

    const Token& current() const { return tokens_[index_]; }
    std::size_t token_order(const Token& token) const {
        return static_cast<std::size_t>(&token - tokens_.data());
    }
    const Token& look(std::size_t amount = 1) const {
        const auto target = std::min(index_ + amount, source_end_);
        return tokens_[target];
    }
    bool at_end() const { return current().kind == TokenKind::End; }
    bool at(const std::string& text) const { return current().text == text; }
    bool property_check_at(std::size_t offset = 0) const {
        const auto& keyword = look(offset).text;
        return keyword == "assert" || keyword == "assume" || keyword == "cover" || keyword == "restrict";
    }
    bool labeled_property_check() const {
        return current().kind == TokenKind::Identifier && look().text == ":" && property_check_at(2);
    }
    bool accept(const std::string& text) {
        if (!at(text)) {
            return false;
        }
        ++index_;
        return true;
    }
    const Token& advance() {
        const auto& token = current();
        if (!at_end()) {
            ++index_;
        }
        return token;
    }
    const Token& expect(const std::string& text) {
        if (!at(text)) {
            fail(current(), "expected '" + text + "', found " + describe(current()));
        }
        return advance();
    }
    const Token& expect_identifier(const std::string& context) {
        if (current().kind != TokenKind::Identifier ||
            current().text.empty() || current().text.front() == '$') {
            fail(current(), "expected identifier for " + context + ", found " +
                             describe(current()));
        }
        return advance();
    }
    static std::string describe(const Token& token) {
        if (token.kind == TokenKind::End) {
            return "end of file";
        }
        return "'" + token.text + "'";
    }
    [[noreturn]] static void fail(const Token& token,
                                  const std::string& message,
                                  InputDiagnosticKind kind = InputDiagnosticKind::Invalid) {
        throw ParseError(token.location, message, kind);
    }

    [[noreturn]] void reject_sequence_declaration() const {
        fail(current(), "named sequence declarations are outside the supported SVA profile",
             InputDiagnosticKind::Unsupported);
    }

    struct PackedType {
        ScalarType scalar;
        bool is_signed;
        std::optional<PackedRangeSyntax> range;
        std::optional<std::string> enum_type = std::nullopt;
        std::vector<PackedFieldSyntax> fields{};
        std::vector<PackedRangeSyntax> additional_ranges{};
    };

    struct GenerateValue {
        PackedType type;
        std::vector<PackedRangeSyntax> unpacked;
    };

    using AssertionClock = AssertionClockSyntax;

    struct AssertionDefaults {
        std::map<std::string, AssertionClock> clocks;
        std::optional<Token> default_clocking;
        std::optional<AssertionClock> event;
        std::optional<ExpressionSpan> disable;
        std::optional<std::size_t> disable_token;
    };

    struct GenerateScope {
        AssertionDefaults assertions;
        std::map<std::string, PackedType> types;
        std::map<std::string, GenerateValue> values;
        std::vector<ParameterSyntax> constants;
        std::map<std::string, std::size_t> pending_dpi_exports;
        std::size_t first_token = 0;
    };

    const PackedType* find_packed_type(const std::string& name, std::size_t* owner_depth = nullptr) const {
        if (owner_depth) *owner_depth = 0;
        if (name.find("::") != std::string::npos || !active_package_.empty()) {
            const auto key = name.find("::") != std::string::npos ? name : active_package_ + "::" + name;
            const auto type = package_types_.find(key);
            return type == package_types_.end() ? nullptr : &type->second;
        }
        for (auto depth = generate_scopes_.size(); depth > 0; --depth) {
            const auto& types = generate_scopes_[depth - 1].types;
            const auto type = types.find(name);
            if (type == types.end()) continue;
            if (owner_depth) *owner_depth = depth;
            return &type->second;
        }
        const auto local = packed_types_.find(name);
        if (local != packed_types_.end()) return &local->second;
        const auto unit = unit_packed_types_.find(name);
        return unit == unit_packed_types_.end() ? nullptr : &unit->second;
    }

    std::string packed_type_name() const {
        if (current().kind == TokenKind::Identifier && look().text == "::" &&
            look(2).kind == TokenKind::Identifier) {
            return current().text + "::" + look(2).text;
        }
        return current().text;
    }

    bool packed_union_enabled() const {
        return profile_ == SyntaxProfile::ExpandedReleased ||
            profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment;
    }

    bool packed_type_at() const {
        return at("logic") || at("bit") || at("enum") || at("struct") ||
            (packed_union_enabled() && at("union")) || find_packed_type(packed_type_name());
    }

    bool integer_signal_at() const {
        return (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                profile_ == SyntaxProfile::FourStateDevelopment) && (at("int") || at("integer"));
    }

    PackedType parse_enum_type() {
        const auto type_id = (!generate_scopes_.empty() ? std::string(generate_enum_prefix) + current_module_.name :
            active_package_.empty() ? "module:" + current_module_.name : "package:" + active_package_) +
            "@" + std::to_string(index_);
        const auto keyword = expect("enum");
        if (!current_module_active_ && active_package_.empty()) {
            fail(keyword, "enum requires a module or package declaration in this profile",
                 InputDiagnosticKind::Unsupported);
        }
        PackedType type{ScalarType::Integer, true, std::nullopt, type_id};
        if (accept("int") || accept("integer")) {
            if (!accept("signed") && accept("unsigned")) type.is_signed = false;
        } else if (at("logic") || at("bit")) {
            type = parse_packed_type();
            if (!type.additional_ranges.empty()) fail(keyword, "enum base requires one packed dimension");
            type.enum_type = type_id;
        } else if (!at("{")) {
            fail(current(), "enum base must be int, integer, logic, or bit in this profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect("{");
        std::optional<std::string> predecessor;
        do {
            const auto& name = expect_identifier("enumerator name");
            std::optional<ExpressionSpan> value;
            if (accept("=")) value = parse_constant_initializer_span(token_order(name));
            const auto spelling = active_package_.empty() ? name.text : active_package_ + "::" + name.text;
            ParameterSyntax declaration{spelling, name.location, type.scalar, type.is_signed, value, true,
                type.range, EnumMemberSyntax{type_id, predecessor}, token_order(name)};
            if (!generate_scopes_.empty()) {
                generate_scopes_.back().constants.push_back(std::move(declaration));
            } else if (active_package_.empty()) {
                current_module_.localparams.push_back(std::move(declaration));
            } else {
                if (value) qualify_package_references(*value);
                add_package_constant(std::move(declaration));
            }
            predecessor = spelling;
        } while (accept(","));
        expect("}");
        return type;
    }

    void qualify_package_references(ExpressionSpan span) {
        for (auto i = span.first_token; i < span.after_last_token; ++i) {
            if (tokens_[i].kind != TokenKind::Identifier || tokens_[i].text == "$clog2" ||
                is_fixed_array_query(tokens_[i].text)) continue;
            if (tokens_[i].packed_cast) {
                auto cursor = i;
                read_scoped_name(tokens_, cursor, span.after_last_token);
                i = cursor - 1;
                continue;
            }
            if (tokens_[i].text.compare(0, type_width_prefix.size(), type_width_prefix) == 0) {
                auto cursor = i;
                read_scoped_name(tokens_, cursor, span.after_last_token);
                i = cursor - 1;
                continue;
            }
            if (i > span.first_token && tokens_[i - 1].text == ".") continue;
            if (i + 2 < span.after_last_token && tokens_[i + 1].text == "::") {
                // The operand parser has already checked the qualified declaration.
                i += 2;
                continue;
            }
            auto qualified = tokens_[i].text;
            if (qualified.find("::") == std::string::npos) qualified = active_package_ + "::" + qualified;
            if (!package_constant_index_.count(qualified)) {
                fail(tokens_[i], "package constant expression references unresolved member '" + qualified + "'");
            }
            tokens_[i].text = std::move(qualified);
        }
    }

    void add_package_constant(ParameterSyntax declaration) {
        if (package_types_.count(declaration.name) || package_functions_.count(declaration.name) ||
            package_constant_index_.count(declaration.name)) {
            throw ParseError(declaration.location, "duplicate package member '" + declaration.name + "'");
        }
        package_constant_index_.emplace(declaration.name, package_constants_.size());
        declaration.token_order = 0;
        package_constants_.push_back(std::move(declaration));
    }

    ExpressionSpan append_tokens(const std::vector<Token>& tokens) {
        const auto begin = tokens_.size();
        tokens_.insert(tokens_.end(), tokens.begin(), tokens.end());
        return {begin, tokens_.size()};
    }

    std::optional<PackedRangeSyntax> restore_bounds(const std::optional<PackagePackedBounds>& bounds) {
        if (!bounds) return std::nullopt;
        return PackedRangeSyntax{append_tokens(bounds->left), append_tokens(bounds->right), bounds->signed_element};
    }

    std::optional<PackagePackedBounds> export_bounds(const std::optional<PackedRangeSyntax>& range) const {
        if (!range) return std::nullopt;
        const auto copy = [&](ExpressionSpan span) {
            return std::vector<Token>(tokens_.begin() + span.first_token, tokens_.begin() + span.after_last_token);
        };
        return PackagePackedBounds{copy(range->left), copy(range->right), range->signed_element};
    }

    std::vector<PackedRangeSyntax> restore_ranges(const std::vector<PackagePackedBounds>& bounds) {
        std::vector<PackedRangeSyntax> ranges;
        for (const auto& dimension : bounds) ranges.push_back(*restore_bounds(dimension));
        return ranges;
    }

    std::vector<PackagePackedBounds> export_ranges(const std::vector<PackedRangeSyntax>& ranges) const {
        std::vector<PackagePackedBounds> bounds;
        for (const auto& dimension : ranges) bounds.push_back(*export_bounds(dimension));
        return bounds;
    }

    std::vector<PackedFieldSyntax> restore_fields(const std::vector<PackagePackedField>& fields) {
        std::vector<PackedFieldSyntax> restored;
        restored.reserve(fields.size());
        for (const auto& field : fields) {
            restored.push_back({field.name, field.location, field.is_signed,
                restore_bounds(field.bounds), restore_fields(field.fields), restore_ranges(field.additional_bounds),
                field.enum_type, field.type});
        }
        return restored;
    }

    std::vector<PackagePackedField> export_fields(const std::vector<PackedFieldSyntax>& fields) const {
        std::vector<PackagePackedField> exported;
        exported.reserve(fields.size());
        for (const auto& field : fields) {
            exported.push_back({field.name, field.location, field.is_signed,
                export_bounds(field.packed_range), export_fields(field.fields), export_ranges(field.additional_packed_ranges),
                field.enum_type, field.type});
        }
        return exported;
    }

    static std::size_t packed_field_count(const std::vector<PackedFieldSyntax>& fields, std::size_t depth) {
        if (depth > 32) return 1025;
        auto count = fields.size();
        for (const auto& field : fields) {
            if (!field.fields.empty()) count += packed_field_count(field.fields, depth + 1);
        }
        return count;
    }

    static bool has_enum_fields(const std::vector<PackedFieldSyntax>& fields) {
        return std::any_of(fields.begin(), fields.end(), [](const auto& field) {
            return field.enum_type || has_enum_fields(field.fields);
        });
    }

    PackedType parse_packed_aggregate_type() {
        const auto keyword = advance();
        const bool overlay = keyword.text == "union";
        const auto description = "packed " + keyword.text;
        if (!accept("packed")) {
            fail(keyword, "this profile requires a " + description,
                 InputDiagnosticKind::Unsupported);
        }
        if (overlay && at("tagged"))
            fail(current(), "tagged packed unions are outside the supported profile", InputDiagnosticKind::Unsupported);
        if (++packed_struct_depth_ > 32) {
            fail(keyword, description + " nesting exceeds the profile limit of 32",
                 InputDiagnosticKind::Unsupported);
        }
        const bool is_signed = accept("signed");
        if (!is_signed) accept("unsigned");
        expect("{");
        PackedType type{ScalarType::Logic, is_signed, std::nullopt};
        std::set<std::string> names;
        std::size_t field_count = 0;
        while (!at("}")) {
            const auto field_type = parse_packed_type();
            if (profile_ == SyntaxProfile::FourStateDevelopment && field_type.scalar == ScalarType::Bit) {
                fail(current(), "packed struct fields require a supported packed type",
                     InputDiagnosticKind::Unsupported);
            }
            if (!current_module_active_ && active_package_.empty()) check_external_type_bounds(field_type);
            do {
                const auto& name = expect_identifier(description + " field");
                if (!names.insert(name.text).second) {
                    fail(name, "duplicate " + description + " field '" + name.text + "'");
                }
                field_count += 1 + packed_field_count(field_type.fields, 2);
                if (field_count > 1024) {
                    fail(name, description + " exceeds the field count or nesting limit",
                         InputDiagnosticKind::Unsupported);
                }
                type.fields.push_back({name.text, name.location, field_type.is_signed,
                    field_type.range, field_type.fields, field_type.additional_ranges,
                    field_type.enum_type, field_type.scalar, overlay});
            } while (accept(","));
            expect(";");
        }
        if (type.fields.empty()) fail(current(), description + " requires at least one field");
        expect("}");
        --packed_struct_depth_;
        return type;
    }

    [[noreturn]] void reject_declaration() const {
        fail(current(), "'" + current().text + "' declarations are outside the supported profile",
             InputDiagnosticKind::Unsupported);
    }

    bool bound_uses_local_name(ExpressionSpan span) const {
        for (auto i = span.first_token; i < span.after_last_token; ++i) {
            if (tokens_[i].kind == TokenKind::Identifier &&
                tokens_[i].text.find("::") == std::string::npos &&
                (i == span.first_token || tokens_[i - 1].text != "::") &&
                (i + 1 == span.after_last_token || tokens_[i + 1].text != "::")) {
                return true;
            }
        }
        return false;
    }

    std::size_t width_alias_scope(const PackedType& type, std::size_t declaration_scope) const {
        const auto use_scope = generate_scopes_.size();
        if (declaration_scope == use_scope) return use_scope;
        const auto needs_scope = [&](const PackedRangeSyntax& range) {
            return bound_uses_local_name(range.left) || bound_uses_local_name(range.right);
        };
        const auto check_layout = [&](const auto& self, const auto& first, const auto& rest, const auto& fields) -> bool {
            if ((first && needs_scope(*first)) || std::any_of(rest.begin(), rest.end(), needs_scope)) return true;
            return std::any_of(fields.begin(), fields.end(), [&](const auto& field) {
                return self(self, field.packed_range, field.additional_packed_ranges, field.fields);
            });
        };
        // Preserve existing query identities for layouts whose bounds are scope-independent.
        return check_layout(check_layout, type.range, type.additional_ranges, type.fields) ? declaration_scope : use_scope;
    }

    PackedType parse_packed_type(std::size_t* owner_depth = nullptr) {
        if (at("enum")) return parse_enum_type();
        if (at("struct") || (packed_union_enabled() && at("union"))) return parse_packed_aggregate_type();
        if (at("union") || at("class") || at("interface")) reject_declaration();
        if (at("logic") || at("bit")) {
            const auto scalar = advance().text == "bit" ? ScalarType::Bit : ScalarType::Logic;
            const bool is_signed = accept("signed");
            if (!is_signed) accept("unsigned");
            return parse_vector_type(scalar, is_signed);
        }
        const auto spelling = index_;
        const auto name = packed_type_name();
        std::size_t alias_depth = 0;
        const auto* alias = find_packed_type(name, &alias_depth);
        if (!alias) {
            fail(current(), "expected logic, bit, or a declared packed type alias",
                 InputDiagnosticKind::Unsupported);
        }
        advance();
        if (accept("::")) expect_identifier("qualified type name");
        if (at("signed") || at("unsigned")) {
            fail(current(), "signing modifiers on a named packed type are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
        std::optional<PackedType> captured;
        if ((!owner_depth || at("[")) && width_alias_scope(*alias, alias_depth) != generate_scopes_.size()) {
            captured = *alias;
            capture_type_bounds(*captured, tokens_[spelling].location, alias_depth, spelling, false);
            alias = &*captured;
        }
        if (!at("[")) {
            if (owner_depth) *owner_depth = width_alias_scope(*alias, alias_depth);
            return *alias;
        }
        if (alias->enum_type) {
            fail(current(), "packed arrays of enumerated types are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
        auto array = parse_vector_type(alias->scalar, false);
        if (array.additional_ranges.size() + alias->additional_ranges.size() + (alias->range ? 1 : 0) >= 32)
            fail(current(), "packed dimension count exceeds the profile limit of 32", InputDiagnosticKind::Unsupported);
        auto& element = array.additional_ranges.empty() ? *array.range : array.additional_ranges.back();
        element.signed_element = alias->is_signed;
        if (alias->range) array.additional_ranges.push_back(*alias->range);
        array.additional_ranges.insert(array.additional_ranges.end(),
            alias->additional_ranges.begin(), alias->additional_ranges.end());
        array.fields = alias->fields;
        return array;
    }

    PackedType parse_vector_type(ScalarType scalar, bool is_signed) {
        PackedType type{scalar, is_signed, parse_optional_range()};
        while (const auto range = parse_optional_range()) {
            if (type.additional_ranges.size() == 31) {
                fail(current(), "packed dimension count exceeds the profile limit of 32",
                     InputDiagnosticKind::Unsupported);
            }
            type.additional_ranges.push_back(*range);
        }
        return type;
    }

    void check_external_type_bounds(const PackedType& type) const {
        check_external_type_range(type.range);
        for (const auto& dimension : type.additional_ranges) check_external_type_range(dimension);
    }

    void check_external_type_range(const std::optional<PackedRangeSyntax>& range) const {
        // External type definitions cannot capture a constant in a consuming module.
        if (!range) return;
        for (const auto span : {range->left, range->right}) {
            for (auto i = span.first_token; i < span.after_last_token; ++i) {
                if (tokens_[i].kind == TokenKind::Identifier && tokens_[i].text != "$clog2") {
                    fail(tokens_[i], "compilation-unit typedef bounds must be literal expressions",
                         InputDiagnosticKind::Unsupported);
                }
            }
        }
    }

    void parse_typedef() {
        expect("typedef");
        auto type = parse_packed_type();
        const auto name = expect_identifier("type alias");
        expect(";");
        if (!current_module_active_ && active_package_.empty()) check_external_type_bounds(type);
        if (!generate_scopes_.empty()) {
            capture_type_bounds(type, name.location, generate_scopes_.size(), index_, true);
        }
        auto& scope = !generate_scopes_.empty() ? generate_scopes_.back().types :
            !active_package_.empty() ? package_types_ :
            current_module_active_ ? packed_types_ : unit_packed_types_;
        const auto key = active_package_.empty() ? name.text : active_package_ + "::" + name.text;
        if (name.text == "logic" || name.text == "bit" || package_constant_index_.count(key) ||
            package_functions_.count(key) ||
            !scope.emplace(key, std::move(type)).second) {
            fail(name, "duplicate or reserved packed type alias '" + name.text + "'");
        }
    }

    void capture_type_bounds(PackedType& type, SourceLocation location,
                             std::size_t scope, std::size_t use, bool at_declaration,
                             std::vector<ParameterSyntax>* owner = nullptr) {
        auto& constants = owner ? *owner : scope ? generate_scopes_[scope - 1].constants : current_module_.localparams;
        std::map<std::pair<std::size_t, std::size_t>, ExpressionSpan> captured;
        const auto capture = [&](ExpressionSpan& bound) {
            if (!at_declaration) {
                if (!bound_uses_local_name(bound)) return;
                if (bound.first_token + 1 == bound.after_last_token &&
                    tokens_[bound.first_token].text.rfind("@q3a.generate-bound/", 0) == 0) return;
            }
            const auto position = bound.first_token;
            const auto [found, inserted] = captured.try_emplace(std::make_pair(position, bound.after_last_token), bound);
            if (inserted) {
                const auto key = "@q3a.generate-bound/" + std::to_string(use) + "/" + std::to_string(position);
                constants.push_back(ParameterSyntax{key, location, ScalarType::Untyped,
                    false, bound, true, std::nullopt, std::nullopt, position});
                found->second = append_tokens({Token{TokenKind::Identifier, key, location}});
            }
            bound = found->second;
        };
        const auto range = [&](PackedRangeSyntax& value) {
            capture(value.left);
            capture(value.right);
        };
        const auto fields = [&](const auto& self, std::vector<PackedFieldSyntax>& members) -> void {
            for (auto& field : members) {
                if (field.packed_range) range(*field.packed_range);
                for (auto& dimension : field.additional_packed_ranges) range(dimension);
                self(self, field.fields);
            }
        };
        if (type.range) range(*type.range);
        for (auto& dimension : type.additional_ranges) range(dimension);
        fields(fields, type.fields);
    }

    void parse_package() {
        expect("package");
        const auto name = expect_identifier("package name");
        expect(";");
        if (!package_names_.insert(name.text).second) {
            fail(name, "duplicate package '" + name.text + "'");
        }
        active_package_ = name.text;
        package_let_order_ = 0;
        const auto first_constant = package_constants_.size();
        std::vector<std::vector<Token>> member_tokens;
        while (!at_end() && !at("endpackage")) {
            if (at("typedef")) parse_typedef();
            else if (at("parameter") || at("localparam")) parse_parameter_declaration(true);
            else if (at("function") || at("let")) {
                const auto first = index_;
                if (at("let")) parse_module_let();
                else parse_function();
                if (external_packages_) {
                    member_tokens.emplace_back(tokens_.begin() + first, tokens_.begin() + index_);
                }
            } else {
                fail(current(), "unsupported package member in the packed type, integral constant and automatic function subset",
                     InputDiagnosticKind::Unsupported);
            }
        }
        expect("endpackage");
        if (accept(":")) {
            const auto end_name = expect_identifier("endpackage label");
            if (end_name.text != name.text) fail(end_name, "endpackage label differs from declaration");
        }
        const auto package_prefix = name.text + "::";
        for (auto let = package_lets_.lower_bound(package_prefix); let != package_lets_.end() &&
             let->first.compare(0, package_prefix.size(), package_prefix) == 0; ++let) {
            if (package_types_.count(let->first) || package_constant_index_.count(let->first) ||
                package_functions_.count(let->first))
                fail(let->second.name, "let conflicts with package member '" + let->first + "'");
        }
        if (external_packages_) {
            const auto order = external_packages_->size();
            auto& exported = (*external_packages_)[name.text];
            exported.declaration_order = order;
            exported.member_tokens = std::move(member_tokens);
            const auto prefix = name.text + "::";
            for (auto type = package_types_.lower_bound(prefix);
                 type != package_types_.end() && type->first.compare(0, prefix.size(), prefix) == 0; ++type) {
                const auto& packed = type->second;
                PackagePackedType entry{packed.scalar, packed.is_signed, export_bounds(packed.range),
                    export_fields(packed.fields), packed.enum_type, export_ranges(packed.additional_ranges)};
                exported.types.emplace(type->first.substr(prefix.size()), std::move(entry));
            }
            for (auto i = first_constant; i < package_constants_.size(); ++i) {
                auto declaration = package_constants_[i];
                PackageConstant entry{declaration, export_bounds(declaration.packed_range), std::nullopt};
                entry.fields = export_fields(declaration.packed_fields);
                entry.additional_bounds = export_ranges(declaration.additional_packed_ranges);
                entry.unpacked_bounds = export_bounds(declaration.unpacked_range);
                if (const auto span = declaration.initializer) {
                    entry.initializer.emplace(tokens_.begin() + span->first_token,
                                              tokens_.begin() + span->after_last_token);
                }
                entry.declaration.initializer.reset();
                entry.declaration.packed_range.reset();
                entry.declaration.packed_fields.clear();
                entry.declaration.additional_packed_ranges.clear();
                entry.declaration.unpacked_range.reset();
                exported.constants.push_back(std::move(entry));
            }
        }
        active_package_.clear();
        declared_package_ = true;
    }

    void restore_package_members(const std::string& package,
                                   const std::vector<std::vector<Token>>& declarations) {
        const auto original_index = index_;
        const auto original_end = source_end_;
        active_package_ = package;
        package_let_order_ = 0;
        for (const auto& declaration : declarations) {
            index_ = append_tokens(declaration).first_token;
            source_end_ = tokens_.size();
            tokens_.push_back(Token{TokenKind::End, {}, declaration.back().location});
            if (at("let")) parse_module_let();
            else parse_function();
        }
        index_ = original_index;
        source_end_ = original_end;
        active_package_.clear();
    }

    void parse_type_import() {
        expect("import");
        auto& scope = current_module_active_ ? packed_types_ : unit_packed_types_;
        auto& imports = current_module_active_ ? module_imports_ : unit_imports_;
        auto& let_wildcards = current_module_active_ ? module_let_wildcards_ : unit_let_wildcards_;
        do {
            const auto package = expect_identifier("import package");
            if (!package_names_.count(package.text)) {
                fail(package, "unknown package '" + package.text + "' or package parsed after its importer");
            }
            expect("::");
            const auto prefix = package.text + "::";
            const auto import = [&](const std::string& name, bool wildcard) {
                if (current_module_active_ && !wildcard) explicit_module_imports_.insert(name);
                const auto origin = prefix + name;
                const auto existing = imports.find(name);
                if (existing != imports.end()) {
                    if (existing->second == origin) return;
                    fail(package, "imported package member '" + name + "' conflicts with a visible member",
                         InputDiagnosticKind::Unsupported);
                }
                if (const auto type = package_types_.find(origin); type != package_types_.end()) {
                    if (!scope.emplace(name, type->second).second) {
                        fail(package, "imported packed type '" + name + "' conflicts with a visible type",
                             InputDiagnosticKind::Unsupported);
                    }
                }
                imports.emplace(name, origin);
            };
            if (accept("*")) {
                let_wildcards.insert(package.text);
                for (auto type = package_types_.lower_bound(prefix);
                     type != package_types_.end() && type->first.compare(0, prefix.size(), prefix) == 0; ++type) {
                    import(type->first.substr(prefix.size()), true);
                }
                for (auto value = package_constant_index_.lower_bound(prefix);
                     value != package_constant_index_.end() && value->first.compare(0, prefix.size(), prefix) == 0;
                     ++value) {
                    import(value->first.substr(prefix.size()), true);
                }
                for (auto function = package_functions_.lower_bound(prefix);
                     function != package_functions_.end() && function->first.compare(0, prefix.size(), prefix) == 0;
                     ++function) {
                    import(function->first.substr(prefix.size()), true);
                }
            } else {
                const auto name = expect_identifier("imported member");
                const auto origin = prefix + name.text;
                if (!package_types_.count(origin) && !package_constant_index_.count(origin) &&
                    !package_functions_.count(origin) && !package_lets_.count(origin)) {
                    fail(name, "package contains no member '" + name.text + "'");
                }
                import(name.text, false);
            }
        } while (accept(","));
        expect(";");
    }

    void add_module_package_members() {
        std::set<std::string> declared;
        const auto remember = [&](const auto& declarations) {
            for (const auto& item : declarations) declared.insert(item.name);
        };
        remember(current_module_.parameters);
        remember(current_module_.localparams);
        remember(current_module_.ports);
        remember(current_module_.signals);
        for (const auto& memory : current_module_.memories) declared.insert(memory.element.name);
        for (const auto& function : current_module_.functions) declared.insert(function.first);
        for (const auto& let : module_lets_) declared.insert(let.first);
        for (const auto& value : package_constants_) current_module_.localparams.push_back(value);
        current_module_.functions.insert(package_functions_.begin(), package_functions_.end());
        auto imports = unit_imports_;
        for (const auto& [name, origin] : module_imports_) imports.insert_or_assign(name, origin);
        for (const auto& [name, origin] : imports) {
            if (declared.count(name)) {
                if (explicit_module_imports_.count(name))
                    throw ParseError(current_module_.location, "local declaration conflicts with explicit import '" + name + "'");
                continue;
            }
            const auto function = package_functions_.find(origin);
            if (function != package_functions_.end()) {
                current_module_.functions.try_emplace(name, function->second);
                continue;
            }
            const auto found = package_constant_index_.find(origin);
            if (found == package_constant_index_.end()) continue;
            auto alias = package_constants_[found->second];
            alias.name = name;
            if (alias.enum_member) {
                alias.enum_member->predecessor.reset();
                alias.enum_member->imported_alias = true;
            }
            alias.initializer = append_tokens({Token{TokenKind::Identifier, origin, alias.location}});
            alias.pattern.clear();
            current_module_.localparams.push_back(std::move(alias));
        }
    }

    bool whole_unpacked_index(std::size_t open, std::size_t end) const {
        if (open >= end || tokens_[open].text != "[") return false;
        std::size_t nesting = 0;
        std::size_t conditions = 0;
        for (auto i = open + 1; i < end; ++i) {
            const auto& text = tokens_[i].text;
            if (text == "]" && nesting == 0) return i + 1 == end;
            if (text == "(" || text == "[" || text == "{") ++nesting;
            else if (text == ")" || text == "]" || text == "}") --nesting;
            else if (nesting == 0) {
                if (text == "?") ++conditions;
                else if (text == ":") {
                    if (conditions == 0) return false;
                    --conditions;
                } else if (text == "+:" || text == "-:") return false;
            }
        }
        return false;
    }

    bool expression_has_enum_type(ExpressionSpan span, const std::string& required,
            const std::map<std::string, std::string>& names, const std::set<std::string>& enum_arrays) const {
        const auto begin = span.first_token;
        const auto end = span.after_last_token;
        if (begin >= end) return false;
        if (const auto* cast = whole_packed_cast(tokens_, begin, end)) return cast->enum_type == required;
        auto position = begin;
        const auto spelling = read_packed_designator(tokens_, position, end);
        const bool whole_value = enum_arrays.count(spelling) ? whole_unpacked_index(position, end) : position == end;
        if (whole_value) {
            const auto name = names.find(spelling);
            return name != names.end() && name->second == required;
        }
        std::size_t depth = 0;
        std::size_t choices = 0;
        bool leading_group = tokens_[begin].text == "(";
        auto function = position < end && tokens_[position].text == "("
            ? current_module_.functions.find(spelling) : current_module_.functions.end();
        std::optional<std::size_t> then_begin;
        for (auto i = begin; i < end; ++i) {
            const auto& text = tokens_[i].text;
            if (text == "(" || text == "[" || text == "{") {
                ++depth;
            } else if (text == ")" || text == "]" || text == "}") {
                --depth;
                if (depth == 0 && function != current_module_.functions.end()) {
                    if (i == end - 1) return function->second.result.enum_type == required;
                    function = current_module_.functions.end();
                }
                if (depth == 0 && leading_group) {
                    if (i == end - 1) {
                        return expression_has_enum_type({begin + 1, end - 1}, required, names, enum_arrays);
                    }
                    leading_group = false;
                }
            } else if (depth == 0 && text == "?") {
                if (!then_begin) then_begin = i + 1;
                ++choices;
            } else if (depth == 0 && text == ":" && choices && --choices == 0) {
                return expression_has_enum_type({*then_begin, i}, required, names, enum_arrays) &&
                    expression_has_enum_type({i + 1, end}, required, names, enum_arrays);
            }
        }
        return false;
    }

    void validate_enum_storage() {
        std::map<std::string, std::string> names;
        std::map<std::string, std::string> destinations;
        std::set<std::string> enum_aggregates;
        std::set<std::string> enum_arrays;
        const auto add_fields = [&](const auto& self, const std::string& parent,
                                    const std::vector<PackedFieldSyntax>& fields, bool writable) -> void {
            for (const auto& field : fields) {
                const auto name = parent + "." + field.name;
                if (field.enum_type) {
                    names.emplace(name, *field.enum_type);
                    if (writable) destinations.emplace(name, *field.enum_type);
                }
                self(self, name, field.fields, writable);
            }
        };
        for (const auto* declarations : {&current_module_.localparams, &current_module_.parameters}) {
            for (const auto& value : *declarations) {
                const auto id = value.enum_member ? std::optional{value.enum_member->type_id} : value.enum_type;
                if (id && value.unpacked_range) enum_arrays.insert(value.name);
                if (id && !names.emplace(value.name, *id).second) {
                    throw ParseError(value.location, "duplicate enum constant name '" + value.name + "'");
                }
            }
        }
        for (const auto& signal : current_module_.signals) {
            if (names.count(signal.name)) {
                throw ParseError(signal.location, "signal conflicts with an enumerator or enum variable '" +
                    signal.name + "'");
            }
            if (signal.enum_type) {
                destinations.emplace(signal.name, *signal.enum_type);
                names.emplace(signal.name, *signal.enum_type);
                if (signal.unpacked_range) enum_arrays.insert(signal.name);
            }
            add_fields(add_fields, signal.name, signal.packed_fields, true);
            if (has_enum_fields(signal.packed_fields)) enum_aggregates.insert(signal.name);
        }
        for (const auto& port : current_module_.ports) {
            if (names.count(port.name)) {
                throw ParseError(port.location, "port conflicts with an enum name '" + port.name + "'");
            }
            if (port.enum_type) {
                names.emplace(port.name, *port.enum_type);
                if (port.direction == PortDirection::Output) destinations.emplace(port.name, *port.enum_type);
                if (port.unpacked_range) enum_arrays.insert(port.name);
            }
            add_fields(add_fields, port.name, port.packed_fields, port.direction == PortDirection::Output);
            if (has_enum_fields(port.packed_fields)) enum_aggregates.insert(port.name);
        }
        if (destinations.empty()) return;
        const auto shadows_enum = [&](const std::string& name) {
            return names.count(name) || enum_aggregates.count(name);
        };
        const auto assignment = [&](ExpressionSpan lhs, ExpressionSpan rhs, const SourceLocation& location) {
            auto end = lhs.first_token;
            const auto found = destinations.find(read_packed_designator(tokens_, end, lhs.after_last_token));
            if (found == destinations.end()) return;
            // Whole-array assignments validate the nominal element type when lowered.
            const bool array_destination = enum_arrays.count(found->first) != 0;
            if (array_destination && lhs.after_last_token == end) return;
            const bool whole_value = array_destination ? whole_unpacked_index(end, lhs.after_last_token) :
                end == lhs.after_last_token;
            if (!whole_value || !expression_has_enum_type(rhs, found->second, names, enum_arrays)) {
                throw ParseError(location, "enum assignment requires a value of the same enum type",
                                 InputDiagnosticKind::Unsupported);
            }
        };
        const auto process = [&](const auto& self, const StatementSyntax& statement) -> void {
            if (statement.lvalue && statement.assignment && statement.assignment_pattern.empty() &&
                statement.concatenated_targets.empty()) {
                assignment(*statement.lvalue, *statement.assignment, statement.location);
            }
            if (statement.task_call) {
                const auto& call = *statement.task_call;
                const auto task = current_module_.tasks.find(call.name);
                if (task != current_module_.tasks.end() && call.arguments.size() == task->second.arguments.size()) {
                    for (std::size_t index = 0; index < call.arguments.size(); ++index) {
                        const auto& argument = call.arguments[index];
                        const auto& actual = tokens_[argument.first_token];
                        auto end = argument.first_token;
                        if (task->second.arguments[index].direction != ArgumentDirection::Input &&
                            destinations.count(read_packed_designator(tokens_, end, argument.after_last_token))) {
                            fail(actual, "task copy-out to enum storage is outside this profile",
                                 InputDiagnosticKind::Unsupported);
                        }
                    }
                }
            }
            for (const auto& declaration : statement.local_declarations) {
                if (shadows_enum(declaration.name)) {
                    throw ParseError(declaration.location, "procedural local shadows an enum name",
                                     InputDiagnosticKind::Unsupported);
                }
            }
            for (const auto& child : statement.body) self(self, child);
            for (const auto& child : statement.else_body) self(self, child);
            for (const auto& item : statement.case_items) {
                for (const auto& child : item.statements) self(self, child);
            }
        };
        const auto check_generate = [&](const auto& self, const GenerateSyntax& item) -> void {
            if (shadows_enum(item.variable)) {
                throw ParseError(item.location, "generate loop variable shadows an enum name",
                                 InputDiagnosticKind::Unsupported);
            }
            for (const auto& declaration : item.declarations) {
                if (shadows_enum(declaration.name)) {
                    throw ParseError(declaration.location, "generate signal shadows an enum name",
                                     InputDiagnosticKind::Unsupported);
                }
            }
            for (const auto& declaration : item.constants) {
                if (shadows_enum(declaration.name)) {
                    throw ParseError(declaration.location, "generate constant shadows an enum name",
                                     InputDiagnosticKind::Unsupported);
                }
            }
            if (item.assignment && item.assignment->assignment_pattern.empty()) {
                assignment(item.assignment->lvalue, item.assignment->expression, item.assignment->location);
            }
            for (const auto& child : item.body) self(self, child);
            for (const auto& child : item.else_body) self(self, child);
        };
        for (const auto& assign : current_module_.continuous_assignments) {
            if (assign.assignment_pattern.empty()) assignment(assign.lvalue, assign.expression, assign.location);
        }
        for (const auto& item : current_module_.processes) process(process, item.body);
        for (const auto& item : current_module_.generate_items) check_generate(check_generate, item);
    }

    void parse_module(bool checker = false) {
        const auto first = index_;
        const auto module_token = expect(checker ? "checker" : "module");
        const auto name = expect_identifier(checker ? "checker name" : "module name");
        const std::string end_keyword = checker ? "endchecker" : "endmodule";
        current_module_ = ParsedModule{};
        checker_event_names_.clear();
        module_assertion_defaults_ = {};
        module_lets_.clear();
        module_let_wildcards_.clear();
        module_let_values_.clear();
        generated_lets_.clear();
        let_captures_.clear();
        generated_assertion_defaults_.clear();
        legacy_ports_.clear();
        pending_inout_literals_.clear();
        wire_names_.clear();
        packed_types_.clear();
        module_imports_.clear();
        explicit_module_imports_.clear();
        current_module_.name = name.text;
        current_module_.location = module_token.location;
        current_module_.first_token = first;
        current_module_active_ = true;
        while (!checker && at("import")) parse_type_import();
        has_parameter_port_list_ = !checker && accept("#");
        if (has_parameter_port_list_) {
            expect("(");
            parse_parameter_port_list();
            expect(")");
        }
        if (accept("(")) {
            if (checker) parse_checker_ports();
            else if (at("input") || at("output") || at("inout") || at(")")) parse_port_list();
            else parse_legacy_port_list();
            expect(")");
        }
        expect(";");

        const auto diagnostic_start = diagnostics_.size();
        while (!at_end() && !at(end_keyword) && !at("module") && !at("package")) {
            const auto item_start = index_;
            try {
                if (checker) validate_checker_item();
                parse_module_item();
            } catch (const ParseError& error) {
                collect(error);
                reset_item_context();
                if (!at_end()) recover_module_item(item_start, end_keyword);
            }
        }
        if (diagnostics_.size() == max_parse_diagnostics) return;
        expect(end_keyword);
        if (accept(":")) {
            const auto label = expect_identifier(end_keyword + " label");
            if (label.text != current_module_.name) {
                fail(label, end_keyword + " label does not match " + module_token.text + " '" + current_module_.name + "'");
            }
        }
        if (diagnostics_.size() != diagnostic_start) {
            current_module_active_ = false;
            return;
        }
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) resolve_module_assertion_defaults();
        if (profile_ == SyntaxProfile::LivenessDevelopment) specialize_liveness_property_checks();
        resolve_legacy_ports();
        for (const auto& [port, span] : pending_inout_literals_) {
            if (current_module_.ports.at(port).direction == PortDirection::Inout) continue;
            for (auto index = span.first_token; index < span.after_last_token; ++index) {
                if (tokens_[index].kind == TokenKind::Number) validate_number(tokens_[index], {});
            }
        }
        add_module_package_members();
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
            expand_module_lets();
            infer_combinational_arrays();
            infer_implicit_wires();
        }
        expand_wildcard_port_connections();
        validate_wire_drivers();
        validate_enum_storage();
        const auto check_type_conflicts = [this](const auto& declarations) {
            for (const auto& declaration : declarations) {
                if (find_packed_type(declaration.name)) {
                    throw ParseError(declaration.location,
                        "declaration conflicts with packed type alias '" + declaration.name + "'");
                }
            }
        };
        check_type_conflicts(current_module_.parameters);
        check_type_conflicts(current_module_.localparams);
        check_type_conflicts(current_module_.ports);
        check_type_conflicts(current_module_.signals);
        const auto check_subprogram = [&](const std::string& name, const SourceLocation& location) {
            const auto contains = [&](const auto& declarations) {
                return std::any_of(declarations.begin(), declarations.end(),
                    [&](const auto& declaration) { return declaration.name == name; });
            };
            if (find_packed_type(name) || contains(current_module_.signals) ||
                contains(current_module_.ports) || contains(current_module_.parameters) ||
                contains(current_module_.localparams) || contains(current_module_.sequence_declarations) ||
                contains(current_module_.property_declarations) || std::any_of(current_module_.instances.begin(),
                    current_module_.instances.end(), [&](const auto& instance) {
                        return instance.instance_name == name;
                    })) {
                throw ParseError(location, "subprogram conflicts with module declaration '" + name + "'");
            }
        };
        for (const auto& [name, definition] : module_lets_) {
            check_subprogram(name, definition.name.location);
            if (current_module_.functions.count(name) || current_module_.tasks.count(name))
                fail(definition.name, "let conflicts with subprogram '" + name + "'");
        }
        for (const auto& [name, function] : current_module_.functions) {
            check_subprogram(name, function.result.location);
        }
        for (const auto& [name, task] : current_module_.tasks) {
            check_subprogram(name, task.location);
            if (current_module_.functions.count(name)) {
                throw ParseError(task.location, "task conflicts with function '" + name + "'");
            }
        }
        for (const auto& instance : current_module_.instances) {
            if (find_packed_type(instance.instance_name)) {
                throw ParseError(instance.location,
                    "instance name conflicts with packed type alias '" + instance.instance_name + "'");
            }
        }
        current_module_.after_last_token = index_;
        modules_.push_back(std::move(current_module_));
        current_module_active_ = false;
        packed_types_.clear();
        module_imports_.clear();
    }

    void parse_parameter_port_list() {
        while (!at(")")) {
            const bool local = accept("localparam");
            if (!local) expect("parameter");
            auto& declarations = local ? current_module_.localparams : current_module_.parameters;
            const auto type = parse_optional_parameter_type();
            const auto parse_parameter = [&] {
                const auto& name = expect_identifier("parameter name");
                ParameterSyntax declaration{name.text, name.location, type.scalar, type.is_signed, std::nullopt, local,
                    type.range, std::nullopt, token_order(name), type.fields, {}, type.additional_ranges,
                    parse_array_range(), type.enum_type};
                if (accept("=")) parse_parameter_initializer(declaration);
                declarations.push_back(std::move(declaration));
            };
            parse_parameter();
            while (accept(",")) {
                if (at("parameter") || at("localparam")) {
                    break;
                }
                parse_parameter();
            }
            if (!at("parameter") && !at("localparam")) {
                break;
            }
        }
    }

    PackedType parse_optional_parameter_type(std::size_t* owner_depth = nullptr) {
        if (accept("int") || accept("integer")) {
            const bool is_signed = accept("signed") || !accept("unsigned");
            return {ScalarType::Integer, is_signed, std::nullopt};
        }
        if (packed_type_at() || at("enum")) return parse_packed_type(owner_depth);
        return {ScalarType::Untyped, false, std::nullopt};
    }

    struct LegacyPort {
        std::size_t index;
        bool declared = false;
        bool explicit_storage = false;
        bool redeclared_reg = false;
        std::optional<SignalSyntax> redeclaration = std::nullopt;
    };

    void parse_legacy_port_list() {
        do {
            const auto name = expect_identifier("non-ANSI port name");
            if (name.text == "input" || name.text == "output" || name.text == "inout") {
                fail(name, "non-ANSI port list requires unqualified port names");
            }
            if (!legacy_ports_.emplace(name.text, LegacyPort{current_module_.ports.size()}).second) {
                fail(name, "duplicate non-ANSI port '" + name.text + "'");
            }
            current_module_.ports.push_back(PortSyntax{name.text, name.location,
                PortDirection::Input, ScalarType::Logic, false, std::nullopt});
        } while (accept(","));
    }

    PackedType parse_port_type() {
        if (packed_type_at()) return parse_packed_type();
        const bool is_signed = accept("signed");
        if (!is_signed) accept("unsigned");
        return parse_vector_type(ScalarType::Logic, is_signed);
    }

    PortDirection parse_port_direction(const Token& keyword) {
        if (keyword.text == "input") return PortDirection::Input;
        if (keyword.text == "output") return PortDirection::Output;
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
            fail(keyword, "bidirectional ports are outside the supported profile", InputDiagnosticKind::Unsupported);
        }
        return PortDirection::Inout;
    }

    void check_inout_type(const Token& token, PortDirection direction, bool reg,
                         ScalarType type, const std::optional<std::string>& enum_type,
                         const std::vector<PackedFieldSyntax>& fields) {
        if (direction == PortDirection::Inout && (reg || type != ScalarType::Logic || enum_type || !fields.empty())) {
            fail(token, "bidirectional ports require a packed wire with logic elements",
                 InputDiagnosticKind::Unsupported);
        }
    }

    void parse_legacy_port_declaration() {
        const auto keyword = advance();
        const auto direction = parse_port_direction(keyword);
        const bool wire = accept("wire");
        const bool reg = !wire && accept("reg");
        const bool implicit_type = !packed_type_at();
        const auto [type, is_signed, range, enum_type, fields, dimensions] = parse_port_type();
        check_inout_type(keyword, direction, reg, type, enum_type, fields);
        if (direction == PortDirection::Inout && !dimensions.empty()) fail(keyword, "bidirectional modeled pins require a one-dimensional packed type");
        do {
            const auto name = expect_identifier("non-ANSI port declaration name");
            const auto found = legacy_ports_.find(name.text);
            if (found == legacy_ports_.end()) fail(name, "non-ANSI port declaration is absent from the header");
            auto& info = found->second;
            if (info.declared) fail(name, "duplicate direction declaration for port '" + name.text + "'");
            info.declared = true;
            info.explicit_storage = wire || reg || !implicit_type;
            current_module_.ports[info.index] =
                PortSyntax{name.text, name.location, direction, type, is_signed, range, fields, enum_type, dimensions};
            if (wire || (implicit_type && !reg)) wire_names_.insert(name.text);
        } while (accept(","));
        expect(";");
    }

    void resolve_legacy_ports() {
        const auto same_expression = [&](ExpressionSpan a, ExpressionSpan b) {
            if (a.after_last_token - a.first_token != b.after_last_token - b.first_token) return false;
            return std::equal(tokens_.begin() + a.first_token, tokens_.begin() + a.after_last_token,
                tokens_.begin() + b.first_token, [](const auto& left, const auto& right) {
                    return left.kind == right.kind && left.text == right.text;
                });
        };
        for (const auto& [name, info] : legacy_ports_) {
            auto& port = current_module_.ports[info.index];
            if (!info.declared) {
                throw ParseError(port.location, "missing direction declaration for non-ANSI port '" + name + "'");
            }
            if (!info.redeclaration) continue;
            const auto& other = *info.redeclaration;
            if (port.direction == PortDirection::Inout && info.redeclared_reg) {
                throw ParseError(other.location, "bidirectional ports require a packed wire with logic elements",
                    InputDiagnosticKind::Unsupported);
            }
            if (info.explicit_storage) {
                throw ParseError(other.location, "non-ANSI port already has an explicit storage declaration");
            }
            if (port.packed_range && other.packed_range &&
                (!same_expression(port.packed_range->left, other.packed_range->left) ||
                 !same_expression(port.packed_range->right, other.packed_range->right))) {
                throw ParseError(other.location, "non-ANSI port redeclaration has different packed bounds");
            }
            if (port.packed_range && other.packed_range) {
                const auto& first = port.additional_packed_ranges;
                const auto& second = other.additional_packed_ranges;
                if (first.size() != second.size() ||
                    !std::equal(first.begin(), first.end(), second.begin(), [&](const auto& a, const auto& b) {
                        return same_expression(a.left, b.left) && same_expression(a.right, b.right);
                    })) {
                    throw ParseError(other.location, "non-ANSI port redeclaration has different packed dimensions");
                }
            }
            if (!port.packed_range) {
                port.packed_range = other.packed_range;
                port.additional_packed_ranges = other.additional_packed_ranges;
            }
            if (port.direction == PortDirection::Inout && !port.additional_packed_ranges.empty()) {
                throw ParseError(other.location, "bidirectional modeled pins require a one-dimensional packed type");
            }
            port.is_signed = port.is_signed || other.is_signed;
            if (info.redeclared_reg) wire_names_.erase(name);
        }
    }

    void infer_combinational_arrays() {
        if (current_module_.memories.empty()) return;
        std::set<std::string> combinational;
        std::set<std::string> other_writes;
        const auto add_target = [&](ExpressionSpan span, std::set<std::string>& names,
                                    const std::set<std::string>& locals) {
            const auto& name = tokens_[span.first_token].text;
            if (!locals.count(name)) names.insert(name);
        };
        const auto visit_statement = [&](const auto& self, const StatementSyntax& statement,
                                          std::set<std::string>& names, std::set<std::string> locals) -> void {
            for (const auto& local : statement.local_declarations) locals.insert(local.name);
            if (statement.loop && statement.loop->declares_variable) locals.insert(statement.loop->variable);
            if (statement.lvalue) add_target(*statement.lvalue, names, locals);
            for (const auto& span : statement.concatenated_targets) add_target(span, names, locals);
            for (const auto& child : statement.body) self(self, child, names, locals);
            for (const auto& child : statement.else_body) self(self, child, names, locals);
            for (const auto& item : statement.case_items)
                for (const auto& child : item.statements) self(self, child, names, locals);
        };
        const auto visit_process = [&](const ProcessSyntax& process) {
            auto& names = process.kind == ProcessKind::AlwaysComb ? combinational : other_writes;
            visit_statement(visit_statement, process.body, names, {});
        };
        const auto visit_assignment = [&](const ContinuousAssignmentSyntax& assignment) {
            add_target(assignment.lvalue, combinational, {});
            for (const auto& span : assignment.concatenated_targets) add_target(span, combinational, {});
        };
        for (const auto& process : current_module_.processes) visit_process(process);
        for (const auto& assignment : current_module_.continuous_assignments) visit_assignment(assignment);
        // Keep candidates referenced by generated processes on their existing path until elaboration
        // resolves the active branch and local declaration bindings.
        const auto visit_generate = [&](const auto& self, const GenerateSyntax& node) -> void {
            if (node.process) visit_statement(visit_statement, node.process->body, other_writes, {});
            for (const auto& child : node.body) self(self, child);
            for (const auto& child : node.else_body) self(self, child);
        };
        for (const auto& node : current_module_.generate_items) visit_generate(visit_generate, node);
        auto& memories = current_module_.memories;
        const auto first_array = std::stable_partition(memories.begin(), memories.end(), [&](const auto& memory) {
            const auto& name = memory.element.name;
            return !combinational.count(name) || other_writes.count(name);
        });
        for (auto array = first_array; array != memories.end(); ++array) {
            array->element.unpacked_range = array->index_range;
            current_module_.signals.push_back(std::move(array->element));
        }
        memories.erase(first_array, memories.end());
    }

    void infer_implicit_wires() {
        std::set<std::string> declared;
        const auto collect_names = [&](const auto& declarations) {
            for (const auto& declaration : declarations) declared.insert(declaration.name);
        };
        collect_names(current_module_.ports);
        collect_names(current_module_.signals);
        collect_names(current_module_.parameters);
        collect_names(current_module_.localparams);
        for (const auto& memory : current_module_.memories) declared.insert(memory.element.name);
        const auto from_bare = [&](ExpressionSpan span) {
            if (span.after_last_token != span.first_token + 1) return;
            const auto& token = tokens_[span.first_token];
            if (token.kind != TokenKind::Identifier || token.text.front() == '$' ||
                find_packed_type(token.text) || declared.count(token.text)) return;
            if (token.implicit_net_disabled) {
                fail(token, "implicit net '" + token.text + "' is forbidden by default_nettype none");
            }
            declared.insert(token.text);
            SignalSyntax signal;
            signal.name = token.text;
            signal.location = token.location;
            signal.implicit_wire = true;
            wire_names_.insert(token.text);
            current_module_.signals.push_back(std::move(signal));
        };
        for (const auto& instance : current_module_.instances) {
            for (const auto& connection : instance.port_connections) {
                const auto start = connection.actual.first_token;
                // The shorthand .name refers only to an existing symbol.
                if (connection.formal_name && start > 0 && tokens_[start - 1].text == ".") continue;
                from_bare(connection.actual);
            }
        }
        for (const auto& assignment : current_module_.continuous_assignments) from_bare(assignment.lvalue);
    }

    void expand_wildcard_port_connections() {
        using VisibleName = std::pair<std::string, SourceLocation>;
        const auto expand = [&](InstanceSyntax& instance, const std::vector<VisibleName>& visible) {
            if (!instance.wildcard_port_connection) return;
            std::set<std::string> connected;
            for (const auto& connection : instance.port_connections) {
                if (connection.formal_name) connected.insert(*connection.formal_name);
            }
            for (const auto& [name, location] : visible) {
                if (!connected.insert(name).second) continue;
                const auto span = append_tokens({Token{TokenKind::Identifier, name, location}});
                PortConnectionSyntax connection;
                connection.formal_name = name;
                connection.actual = span;
                connection.location = instance.location;
                connection.wildcard_expansion = true;
                connection.implicit_named = true;
                instance.port_connections.push_back(std::move(connection));
            }
        };
        std::vector<VisibleName> module_names;
        for (const auto& port : current_module_.ports) module_names.emplace_back(port.name, port.location);
        for (const auto& signal : current_module_.signals) module_names.emplace_back(signal.name, signal.location);
        for (const auto& parameter : current_module_.parameters)
            module_names.emplace_back(parameter.name, parameter.location);
        for (const auto& parameter : current_module_.localparams)
            module_names.emplace_back(parameter.name, parameter.location);
        for (auto& instance : current_module_.instances) expand(instance, module_names);
        const auto visit = [&](const auto& self, GenerateSyntax& item,
                               std::vector<VisibleName> visible) -> void {
            if (!item.variable.empty()) visible.emplace_back(item.variable, item.location);
            const auto add_declarations = [&](const GenerateSyntax& node) {
                for (const auto& declaration : node.declarations) {
                    visible.emplace_back(declaration.name, declaration.location);
                }
                for (const auto& constant : node.constants) {
                    visible.emplace_back(constant.name, constant.location);
                }
            };
            add_declarations(item);
            if (item.kind == GenerateKind::Block) {
                // Declaration items and instances are siblings in the syntax tree.
                // Collect the block's own declarations before resolving any of its instances.
                for (const auto& child : item.body) {
                    if (child.kind == GenerateKind::Other) add_declarations(child);
                }
            }
            if (item.instance) expand(*item.instance, visible);
            for (auto& child : item.body) self(self, child, visible);
            for (auto& child : item.else_body) self(self, child, visible);
        };
        for (auto& item : current_module_.generate_items) visit(visit, item, module_names);
    }

    void validate_wire_drivers() const {
        if (wire_names_.empty()) return;
        const auto check = [&](const auto& self, const StatementSyntax& statement,
                               std::set<std::string> locals) -> void {
            for (const auto& local : statement.local_declarations) locals.insert(local.name);
            const auto check_target = [&](ExpressionSpan lhs) {
                const auto& token = tokens_[lhs.first_token];
                if (!locals.count(token.text) && wire_names_.count(token.text)) {
                    throw ParseError(token.location, "procedural assignment to wire '" + token.text + "'");
                }
            };
            if (statement.concatenated_targets.empty()) {
                if (statement.lvalue) check_target(*statement.lvalue);
            } else {
                for (const auto part : statement.concatenated_targets) check_target(part);
            }
            if (statement.task_call) {
                const auto& call = *statement.task_call;
                const auto task = current_module_.tasks.find(call.name);
                if (task != current_module_.tasks.end() && call.arguments.size() <= task->second.arguments.size()) {
                    for (std::size_t i = 0; i < call.arguments.size(); ++i) {
                        if (task->second.arguments[i].direction != ArgumentDirection::Input &&
                            call.arguments[i].first_token != call.arguments[i].after_last_token) {
                            check_target(call.arguments[i]);
                        }
                    }
                }
            }
            for (const auto& child : statement.body) self(self, child, locals);
            for (const auto& child : statement.else_body) self(self, child, locals);
            for (const auto& item : statement.case_items) {
                for (const auto& child : item.statements) self(self, child, locals);
            }
        };
        for (const auto& process : current_module_.processes) check(check, process.body, {});
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
            for (const auto& [name, task] : current_module_.tasks) {
                std::set<std::string> locals;
                for (const auto& argument : task.arguments) locals.insert(argument.value.name);
                check(check, task.body, std::move(locals));
            }
        }
    }

    void parse_checker_ports() {
        if (at(")")) return;
        std::optional<PackedType> inherited_type;
        do {
            if (accept("input")) inherited_type.reset();
            if (at("logic")) inherited_type = parse_packed_type();
            else if (accept("event")) {
                inherited_type = PackedType{};
                inherited_type->scalar = ScalarType::CheckerEvent;
            }
            if (!inherited_type || at("output") || at("inout") || at("untyped") || packed_type_at()) {
                fail(current(), "Event Mask checker formals require typed packed logic or event inputs",
                     InputDiagnosticKind::Unsupported);
            }
            const auto name = expect_identifier("checker input name");
            if (at("[")) {
                fail(current(), "unpacked checker inputs are outside the Event Mask profile",
                     InputDiagnosticKind::Unsupported);
            }
            const auto& type = *inherited_type;
            std::optional<ExpressionSpan> default_value;
            if (accept("=")) {
                if (type.scalar == ScalarType::CheckerEvent || at("$inferred_disable")) {
                    const auto start = index_;
                    if (type.scalar == ScalarType::CheckerEvent && !at("$inferred_clock"))
                        fail(current(), "checker event defaults require $inferred_clock in the Event Mask profile",
                             InputDiagnosticKind::Unsupported);
                    advance();
                    if (accept("(")) expect(")");
                    default_value = ExpressionSpan{start, index_};
                } else {
                    default_value = parse_constant_expression_span();
                }
            }
            if (type.scalar == ScalarType::CheckerEvent) checker_event_names_.insert(name.text);
            current_module_.ports.push_back(PortSyntax{name.text, name.location, PortDirection::Input,
                type.scalar, type.is_signed, type.range, {}, {}, type.additional_ranges, {}, default_value, {}});
        } while (accept(","));
    }

    void validate_checker_item() const {
        const auto kind = labeled_property_check() ? 2U : 0U;
        if ((property_check_at(kind) && look(kind + 1).text == "property") ||
            at("property") || at("sequence") || at("let") || at("localparam") || at("clocking") ||
            (at("default") && (look().text == "clocking" || look().text == "disable"))) return;
        fail(current(), "'" + current().text + "' is outside the Event Mask static checker body profile",
             InputDiagnosticKind::Unsupported);
    }

    bool supports_variable_initialization() const {
        return profile_ == SyntaxProfile::Released || profile_ == SyntaxProfile::ExpandedReleased ||
            profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
    }

    void parse_port_list() {
        while (!at(")")) {
            if (!at("input") && !at("output") && !at("inout")) {
                fail(current(), "only explicit input/output ANSI port declarations are supported");
            }
            const auto keyword = advance();
            const auto direction = parse_port_direction(keyword);
            const bool wire = accept("wire");
            const bool reg = !wire && accept("reg");
            const bool net = wire || direction == PortDirection::Inout || (!reg && !packed_type_at());
            const auto packed = parse_port_type();
            check_inout_type(keyword, direction, reg, packed.scalar, packed.enum_type, packed.fields);
            if (direction == PortDirection::Inout && !packed.additional_ranges.empty()) fail(keyword, "bidirectional modeled pins require a one-dimensional packed type");
            const auto parse_port = [&] {
                const auto port = expect_identifier("port name");
                if (net) wire_names_.insert(port.text);
                if (at("[") && ((profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                                profile_ != SyntaxProfile::FourStateDevelopment) ||
                               direction == PortDirection::Inout)) {
                    fail(current(), "fixed unpacked input and output ports require the event-mask synthesis or four-state profile",
                         InputDiagnosticKind::Unsupported);
                }
                const auto unpacked_range = parse_array_range();
                auto dimensions = parse_remaining_dimensions();
                std::optional<ExpressionSpan> default_value;
                std::vector<AssignmentPatternEntry> default_pattern;
                std::optional<ExpressionSpan> initializer;
                if (at("=")) {
                    const auto assignment = advance();
                    if (direction == PortDirection::Output && !net && !unpacked_range &&
                        supports_variable_initialization()) {
                        initializer = parse_constant_initializer_span(token_order(port));
                    } else if (direction != PortDirection::Input) {
                        fail(assignment, "port initialization requires a supported packed output variable",
                             InputDiagnosticKind::Unsupported);
                    } else if (at("'{")) {
                        const auto start = index_;
                        default_pattern = parse_assignment_pattern(start, 0, true);
                        default_value = ExpressionSpan{start, index_};
                    } else {
                        default_value = parse_constant_expression_span();
                    }
                }
                current_module_.ports.push_back(PortSyntax{port.text, port.location, direction, packed.scalar,
                    packed.is_signed, packed.range, packed.fields, packed.enum_type, packed.additional_ranges,
                    unpacked_range, default_value, std::move(default_pattern), initializer, std::move(dimensions)});
            };
            parse_port();
            if (!accept(",")) {
                break;
            }
            while (!at_end() && current().kind == TokenKind::Identifier &&
                   current().text != "input" && current().text != "output" && current().text != "inout") {
                parse_port();
                if (!accept(",")) {
                    break;
                }
            }
        }
    }

    std::optional<PackedRangeSyntax> parse_optional_range() {
        if (!accept("[")) {
            return std::nullopt;
        }
        const auto left = parse_constant_expression_span();
        expect(":");
        const auto right = parse_constant_expression_span();
        expect("]");
        if (!active_package_.empty()) {
            qualify_package_references(left);
            qualify_package_references(right);
        }
        return PackedRangeSyntax{left, right};
    }

    ExpressionSpan parse_expression_span() {
        const auto first = index_;
        parse_expression();
        return ExpressionSpan{first, index_};
    }

    void parse_synthesis_attributes() {
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) return;
        while (at("(") && look().text == "*") {
            advance();
            advance();
            do {
                const auto name = expect_identifier("synthesis attribute name");
                if (name.text != "mark_debug" && name.text != "use_dsp") {
                    fail(name, "unsupported synthesis attribute '" + name.text + "'",
                         InputDiagnosticKind::Unsupported);
                }
                if (accept("=")) {
                    const auto kind = current().kind;
                    if (kind != TokenKind::String && kind != TokenKind::Number &&
                        kind != TokenKind::Identifier) {
                        fail(current(), "expected a simple synthesis attribute value");
                    }
                    advance();
                }
            } while (accept(","));
            expect("*");
            expect(")");
        }
    }

    void parse_assertion_clocking(AssertionDefaults& scope, std::size_t source) {
        const bool is_default = accept("default");
        const auto location = expect("clocking");
        std::optional<Token> name;
        if (!at("@")) name = expect_identifier("clocking block name");
        if (is_default) {
            if (scope.default_clocking) fail(location, "duplicate default clocking in this scope");
            scope.default_clocking = name.value_or(location);
            if (name && accept(";")) return;
        }
        bool falling = false;
        const auto clock = parse_event_control(nullptr, &falling, nullptr, true);
        const AssertionClock event{clock, falling, source};
        expect(";");
        if (!at("endclocking")) {
            fail(current(), "clocking block items and skews are outside the Event Mask assertion profile",
                 InputDiagnosticKind::Unsupported);
        }
        advance();
        if (accept(":")) {
            const auto label = expect_identifier("clocking block end label");
            if (!name || label.text != name->text) fail(label, "endclocking label differs from declaration");
        }
        if (name && !scope.clocks.emplace(name->text, event).second) {
            fail(*name, "duplicate clocking block '" + name->text + "'");
        }
        if (is_default) scope.event = event;
    }

    void parse_default_disable(AssertionDefaults& scope, std::size_t source) {
        const auto keyword = expect("default");
        expect("disable");
        expect("iff");
        if (scope.disable) fail(keyword, "duplicate default disable iff in this scope");
        allow_case_equality_ = true;
        in_disable_condition_ = true;
        scope.disable = parse_expression_span();
        in_disable_condition_ = false;
        scope.disable_token = source;
        allow_case_equality_ = false;
        expect(";");
    }

    struct SvaEventActual {
        Token edge;
        Token clock;
    };

    using InferredClock = std::optional<SvaEventActual>;

    struct SvaClockFlow {
        InferredClock current;
        std::vector<InferredClock> scopes{};
    };

    InferredClock explicit_sva_clock(std::size_t first, std::size_t end) const {
        if (end - first < 5 || tokens_[first].text != "@" || tokens_[first + 1].text != "(" ||
            (tokens_[first + 2].text != "posedge" && tokens_[first + 2].text != "negedge") ||
            tokens_[first + 4].text != ")") return std::nullopt;
        return SvaEventActual{tokens_[first + 2], tokens_[first + 3]};
    }

    bool advance_sva_clock(SvaClockFlow& flow, std::size_t& index, std::size_t end,
                           std::vector<Token>& output) const {
        if (auto event = explicit_sva_clock(index, end)) {
            flow.current = std::move(event);
            output.insert(output.end(), tokens_.begin() + index, tokens_.begin() + index + 5);
            index += 4;
            return true;
        }
        if (tokens_[index].text == "(") flow.scopes.push_back(flow.current);
        if (tokens_[index].text == ")" && !flow.scopes.empty()) {
            flow.current = std::move(flow.scopes.back());
            flow.scopes.pop_back();
        }
        return false;
    }

    bool inferred_clock_default(ExpressionSpan span) const {
        if (span.first_token >= span.after_last_token) return false;
        const auto first = span.first_token;
        const auto size = span.after_last_token - first;
        return tokens_[first].text == "$inferred_clock" && (size == 1 ||
            (size == 3 && tokens_[first + 1].text == "(" && tokens_[first + 2].text == ")"));
    }

    InferredClock inference_at_check(PropertyCheckSyntax& check,
                                     const std::optional<AssertionClock>& default_clock) {
        if (!check.clock && !default_clock) return std::nullopt;
        const auto event = check.clock
            ? AssertionClock{*check.clock, check.falling_edge, check.default_clock_token}
            : *default_clock;
        Token clock{TokenKind::Identifier, event.signal, check.location};
        if (event.declaration) {
            if (*event.declaration == current_module_.first_token) {
                clock.property_declaration_scope = true;
            } else {
                clock.text = "$q3a_inferred_clock_" + std::to_string(*event.declaration);
                check.inferred_clock_bindings.emplace(clock.text, ScopedAssertionClock{
                    event.signal, *event.declaration});
            }
        }
        return SvaEventActual{{TokenKind::Identifier, event.falling ? "negedge" : "posedge", check.location},
                               std::move(clock)};
    }

    struct SvaUntypedActual {
        ExpressionSpan expression;
        std::string endpoint_alias;
        std::vector<Token> property;
    };

    struct SvaArgumentBindings {
        std::map<std::string, std::string> names;
        std::map<std::string, SvaEventActual> events;
        std::map<std::string, std::vector<Token>> properties;
        std::map<std::string, SvaUntypedActual> untyped;
        std::vector<SequenceDeclarationSyntax> sequences;
    };

    SvaEventActual bind_sva_event(ExpressionSpan span, bool declaration_scope, const Token& formal) {
        while (span.after_last_token - span.first_token >= 2 &&
               tokens_[span.first_token].text == "(" && tokens_[span.after_last_token - 1].text == ")") {
            ++span.first_token;
            --span.after_last_token;
        }
        const auto first = span.first_token;
        if (span.after_last_token - first != 2 ||
            (tokens_[first].text != "posedge" && tokens_[first].text != "negedge") ||
            tokens_[first + 1].kind != TokenKind::Identifier)
            fail(formal, "event actual requires posedge or negedge of a single named clock",
                 InputDiagnosticKind::Unsupported);
        auto clock = tokens_[first + 1];
        clock.property_declaration_scope |= declaration_scope;
        return {tokens_[first], std::move(clock)};
    }

    ExpressionSpan unwrap_sva_parentheses(ExpressionSpan span) const {
        while (span.after_last_token - span.first_token >= 2 && tokens_[span.first_token].text == "(") {
            std::size_t depth = 1;
            auto end = span.first_token + 1;
            for (; end < span.after_last_token; ++end) {
                if (tokens_[end].text == "(") ++depth;
                if (tokens_[end].text == ")" && --depth == 0) break;
            }
            if (end + 1 != span.after_last_token) break;
            ++span.first_token;
            --span.after_last_token;
        }
        return span;
    }

    struct SvaPropertyCall {
        const PropertyDeclarationSyntax* declaration;
        ExpressionSpan arguments;
        std::size_t after_call;
    };

    std::optional<std::size_t> sva_call_after(std::size_t open, std::size_t limit) const {
        std::size_t depth = 1;
        for (auto i = open + 1; i < limit; ++i) {
            if (tokens_[i].text == "(") ++depth;
            if (tokens_[i].text == ")" && --depth == 0) return i + 1;
        }
        return std::nullopt;
    }

    std::optional<SvaPropertyCall> sva_property_call_at(std::size_t first, std::size_t limit) const {
        const auto& name = tokens_[first];
        if (name.kind != TokenKind::Identifier) return std::nullopt;
        const auto found = std::find_if(current_module_.property_declarations.begin(),
            current_module_.property_declarations.end(), [&](const auto& property) {
                return property.name == name.text;
            });
        if (found == current_module_.property_declarations.end()) return std::nullopt;
        const auto next = first + 1;
        if (next < limit && tokens_[next].text == "(") {
            if (const auto after = sva_call_after(next, limit))
                return SvaPropertyCall{&*found, {next + 1, *after - 1}, *after};
            return std::nullopt;
        }
        return SvaPropertyCall{&*found, {next, next}, next};
    }

    std::optional<SvaEventActual> sva_property_event(const PropertyDeclarationSyntax& target,
        const SvaArgumentBindings& bindings, const Token& name) {
        if (target.clock.empty() || target.clock_from_module_default) return std::nullopt;
        if (const auto actual = bindings.events.find(target.clock); actual != bindings.events.end())
            return actual->second;
        if (const auto actual = bindings.untyped.find(target.clock); actual != bindings.untyped.end()) {
            if (target.clock_requires_event_actual)
                return bind_sva_event(actual->second.expression, false, name);
            const auto span = actual->second.expression;
            if (span.after_last_token - span.first_token != 1 ||
                tokens_[span.first_token].kind != TokenKind::Identifier)
                fail(name, "an edge on an untyped clock formal requires a single named clock actual",
                     InputDiagnosticKind::Unsupported);
            return SvaEventActual{{TokenKind::Identifier, target.falling_edge ? "negedge" : "posedge",
                                   target.location}, tokens_[span.first_token]};
        }
        if (bindings.names.count(target.clock) || bindings.properties.count(target.clock))
            fail(name, "only an event or untyped formal can supply the property sampling event",
                 InputDiagnosticKind::Unsupported);
        auto clock = Token{TokenKind::Identifier, target.clock, target.location};
        clock.property_declaration_scope = true;
        return SvaEventActual{{TokenKind::Identifier, target.falling_edge ? "negedge" : "posedge",
                               target.location}, std::move(clock)};
    }

    static std::vector<Token> wrap_sva_property(std::vector<Token> body, const SourceLocation& location,
                                                 const std::optional<SvaEventActual>& event = std::nullopt) {
        using Kind = TokenKind;
        std::vector<Token> result{{Kind::Symbol, "$q3a_property_actual", location}, {Kind::Symbol, "(", location}};
        if (event) {
            result.push_back({Kind::Symbol, "@", location});
            result.push_back({Kind::Symbol, "(", location});
            result.push_back(event->edge);
            result.push_back(event->clock);
            result.push_back({Kind::Symbol, ")", location});
        }
        result.insert(result.end(), std::make_move_iterator(body.begin()), std::make_move_iterator(body.end()));
        result.push_back({Kind::Symbol, ")", location});
        return result;
    }

    std::vector<Token> instantiate_sva_property(const SvaPropertyCall& call, const Token& name,
        GenerateSyntax* generated, std::vector<SequenceDeclarationSyntax>& sequences,
        const std::vector<std::string>& ancestors, const InferredClock& inference) {
        if (ancestors.size() >= 128 || std::find(ancestors.begin(), ancestors.end(), name.text) != ancestors.end())
            fail(name, "recursive or excessively nested named property actual '" + name.text + "'",
                 InputDiagnosticKind::Unsupported);
        const auto& target = *call.declaration;
        if (!target.locals.empty())
            fail(name, "a named property actual with local variables is outside Event Mask",
                 InputDiagnosticKind::Unsupported);
        const auto inherited = module_assertion_defaults_.disable;
        if (target.disable_iff && (!inherited ||
            inherited->first_token != target.disable_iff->first_token))
            fail(name, "a named property actual cannot introduce a nested disable iff",
                 InputDiagnosticKind::Unsupported);
        auto path = ancestors;
        path.push_back(name.text);
        auto bindings = bind_sva_arguments(name, call.arguments, target, "property", generated, path, inference);
        const auto event = sva_property_event(target, bindings, name);
        const auto body = substitute_sva_arguments(target.sequence, bindings, generated != nullptr,
                                                   generated == nullptr);
        sequences.insert(sequences.end(), std::make_move_iterator(bindings.sequences.begin()),
                         std::make_move_iterator(bindings.sequences.end()));
        return wrap_sva_property(expand_sva_property_references(body, generated, sequences, path, event ? event : inference),
                                 name.location, event);
    }

    std::vector<Token> expand_sva_property_references(ExpressionSpan span, GenerateSyntax* generated,
        std::vector<SequenceDeclarationSyntax>& sequences, const std::vector<std::string>& path,
        const InferredClock& inference) {
        std::vector<Token> result;
        SvaClockFlow flow{inference};
        for (auto i = span.first_token; i < span.after_last_token; ++i) {
            if (advance_sva_clock(flow, i, span.after_last_token, result)) continue;
            const auto name = tokens_[i];
            if (name.kind == TokenKind::Symbol && name.text == "$q3a_property_actual" &&
                i + 1 < span.after_last_token && tokens_[i + 1].text == "(") {
                const auto after = sva_call_after(i + 1, span.after_last_token);
                if (!after) fail(name, "malformed supplied property");
                result.insert(result.end(), tokens_.begin() + i, tokens_.begin() + *after);
                i = *after - 1;
            } else if (const auto call = (i == span.first_token ||
                (tokens_[i - 1].text != "." && tokens_[i - 1].text != "::"))
                    ? sva_property_call_at(i, span.after_last_token) : std::nullopt) {
                auto expanded = instantiate_sva_property(*call, name, generated, sequences, path, flow.current);
                result.insert(result.end(), std::make_move_iterator(expanded.begin()),
                              std::make_move_iterator(expanded.end()));
                i = call->after_call - 1;
            } else {
                result.push_back(name);
            }
            if (result.size() > 10000)
                fail(name, "property specialization exceeds 10000 tokens", InputDiagnosticKind::Unsupported);
        }
        return result;
    }

    std::vector<Token> bind_sva_property(ExpressionSpan actual, bool declared, const Token& formal,
        GenerateSyntax* generated, std::vector<SequenceDeclarationSyntax>& sequences,
        const std::vector<std::string>& path, const InferredClock& inference) {
        actual = unwrap_sva_parentheses(actual);
        if (actual.first_token == actual.after_last_token)
            fail(formal, "property actual requires a property expression");
        if (generated && declared) {
            std::vector<Token> decorated(tokens_.begin() + actual.first_token,
                                         tokens_.begin() + actual.after_last_token);
            for (auto& token : decorated) token.property_declaration_scope = true;
            actual = append_tokens(decorated);
        }
        if (const auto call = sva_property_call_at(actual.first_token, actual.after_last_token);
            call && call->after_call == actual.after_last_token) {
            const auto name = tokens_[actual.first_token];
            return instantiate_sva_property(*call, name, generated, sequences, path, inference);
        }
        auto expanded = expand_sva_property_references(actual, generated, sequences, path, inference);
        if (expanded.front().kind == TokenKind::Symbol && expanded.front().text == "$q3a_property_actual" &&
            tokens_[actual.first_token].text == "$q3a_property_actual" &&
            sva_call_after(actual.first_token + 1, actual.after_last_token) == actual.after_last_token)
            return expanded;
        return wrap_sva_property(std::move(expanded), formal.location);
    }

    bool untyped_property_actual(ExpressionSpan span) const {
        const auto first = span.first_token;
        const auto& head = tokens_[first];
        if (head.text == "$q3a_property_actual" || head.text == "if" || head.text == "not" ||
            head.text == "strong" || head.text == "weak" || head.text == "accept_on" ||
            head.text == "reject_on" || head.text == "sync_accept_on" || head.text == "sync_reject_on")
            return true;
        if (const auto call = sva_property_call_at(first, span.after_last_token);
            call && call->after_call == span.after_last_token)
            return true;
        std::size_t depth = 0;
        for (auto i = first; i < span.after_last_token; ++i) {
            const auto& token = tokens_[i].text;
            if (token == "(" || token == "[" || token == "{") ++depth;
            else if ((token == ")" || token == "]" || token == "}") && depth) --depth;
            else if (!depth && (token == "|->" || token == "|=>" || token == "implies" ||
                                token == "until" || token == "until_with")) return true;
        }
        return false;
    }

    bool uses_sva_sequence_method(ExpressionSpan span, const std::string& name) const {
        for (auto i = span.first_token; i < span.after_last_token; ++i) {
            if (tokens_[i].text != name) continue;
            auto member = i + 1;
            if (member + 1 < span.after_last_token && tokens_[member].text == "(" &&
                tokens_[member + 1].text == ")") member += 2;
            if (member + 1 < span.after_last_token && tokens_[member].text == "." &&
                (tokens_[member + 1].text == "triggered" || tokens_[member + 1].text == "matched"))
                return true;
        }
        return false;
    }

    std::vector<std::optional<ExpressionSpan>> read_sva_actuals(
        const Token& name, ExpressionSpan call, const std::vector<SvaFormalSyntax>& formals,
        const std::string& kind) const {
        std::vector<ExpressionSpan> arguments;
        const auto closing = call.after_last_token;
        auto first = call.first_token;
        std::size_t depth = 0;
        for (auto i = first; i < closing; ++i) {
            const auto& token = tokens_[i];
            if (token.text == "(" || token.text == "[" || token.text == "[*" ||
                token.text == "{" || token.text == "'{") ++depth;
            else if (token.text == ")" || token.text == "]" || token.text == "}") {
                if (depth == 0) fail(token, "unexpected closing delimiter in assertion actual arguments");
                --depth;
            } else if (token.text == "," && depth == 0) {
                arguments.push_back({first, i});
                first = i + 1;
            }
        }
        if (closing > call.first_token) arguments.push_back({first, closing});

        std::vector<std::optional<ExpressionSpan>> actuals(formals.size());
        std::size_t positional = 0;
        bool seen_named = false;
        for (auto argument : arguments) {
            std::size_t index = positional;
            if (argument.first_token != argument.after_last_token && tokens_[argument.first_token].text == ".") {
                seen_named = true;
                if (argument.after_last_token - argument.first_token < 4 ||
                    tokens_[argument.first_token + 2].text != "(" ||
                    tokens_[argument.after_last_token - 1].text != ")")
                    fail(tokens_[argument.first_token], "invalid named " + kind + " argument");
                const auto& formal = tokens_[argument.first_token + 1];
                const auto found = std::find_if(formals.begin(), formals.end(),
                    [&](const auto& candidate) { return candidate.port.name == formal.text; });
                if (found == formals.end())
                    fail(formal, "unknown named argument '" + formal.text + "' for " + kind + " '" + name.text + "'");
                index = static_cast<std::size_t>(found - formals.begin());
                argument = {argument.first_token + 3, argument.after_last_token - 1};
            } else {
                if (seen_named) fail(name, "positional " + kind + " actual may not follow a named association");
                if (positional == formals.size())
                    fail(name, "argument count does not match " + kind + " '" + name.text + "'");
                ++positional;
            }
            if (actuals[index])
                fail(name, "duplicate argument for " + kind + " formal '" + formals[index].port.name + "'");
            actuals[index] = argument;
        }
        return actuals;
    }

    template <typename Declaration>
    SvaArgumentBindings bind_sva_arguments(
        const Token& name, ExpressionSpan call, const Declaration& target,
        const std::string& kind, GenerateSyntax* generated = nullptr,
        const std::vector<std::string>& property_path = {}, const InferredClock& inference = std::nullopt,
        bool local_declaration = false) {
        const auto actuals = read_sva_actuals(name, call, target.formals, kind);
        SvaArgumentBindings bindings;
        const auto spelling = [](std::string text, SourceLocation location, TokenKind kind = TokenKind::Symbol) {
            return Token{kind, std::move(text), std::move(location)};
        };
        for (std::size_t i = 0; i < actuals.size(); ++i) {
            const auto& formal = target.formals[i].port;
            const auto kind_of_formal = target.formals[i].kind;
            auto actual = actuals[i].value_or(ExpressionSpan{0, 0});
            bool defaulted = actual.first_token == actual.after_last_token;
            if (defaulted) {
                const auto fallback = target.formal_defaults.find(formal.name);
                if (fallback == target.formal_defaults.end())
                    fail(name, "missing arguments for " + kind + " '" + name.text + "': '" + formal.name + "'");
                actual = fallback->second;
            }
            if (defaulted && inferred_clock_default(actual)) {
                if (!inference)
                    fail(name, "$inferred_clock requires a sampling event at this assertion call",
                         InputDiagnosticKind::Unsupported);
                actual = append_tokens({inference->edge, inference->clock});
                defaulted = false;
            }
            for (auto j = actual.first_token; j < actual.after_last_token; ++j) {
                const auto& token = tokens_[j];
                const bool member = j > actual.first_token &&
                    (tokens_[j - 1].text == "." || tokens_[j - 1].text == "::");
                const bool qualified = j + 1 < actual.after_last_token && tokens_[j + 1].text == "::";
                if (defaulted && !member && !qualified && std::any_of(target.formals.begin(), target.formals.end(),
                    [&](const auto& candidate) { return candidate.port.name == token.text; })) {
                    fail(token, kind + " default expressions that reference other formals are outside Event Mask",
                         InputDiagnosticKind::Unsupported);
                }
                if (kind_of_formal == SvaFormalKind::Sequence &&
                    (token.text == "|->" || token.text == "|=>" || token.text == "implies" ||
                     token.text == "until" || token.text == "until_with"))
                    fail(token, "sequence actual requires a sequence expression",
                         InputDiagnosticKind::Unsupported);
                if (kind_of_formal == SvaFormalKind::Packed &&
                    (token.text == "$past" || is_sampled_value_function(token.text) ||
                    token.text == "first_match" || token.text == "##" || token.text == "@"))
                    fail(token, kind + " packed actual arguments require ordinary expressions in Event Mask",
                         InputDiagnosticKind::Unsupported);
            }
            if (kind_of_formal == SvaFormalKind::Event) {
                const Token port_name{TokenKind::Identifier, formal.name, formal.location};
                bindings.events.emplace(formal.name, bind_sva_event(actual, !generated || defaulted, port_name));
                continue;
            }
            if (kind_of_formal == SvaFormalKind::Property) {
                const Token port_name{TokenKind::Identifier, formal.name, formal.location};
                auto value = bind_sva_property(actual, defaulted, port_name, generated,
                                               bindings.sequences, property_path, inference);
                bindings.properties.emplace(formal.name, std::move(value));
                continue;
            }
            const auto body = [&] {
                if constexpr (std::is_same_v<Declaration, SequenceDeclarationSyntax>) return target.body;
                else return target.sequence;
            }();
            const bool untyped = kind_of_formal == SvaFormalKind::Untyped;
            const bool endpoint = untyped && uses_sva_sequence_method(body, formal.name);
            const bool temporal = kind_of_formal == SvaFormalKind::Sequence || endpoint;
            if (untyped) {
                actual = unwrap_sva_parentheses(actual);
                if (actual.first_token == actual.after_last_token)
                    fail(name, "untyped actual requires an expression");
                if (generated && defaulted) {
                    std::vector<Token> source(tokens_.begin() + actual.first_token,
                                              tokens_.begin() + actual.after_last_token);
                    for (auto& token : source) token.property_declaration_scope = true;
                    actual = append_tokens(source);
                }
                auto value = SvaUntypedActual{actual, {}, {}};
                if (untyped_property_actual(actual))
                    value.property = bind_sva_property(actual, false, name, generated,
                                                       bindings.sequences, property_path, inference);
                bindings.untyped.emplace(formal.name, std::move(value));
                if (!endpoint) continue;
            }
            auto alias = (temporal ? "__q3a_sequence_actual_" : "__q3a_property_arg_") +
                std::to_string(tokens_.size());
            const auto declared = [&](const auto& list) {
                return std::any_of(list.begin(), list.end(), [&](const auto& item) { return item.name == alias; });
            };
            while (declared(current_module_.signals) || declared(current_module_.ports) ||
                   declared(current_module_.localparams) || declared(current_module_.parameters) ||
                   (temporal && (declared(current_module_.sequence_declarations) ||
                                 declared(current_module_.property_declarations))))
                alias += '_';
            if (endpoint) bindings.untyped.at(formal.name).endpoint_alias = alias;
            else bindings.names.emplace(formal.name, alias);
            if (temporal) {
                std::vector<Token> source(tokens_.begin() + actual.first_token,
                                          tokens_.begin() + actual.after_last_token);
                if (!generated || defaulted)
                    for (auto& token : source) token.property_declaration_scope = true;
                bindings.sequences.push_back({std::move(alias), formal.location, append_tokens(source)});
                continue;
            }
            PackedType type{formal.type, formal.is_signed, formal.packed_range, std::nullopt,
                            {}, formal.additional_packed_ranges};
            if (generated && !local_declaration) capture_type_bounds(type, formal.location, 0, tokens_.size(), true);
            std::vector<ParameterSyntax> local_type_queries;
            auto cast = spelling(alias, name.location, TokenKind::Identifier);
            cast.packed_cast = std::make_shared<PackedCastType>(PackedCastType{
                register_type_width_query(type, formal.location, tokens_.size(), true, 0, {},
                    local_declaration ? &local_type_queries : nullptr),
                std::nullopt, type.is_signed, {}});
            std::vector<Token> source{std::move(cast), spelling("'", name.location), spelling("(", name.location)};
            for (auto j = actual.first_token; j < actual.after_last_token; ++j) {
                auto token = tokens_[j];
                if (generated && defaulted && !local_declaration) token.property_declaration_scope = true;
                source.push_back(std::move(token));
            }
            source.push_back(spelling(")", name.location));
            const auto value = append_tokens(source);
            const auto destination = append_tokens({spelling(alias, name.location, TokenKind::Identifier)});
            SignalSyntax signal{std::move(alias), formal.location, formal.type, formal.is_signed,
                std::move(type.range), std::nullopt, {}, false, std::move(type.additional_ranges)};
            ContinuousAssignmentSyntax assignment{destination, value, name.location};
            if (generated) {
                GenerateSyntax node;
                node.location = name.location;
                node.first_token = destination.first_token;
                node.after_last_token = destination.after_last_token;
                node.declarations.push_back(std::move(signal));
                node.constants = std::move(local_type_queries);
                node.assignment = std::move(assignment);
                generated->body.push_back(std::move(node));
            } else {
                current_module_.signals.push_back(std::move(signal));
                current_module_.continuous_assignments.push_back(std::move(assignment));
            }
        }
        return bindings;
    }

    ExpressionSpan substitute_sva_arguments(ExpressionSpan expression,
        const SvaArgumentBindings& bindings, bool generated, bool module_aliases = false) {
        std::vector<Token> expanded;
        for (auto i = expression.first_token; i < expression.after_last_token; ++i) {
            auto token = tokens_[i];
            const auto binding = bindings.names.find(token.text);
            const bool member = i > expression.first_token &&
                (tokens_[i - 1].text == "." || tokens_[i - 1].text == "::");
            if (!member && token.kind == TokenKind::Identifier) {
                if (const auto untyped = bindings.untyped.find(token.text); untyped != bindings.untyped.end()) {
                    const auto& actual = untyped->second;
                    if (!actual.endpoint_alias.empty() &&
                        uses_sva_sequence_method({i, std::min(i + 5, expression.after_last_token)}, token.text)) {
                        token.text = actual.endpoint_alias;
                        token.property_declaration_scope = module_aliases;
                        expanded.push_back(std::move(token));
                    } else if (!actual.property.empty()) {
                        expanded.insert(expanded.end(), actual.property.begin(), actual.property.end());
                    } else {
                        const auto first = actual.expression.first_token;
                        const auto last = actual.expression.after_last_token;
                        const bool edge = tokens_[first].text == "posedge" || tokens_[first].text == "negedge";
                        const bool group = last - first > 1 && !edge;
                        if (group) expanded.push_back({TokenKind::Symbol, "(", token.location});
                        expanded.insert(expanded.end(), tokens_.begin() + first, tokens_.begin() + last);
                        if (group) expanded.push_back({TokenKind::Symbol, ")", token.location});
                    }
                    if (expanded.size() > 10000)
                        fail(token, "assertion specialization exceeds 10000 tokens", InputDiagnosticKind::Unsupported);
                    continue;
                }
                if (const auto property = bindings.properties.find(token.text); property != bindings.properties.end()) {
                    if (expanded.size() + property->second.size() > 10000)
                        fail(token, "property specialization exceeds 10000 tokens", InputDiagnosticKind::Unsupported);
                    expanded.insert(expanded.end(), property->second.begin(), property->second.end());
                    continue;
                }
                if (const auto event = bindings.events.find(token.text); event != bindings.events.end()) {
                    if (i > expression.first_token &&
                        (tokens_[i - 1].text == "posedge" || tokens_[i - 1].text == "negedge"))
                        fail(token, "an event formal already specifies its edge", InputDiagnosticKind::Unsupported);
                    expanded.push_back(event->second.edge);
                    expanded.push_back(event->second.clock);
                    continue;
                }
            }
            if (!member && binding != bindings.names.end() && token.kind == TokenKind::Identifier) {
                token.text = binding->second;
                token.property_declaration_scope = module_aliases;
            } else if (generated) {
                token.property_declaration_scope = true;
            }
            expanded.push_back(std::move(token));
        }
        return append_tokens(expanded);
    }

    struct LocalLivenessProperty {
        GenerateSyntax* declaration;
        const std::set<std::string>* values;
        const std::set<std::string>* assertions;
    };

    std::string capture_liveness_value(GenerateSyntax& owner, const std::string& name) {
        if (owner.body.empty()) {
            GenerateSyntax captures;
            captures.kind = GenerateKind::Let;
            captures.first_token = owner.first_token;
            captures.location = owner.location;
            owner.body.push_back(std::move(captures));
        }
        auto& captures = owner.body.front().body;
        if (std::none_of(captures.begin(), captures.end(), [&](const auto& entry) {
                return entry.variable == name;
            })) {
            GenerateSyntax value;
            value.variable = name;
            captures.push_back(std::move(value));
        }
        return std::string(let_capture_prefix) + std::to_string(owner.first_token) + "/" + name;
    }

    PropertyDeclarationSyntax capture_liveness_declaration(const LocalLivenessProperty& binding) {
        auto& owner = *binding.declaration;
        auto captured = *owner.property_declaration;
        const auto capture_expression = [&](ExpressionSpan span, bool property_body) {
            std::vector<Token> rewritten;
            for (auto i = span.first_token; i < span.after_last_token; ++i) {
                auto token = tokens_[i];
                const bool qualified = (i > span.first_token &&
                    (tokens_[i - 1].text == "." || tokens_[i - 1].text == "::")) ||
                    (i + 1 < span.after_last_token && tokens_[i + 1].text == "::");
                if (token.kind == TokenKind::Identifier && !qualified && !token.property_declaration_scope &&
                    std::none_of(captured.formals.begin(), captured.formals.end(), [&](const auto& formal) {
                        return formal.port.name == token.text;
                    })) {
                    if (binding.values->count(token.text)) {
                        token.text = capture_liveness_value(owner, token.text);
                    } else if (property_body && binding.assertions->count(token.text)) {
                        token.text = std::string(liveness_lexical_prefix) + std::to_string(owner.first_token) +
                            "/" + token.text;
                    } else {
                        token.property_declaration_scope = true;
                    }
                }
                rewritten.push_back(std::move(token));
            }
            return append_tokens(rewritten);
        };
        captured.sequence = capture_expression(captured.sequence, true);
        for (auto& [name, span] : captured.formal_defaults)
            span = capture_expression(span, false);
        for (auto& formal : captured.formals) {
            auto& port = formal.port;
            PackedType type{port.type, port.is_signed, port.packed_range, std::nullopt, {},
                            port.additional_packed_ranges};
            capture_type_bounds(type, port.location, 0, tokens_.size(), true, &owner.constants);
            port.packed_range = std::move(type.range);
            port.additional_packed_ranges = std::move(type.additional_ranges);
        }
        if (captured.disable_iff) captured.disable_iff = capture_expression(*captured.disable_iff, false);
        return captured;
    }

    std::vector<SequenceDeclarationSyntax> specialize_property_call(PropertyCheckSyntax& check, GenerateSyntax* generated,
        std::optional<ExpressionSpan> default_disable, const InferredClock& inference,
        const std::set<std::string>& caller_clock_declarations,
        const PropertyDeclarationSyntax* local_target = nullptr,
        const LocalLivenessProperty* enclosing_target = nullptr) {
        if (!check.sequence) return {};
        const auto span = unwrap_sva_parentheses(*check.sequence);
        const auto length = span.after_last_token - span.first_token;
        if (length == 0 || (length != 1 && (length < 3 || tokens_[span.first_token + 1].text != "(" ||
            sva_call_after(span.first_token + 1, span.after_last_token) != span.after_last_token))) return {};
        const auto name = tokens_[span.first_token];
        const auto* target = local_target;
        if (!target) {
            const auto found = std::find_if(current_module_.property_declarations.begin(),
                current_module_.property_declarations.end(), [&](const auto& declared) {
                    return declared.name == name.text;
                });
            if (found == current_module_.property_declarations.end()) return {};
            target = &*found;
        }
        if (target->formals.empty() && !caller_clock_declarations.count(target->name)) return {};
        const auto unsupported = [&](const std::string& reason) {
            fail(name, reason, InputDiagnosticKind::Unsupported);
        };
        const bool liveness = profile_ == SyntaxProfile::LivenessDevelopment;
        if (!target->locals.empty()) unsupported(liveness
            ? "parameterized liveness properties do not support local variables"
            : "parameterized properties with local variables are outside Event Mask");
        std::optional<PropertyDeclarationSyntax> captured;
        if (enclosing_target) {
            captured = capture_liveness_declaration(*enclosing_target);
            target = &*captured;
        }
        const auto arguments = length == 1
            ? ExpressionSpan{span.after_last_token, span.after_last_token}
            : ExpressionSpan{span.first_token + 2, span.after_last_token - 1};
        auto bindings = bind_sva_arguments(name, arguments, *target, "property", generated, {name.text}, inference,
                                           local_target != nullptr);
        const auto event = sva_property_event(*target, bindings, name);
        if (event) {
            const bool falling = event->edge.text == "negedge";
            if (check.clock && (*check.clock != event->clock.text || check.falling_edge != falling))
                unsupported("parameterized property call specifies conflicting sampling clocks");
            const bool declared = enclosing_target || (!local_target && event->clock.property_declaration_scope);
            check.require_caller_clock_match = generated && declared && check.clock.has_value();
            check.clock = event->clock.text;
            check.falling_edge = falling;
            if (enclosing_target) {
                auto& owner = *enclosing_target->declaration;
                owner.assertion_default = true;
                check.default_clock_token = owner.first_token;
            } else if (generated && declared) {
                check.default_clock_token = current_module_.first_token;
            }
        }
        const bool local_disable = target->disable_iff && (!default_disable ||
            target->disable_iff->first_token != default_disable->first_token);
        if (check.disable_iff && local_disable)
            unsupported("parameterized property call specifies two disable iff guards");
        if (!check.disable_iff) {
            check.disable_iff = target->disable_iff;
            if (generated && !local_target && check.disable_iff && !local_disable)
                check.default_disable_token = current_module_.first_token;
        }

        const bool module_binding = generated && !local_target;
        const auto body = substitute_sva_arguments(target->sequence, bindings, module_binding);
        check.sequence = liveness ? body : append_tokens(expand_sva_property_references(
            body, generated, bindings.sequences, {name.text}, event ? event : inference));
        check.property_reference.reset();
        if (local_disable)
            check.disable_iff = substitute_sva_arguments(*target->disable_iff, bindings, module_binding);
        return std::move(bindings.sequences);
    }

    void specialize_liveness_property_checks() {
        const std::set<std::string> caller_clock_declarations;
        std::vector<PropertyDeclarationSyntax> instances;
        struct OperandBinding {
            const PropertyDeclarationSyntax* declaration = nullptr;
            const LocalLivenessProperty* local = nullptr;
            const LocalLivenessProperty* enclosing = nullptr;
        };
        const auto lookup_module = [&](const Token& name) -> OperandBinding {
            const auto found = std::find_if(current_module_.property_declarations.begin(),
                current_module_.property_declarations.end(), [&](const auto& property) {
                    return property.name == name.text;
                });
            return found == current_module_.property_declarations.end() ? OperandBinding{} : OperandBinding{&*found};
        };
        const auto specialize_operands = [&](ExpressionSpan span, GenerateSyntax* site, const auto& lookup) {
            std::set<const PropertyDeclarationSyntax*> active;
            unsigned count = 0;
            const auto expand = [&](const auto& self, ExpressionSpan body) -> ExpressionSpan {
                std::vector<Token> expanded;
                bool changed = false;
                for (auto i = body.first_token; i < body.after_last_token; ++i) {
                    auto name = tokens_[i];
                    const auto binding = name.kind == TokenKind::Identifier && (i == body.first_token ||
                        (tokens_[i - 1].text != "." && tokens_[i - 1].text != "::"))
                        ? lookup(name) : OperandBinding{};
                    if (!binding.declaration || binding.declaration->formals.empty()) {
                        expanded.push_back(std::move(name));
                        continue;
                    }
                    auto after = i + 1;
                    if (after < body.after_last_token && tokens_[after].text == "(") {
                        const auto closing = sva_call_after(after, body.after_last_token);
                        if (!closing) fail(name, "unterminated liveness property call");
                        after = *closing;
                    }
                    if (++count > 128 || active.size() >= 32 || !active.insert(binding.declaration).second)
                        fail(name, "recursive or excessively nested parameterized liveness property '" + name.text + "'",
                             InputDiagnosticKind::Unsupported);
                    PropertyCheckSyntax selection;
                    selection.location = name.location;
                    selection.sequence = ExpressionSpan{i, after};
                    specialize_property_call(selection, site, std::nullopt, std::nullopt, caller_clock_declarations,
                        binding.local ? binding.declaration : nullptr, binding.enclosing);
                    const auto sequence = self(self, *selection.sequence);
                    active.erase(binding.declaration);
                    // A parameterless declaration keeps the existing named
                    // property clock checks and temporal lowering.
                    const auto token = tokens_.size();
                    name.text = "@q3a.liveness-property/" + std::to_string(token);
                    name.property_declaration_scope = !site;
                    auto clock = selection.clock.value_or("");
                    if (site && selection.default_clock_token && !clock.empty()) {
                        clock = binding.enclosing
                            ? capture_liveness_value(*binding.enclosing->declaration, clock)
                            : "@q3a.module-clock/" + clock;
                    }
                    PropertyDeclarationSyntax instance{name.text, name.location, std::move(clock), sequence,
                                                       selection.disable_iff, selection.falling_edge};
                    if (site) {
                        GenerateSyntax node;
                        node.location = name.location;
                        node.first_token = append_tokens({name}).first_token;
                        node.after_last_token = node.first_token + 1;
                        node.property_declaration = std::move(instance);
                        site->body.push_back(std::move(node));
                    } else {
                        // Reserve a token even when all nested arguments are defaulted.
                        append_tokens({name});
                        instances.push_back(std::move(instance));
                    }
                    expanded.push_back(std::move(name));
                    i = after - 1;
                    changed = true;
                }
                if (changed && expanded.size() > 10000)
                    fail(tokens_[body.first_token], "liveness property specialization exceeds 10000 tokens",
                         InputDiagnosticKind::Unsupported);
                return changed ? append_tokens(expanded) : body;
            };
            return expand(expand, span);
        };
        for (auto& check : current_module_.property_checks) {
            specialize_property_call(check, nullptr, std::nullopt, std::nullopt, caller_clock_declarations);
            if (!check.sequence) continue;
            if (!check.property_reference) {
                check.sequence = specialize_operands(*check.sequence, nullptr, lookup_module);
                continue;
            }
            const auto span = *check.sequence;
            if (span.after_last_token - span.first_token > 3)
                fail(tokens_[span.first_token], "named liveness property arguments require a packed formal declaration",
                     InputDiagnosticKind::Unsupported);
            check.sequence.reset();
        }
        for (auto& declaration : current_module_.property_declarations)
            if (declaration.formals.empty())
                declaration.sequence = specialize_operands(declaration.sequence, nullptr, lookup_module);
        current_module_.property_declarations.insert(current_module_.property_declarations.end(),
            std::make_move_iterator(instances.begin()), std::make_move_iterator(instances.end()));
        const auto introduces_scope = [](const GenerateSyntax& item) {
            return item.kind == GenerateKind::Block || item.kind == GenerateKind::Loop;
        };
        const auto collect_names = [&](const auto& self, const std::vector<GenerateSyntax>& items,
                                       std::set<std::string>& assertions, std::set<std::string>& values) -> void {
            // A conditional declaration can shadow an enclosing name before
            // its branch is selected. Leave ambiguous references to elaboration.
            for (const auto& item : items) {
                if (introduces_scope(item)) continue;
                if (item.property_declaration) assertions.insert(item.property_declaration->name);
                if (item.sequence_declaration) assertions.insert(item.sequence_declaration->name);
                for (const auto& signal : item.declarations) values.insert(signal.name);
                for (const auto& parameter : item.constants) values.insert(parameter.name);
                self(self, item.body, assertions, values);
                self(self, item.else_body, assertions, values);
            }
        };
        using LocalProperties = std::map<std::string, LocalLivenessProperty, std::less<>>;
        std::map<std::size_t, const LocalProperties*> active_binding_scopes;
        const auto specialize_generated = [&](const auto& self, GenerateSyntax& item,
            const std::set<std::string>& inherited_assertions, const std::set<std::string>& inherited_values,
            const LocalProperties& enclosing_properties, const std::set<std::string>* lexical_scope) -> void {
            std::set<std::string> local_assertions, local_values;
            const auto* assertions = &inherited_assertions;
            const auto* values = &inherited_values;
            LocalProperties local_properties;
            const auto* properties = &enclosing_properties;
            if (introduces_scope(item)) {
                collect_names(collect_names, item.body, local_assertions, local_values);
                collect_names(collect_names, item.else_body, local_assertions, local_values);
                if (item.kind == GenerateKind::Loop) local_values.insert(item.variable);
                for (const auto& [name, binding] : enclosing_properties)
                    if (!local_assertions.count(name) && !local_values.count(name))
                        local_properties.emplace(name, binding);
                for (const auto& name : inherited_assertions)
                    if (!local_values.count(name)) local_assertions.insert(name);
                for (const auto& name : inherited_values)
                    if (!local_assertions.count(name)) local_values.insert(name);
                assertions = &local_assertions;
                values = lexical_scope = &local_values;
                for (auto& child : item.body) {
                    if (child.property_declaration)
                        local_properties.emplace(child.property_declaration->name,
                            LocalLivenessProperty{&child, values, assertions});
                }
                properties = &local_properties;
                for (auto& child : item.body)
                    if (child.property_declaration)
                        active_binding_scopes.emplace(child.first_token, properties);
            }
            const auto lookup = [&](const Token& name) -> OperandBinding {
                if (name.property_declaration_scope) return lookup_module(name);
                const auto anchored = liveness_lexical_name(name.text);
                const auto* lookup_properties = properties;
                auto spelling = std::string_view(name.text);
                if (anchored) {
                    const auto owner = active_binding_scopes.find(anchored->first);
                    if (owner == active_binding_scopes.end())
                        fail(name, "liveness assertion declaration scope is unavailable");
                    lookup_properties = owner->second;
                    spelling = anchored->second;
                }
                const auto target = lookup_properties->find(spelling);
                if (target != lookup_properties->end()) {
                    const auto& binding = target->second;
                    return {&*binding.declaration->property_declaration, &binding,
                            binding.values == lexical_scope ? nullptr : &binding};
                }
                if (anchored) return {};
                return assertions->count(name.text) || values->count(name.text) ? OperandBinding{} : lookup_module(name);
            };
            if (item.property_check && item.property_check->sequence) {
                auto& check = *item.property_check;
                const auto span = unwrap_sva_parentheses(*check.sequence);
                if (span.first_token < span.after_last_token) {
                    const auto binding = lookup(tokens_[span.first_token]);
                    if (binding.declaration)
                        specialize_property_call(check, &item, std::nullopt, std::nullopt, caller_clock_declarations,
                            binding.local ? binding.declaration : nullptr, binding.enclosing);
                }
                if (!check.property_reference)
                    check.sequence = specialize_operands(*check.sequence, &item, lookup);
            } else if (item.property_declaration && item.property_declaration->formals.empty() &&
                       item.property_declaration->name.rfind("@q3a.liveness-property/", 0) != 0) {
                item.property_declaration->sequence =
                    specialize_operands(item.property_declaration->sequence, &item, lookup);
            }
            for (auto& child : item.body) self(self, child, *assertions, *values, *properties, lexical_scope);
            for (auto& child : item.else_body) self(self, child, *assertions, *values, *properties, lexical_scope);
            if (introduces_scope(item)) {
                for (const auto& child : item.body)
                    if (child.property_declaration) active_binding_scopes.erase(child.first_token);
            }
        };
        std::set<std::string> outer_assertions, outer_values;
        collect_names(collect_names, current_module_.generate_items, outer_assertions, outer_values);
        for (auto& item : current_module_.generate_items)
            specialize_generated(specialize_generated, item, outer_assertions, outer_values, {}, nullptr);
    }

    struct SequenceCallSite {
        PropertyCheckSyntax* check;
        GenerateSyntax* aliases;
        std::optional<AssertionClock> default_clock;
        InferredClock inference;
        std::vector<SequenceDeclarationSyntax> actual_sequences;
    };

    std::set<std::string> sva_caller_clock_declarations() const {
        std::set<std::string> dependent;
        std::vector<std::pair<std::string_view, ExpressionSpan>> bodies;
        const auto remember = [&](const auto& declaration, ExpressionSpan body) {
            if (std::any_of(declaration.formal_defaults.begin(), declaration.formal_defaults.end(),
                    [&](const auto& fallback) { return inferred_clock_default(fallback.second); }))
                dependent.insert(declaration.name);
            bodies.emplace_back(declaration.name, body);
        };
        for (const auto& sequence : current_module_.sequence_declarations) remember(sequence, sequence.body);
        for (const auto& property : current_module_.property_declarations) remember(property, property.sequence);
        if (dependent.empty()) return dependent;

        // Parameterless wrappers can depend on the clock of the enclosing call.
        bool added;
        do {
            added = false;
            for (const auto& [name, span] : bodies) {
                const std::string declaration(name);
                if (dependent.count(declaration)) continue;
                for (auto i = span.first_token; i < span.after_last_token; ++i) {
                    const auto& token = tokens_[i];
                    if (token.kind == TokenKind::Identifier && dependent.count(token.text) &&
                        (i == span.first_token || (tokens_[i - 1].text != "." && tokens_[i - 1].text != "::"))) {
                        dependent.insert(declaration);
                        added = true;
                        break;
                    }
                }
            }
        } while (added);
        return dependent;
    }

    void specialize_sequence_calls(std::vector<SequenceCallSite>& sites,
                                   const std::set<std::string>& caller_clock_declarations) {
        std::map<std::string, const SequenceDeclarationSyntax*> declarations;
        for (const auto& sequence : current_module_.sequence_declarations)
            if (!sequence.formals.empty() || caller_clock_declarations.count(sequence.name))
                declarations.emplace(sequence.name, &sequence);
        if (declarations.empty() && std::none_of(sites.begin(), sites.end(),
                [](const auto& site) { return !site.actual_sequences.empty(); })) return;
        std::vector<SequenceDeclarationSyntax> instances;
        using Instances = std::map<std::vector<std::string>, std::string>;
        Instances module_instances;
        std::set<std::string> active;
        const auto expand = [&](const auto& self, ExpressionSpan span, bool has_locals,
                                GenerateSyntax* generated, Instances& instantiated,
                                const InferredClock& inference, std::size_t depth = 0) -> ExpressionSpan {
            if (depth >= 128)
                fail(tokens_[span.first_token], "sequence specialization nesting exceeds 128");
            std::vector<Token> expanded;
            bool changed = false;
            SvaClockFlow flow{inference};
            for (auto i = span.first_token; i < span.after_last_token; ++i) {
                if (advance_sva_clock(flow, i, span.after_last_token, expanded)) continue;
                const auto name = tokens_[i];
                if (name.kind != TokenKind::Identifier ||
                    (i != span.first_token && (tokens_[i - 1].text == "." || tokens_[i - 1].text == "::"))) {
                    expanded.push_back(name);
                    continue;
                }
                const auto found = declarations.find(name.text);
                if (found == declarations.end()) {
                    expanded.push_back(name);
                    continue;
                }
                auto after = i + 1;
                ExpressionSpan arguments{after, after};
                if (after < span.after_last_token && tokens_[after].text == "(") {
                    std::size_t depth = 1;
                    arguments.first_token = ++after;
                    for (; after < span.after_last_token; ++after) {
                        if (tokens_[after].text == "(") ++depth;
                        if (tokens_[after].text == ")" && --depth == 0) break;
                    }
                    arguments.after_last_token = after;
                    if (after < span.after_last_token) ++after;
                }
                const auto& target = *found->second;
                if (has_locals || !target.locals.empty())
                    fail(name, "parameterized sequence calls with local variables are outside Event Mask",
                         InputDiagnosticKind::Unsupported);
                std::vector<std::string> key{name.text};
                if (flow.current) {
                    key.push_back(flow.current->edge.text);
                    const auto& clock = flow.current->clock;
                    key.push_back((clock.property_declaration_scope ? "D" : "C") + clock.text);
                }
                for (auto j = arguments.first_token; j < arguments.after_last_token; ++j) {
                    const auto& argument = tokens_[j];
                    key.push_back((argument.property_declaration_scope ? "D" : "C") + argument.text);
                }
                if (const auto cached = instantiated.find(key); cached != instantiated.end()) {
                    auto instance = name;
                    instance.text = cached->second;
                    expanded.push_back(std::move(instance));
                    i = after - 1;
                    changed = true;
                    continue;
                }
                if (active.count(name.text))
                    fail(name, "recursive sequence call '" + name.text + "'");
                auto bindings = bind_sva_arguments(name, arguments, target, "sequence", generated, {}, flow.current);
                for (auto& actual : bindings.sequences) {
                    actual.body = self(self, actual.body, false, generated, instantiated, flow.current, depth + 1);
                    instances.push_back(std::move(actual));
                }
                active.insert(name.text);
                auto body = substitute_sva_arguments(target.body, bindings, false, generated == nullptr);
                body = self(self, body, false, generated, instantiated, flow.current, depth + 1);
                if (instances.size() >= 10000)
                    fail(name, "sequence specialization exceeds 10000 instances");
                auto instance = name;
                instance.text = "__q3a_sequence_instance_" + std::to_string(tokens_.size());
                const auto declared = [&](const auto& list) {
                    return std::any_of(list.begin(), list.end(), [&](const auto& item) {
                        return item.name == instance.text;
                    });
                };
                while (declared(current_module_.sequence_declarations) ||
                       declared(current_module_.property_declarations) || declared(current_module_.signals) ||
                       declared(current_module_.ports) || declared(current_module_.parameters) ||
                       declared(current_module_.localparams))
                    instance.text += '_';
                instances.push_back({instance.text, target.location, body});
                instantiated.emplace(std::move(key), instance.text);
                active.erase(name.text);
                expanded.push_back(std::move(instance));
                i = after - 1;
                changed = true;
            }
            return changed ? append_tokens(expanded) : span;
        };
        for (auto& sequence : current_module_.sequence_declarations)
            if (sequence.formals.empty() && !caller_clock_declarations.count(sequence.name))
                sequence.body = expand(expand, sequence.body, !sequence.locals.empty(), nullptr, module_instances, std::nullopt);
        for (auto& property : current_module_.property_declarations) {
            if (!property.formals.empty() || caller_clock_declarations.count(property.name)) continue;
            InferredClock event;
            if (!property.clock.empty())
                event.emplace(SvaEventActual{
                    {TokenKind::Identifier, property.falling_edge ? "negedge" : "posedge", property.location},
                    {TokenKind::Identifier, property.clock, property.location}});
            property.sequence = expand(expand, property.sequence, !property.locals.empty(), nullptr, module_instances, event);
        }
        for (auto& site : sites) {
            Instances local_instances;
            auto& cache = site.aliases ? local_instances : module_instances;
            for (auto& actual : site.actual_sequences) {
                actual.body = expand(expand, actual.body, false, site.aliases, cache, site.inference);
                instances.push_back(std::move(actual));
            }
            site.check->sequence = expand(expand, *site.check->sequence, false, site.aliases, cache, site.inference);
        }
        current_module_.sequence_declarations.insert(current_module_.sequence_declarations.end(),
            std::make_move_iterator(instances.begin()), std::make_move_iterator(instances.end()));
    }

    std::optional<AssertionClock> sequence_instance_clock(ExpressionSpan instance) const {
        std::set<std::string> visited;
        for (;;) {
            instance = unwrap_sva_parentheses(instance);
            if (instance.first_token == instance.after_last_token) return std::nullopt;
            const auto first_token = instance.first_token;
            if (instance.after_last_token - first_token > 7 &&
                tokens_[first_token].text == "$q3a_property_actual" && tokens_[first_token + 2].text == "@" &&
                tokens_[first_token + 3].text == "(" && tokens_[first_token + 6].text == ")" &&
                (tokens_[first_token + 4].text == "posedge" || tokens_[first_token + 4].text == "negedge")) {
                const auto& signal = tokens_[first_token + 5];
                return AssertionClock{signal.text, tokens_[first_token + 4].text == "negedge",
                    signal.property_declaration_scope ? std::optional{current_module_.first_token} : std::nullopt};
            }
            const auto size = instance.after_last_token - instance.first_token;
            const auto first = instance.first_token;
            if (size != 1 && (size != 3 || tokens_[first + 1].text != "(" ||
                              tokens_[first + 2].text != ")")) return std::nullopt;
            const auto& name = tokens_[first];
            const auto named = std::find_if(current_module_.sequence_declarations.begin(),
                current_module_.sequence_declarations.end(), [&](const auto& sequence) {
                    return sequence.name == name.text;
                });
            if (named == current_module_.sequence_declarations.end() || !visited.insert(name.text).second)
                return std::nullopt;
            instance = unwrap_sva_parentheses(named->body);
            const auto clock = instance.first_token;
            if (instance.after_last_token - clock > 5 && tokens_[clock].text == "@" &&
                tokens_[clock + 1].text == "(" && tokens_[clock + 4].text == ")" &&
                (tokens_[clock + 2].text == "posedge" || tokens_[clock + 2].text == "negedge")) {
                const auto& signal = tokens_[clock + 3];
                return AssertionClock{signal.text, tokens_[clock + 2].text == "negedge",
                    signal.property_declaration_scope ? std::optional{current_module_.first_token} : std::nullopt};
            }
        }
    }

    void resolve_module_assertion_defaults() {
        struct EffectiveDefaults {
            std::optional<AssertionClock> clock;
            std::optional<ExpressionSpan> disable;
            std::optional<std::size_t> disable_token;
        };
        std::vector<const AssertionDefaults*> scopes{&module_assertion_defaults_};
        const auto resolve = [&](const AssertionDefaults& scope, EffectiveDefaults effective) {
            if (scope.event) {
                effective.clock = scope.event;
            } else if (scope.default_clocking) {
                const auto& name = *scope.default_clocking;
                const auto found = std::find_if(scopes.rbegin(), scopes.rend(), [&](const auto* candidate) {
                    return candidate->clocks.count(name.text) != 0;
                });
                if (found == scopes.rend()) fail(name, "unknown default clocking block '" + name.text + "'");
                effective.clock = (*found)->clocks.at(name.text);
            }
            if (scope.disable) {
                effective.disable = scope.disable;
                effective.disable_token = scope.disable_token;
            }
            return effective;
        };
        const auto module = resolve(module_assertion_defaults_, {});
        current_module_.default_assertion_clock = module.clock;
        if (module.disable) current_module_.assertion_disable_expressions.emplace(*module.disable_token, *module.disable);
        const auto bind_defaults = [](InstanceSyntax& instance, const EffectiveDefaults& defaults) {
            instance.default_assertion_clock = defaults.clock;
            instance.default_disable_token = defaults.disable_token;
        };
        for (auto& instance : current_module_.instances) bind_defaults(instance, module);
        for (auto& property : current_module_.property_declarations) {
            if (property.clock.empty() && module.clock) {
                property.clock = module.clock->signal;
                property.falling_edge = module.clock->falling;
                property.clock_from_module_default = true;
            }
            if (!property.disable_iff) property.disable_iff = module.disable;
        }

        const auto caller_clock_declarations = sva_caller_clock_declarations();
        std::vector<SequenceCallSite> sites;
        const auto apply = [&](PropertyCheckSyntax& check, const EffectiveDefaults& defaults,
                               GenerateSyntax* generated_item, bool in_block) {
            if (check.property_reference && check.sequence) {
                // A bare identifier can denote a property or a Boolean signal.
                const auto target = std::find_if(current_module_.property_declarations.begin(),
                    current_module_.property_declarations.end(), [&](const auto& declared) {
                        return declared.name == *check.property_reference;
                    });
                const bool specialize_call = target != current_module_.property_declarations.end() &&
                    (!target->formals.empty() || caller_clock_declarations.count(target->name));
                if (!specialize_call) {
                    const bool named_sequence = std::any_of(
                        current_module_.sequence_declarations.begin(), current_module_.sequence_declarations.end(),
                        [&](const auto& declared) { return declared.name == *check.property_reference; });
                    if (target != current_module_.property_declarations.end() || (!defaults.clock && !named_sequence))
                        check.sequence.reset();
                    else
                        check.property_reference.reset();
                }
            }
            const auto inference = inference_at_check(check, defaults.clock);
            auto actual_sequences = specialize_property_call(
                check, in_block ? generated_item : nullptr, module.disable, inference, caller_clock_declarations);
            if (generated_item && !check.sequence) {
                throw ParseError(check.location, "generated property check requires an inline property",
                                 InputDiagnosticKind::Unsupported);
            }
            if (!check.sequence) return;
            sites.push_back({&check, generated_item, defaults.clock, inference_at_check(check, defaults.clock),
                             std::move(actual_sequences)});
            if (!check.disable_iff) {
                check.disable_iff = defaults.disable;
                check.default_disable_token = defaults.disable_token;
            }
        };
        for (auto& check : current_module_.property_checks) apply(check, module, nullptr, false);
        const auto inherit = [&](const auto& self, GenerateSyntax& item, EffectiveDefaults defaults,
                                 bool in_block) -> void {
            in_block |= item.kind == GenerateKind::Block || item.kind == GenerateKind::Loop;
            const auto local = item.kind == GenerateKind::Block
                ? generated_assertion_defaults_.find(item.first_token) : generated_assertion_defaults_.end();
            if (local != generated_assertion_defaults_.end()) {
                scopes.push_back(&local->second);
                defaults = resolve(local->second, defaults);
                if (local->second.disable)
                    current_module_.assertion_disable_expressions.emplace(*local->second.disable_token,
                                                                         *local->second.disable);
            }
            if (item.property_check) apply(*item.property_check, defaults, &item, in_block);
            if (item.instance) bind_defaults(*item.instance, defaults);
            for (auto& child : item.body) self(self, child, defaults, in_block);
            for (auto& child : item.else_body) self(self, child, defaults, in_block);
            if (local != generated_assertion_defaults_.end()) scopes.pop_back();
        };
        for (auto& item : current_module_.generate_items) inherit(inherit, item, module, false);
        specialize_sequence_calls(sites, caller_clock_declarations);
        for (const auto& site : sites) {
            auto& check = *site.check;
            if (check.clock) continue;
            auto event = sequence_instance_clock(*check.sequence);
            if (!event) event = site.default_clock;
            if (!event) {
                throw ParseError(check.location, "inline property requires an explicit, declared or default sampling clock",
                                 InputDiagnosticKind::Unsupported);
            }
            check.clock = event->signal;
            check.falling_edge = event->falling;
            check.default_clock_token = event->declaration;
        }
    }

    void reject_unsupported_clocking_declaration() const {
        if (at("clocking") || ((at("default") || at("global")) && look().text == "clocking")) {
            const auto construct = at("clocking") ? std::string("clocking") : current().text + " clocking";
            fail(current(), construct + " declarations are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
    }

    std::optional<ExpressionSpan> parse_coverage_iff() {
        if (!accept("iff")) return std::nullopt;
        expect("(");
        auto condition = parse_expression_span();
        expect(")");
        return condition;
    }

    ExpressionSpan parse_coverage_value(bool wildcard) {
        if (wildcard && current().kind == TokenKind::Number) {
            const auto& text = current().text;
            const auto quote = text.find('\'');
            if (quote != std::string::npos && text.find_first_of("xXzZ?", quote + 1) != std::string::npos) {
                const auto first = index_;
                advance();
                return {first, index_};
            }
        }
        return parse_expression_span();
    }

    std::vector<CoverageRangeSyntax> parse_coverage_ranges(bool wildcard) {
        std::vector<CoverageRangeSyntax> ranges;
        do {
            if (accept("[")) {
                const auto lower = parse_coverage_value(wildcard);
                expect(":");
                ranges.push_back({lower, parse_coverage_value(wildcard)});
                expect("]");
            } else {
                ranges.push_back({parse_coverage_value(wildcard), std::nullopt});
            }
        } while (accept(","));
        return ranges;
    }

    std::vector<CoverageTransitionStepSyntax> parse_coverage_transition(bool wildcard) {
        expect("(");
        std::vector<CoverageTransitionStepSyntax> path;
        do {
            CoverageTransitionStepSyntax stage{parse_coverage_ranges(wildcard), std::nullopt};
            if (accept("[*")) {
                const auto first = parse_expression_span();
                std::optional<ExpressionSpan> last;
                if (accept(":")) {
                    if (at("$"))
                        fail(current(), "unbounded transition bin repetition is unsupported",
                             InputDiagnosticKind::Unsupported);
                    last = parse_expression_span();
                }
                expect("]");
                stage.repetition = CoverageRangeSyntax{first, last};
            } else if (at("[") && (look().text == "->" || look().text == "=")) {
                fail(current(), "transition bins currently support only bounded consecutive repetition",
                     InputDiagnosticKind::Unsupported);
            }
            path.push_back(std::move(stage));
        } while (accept("=>"));
        expect(")");
        if (path.size() == 1 && !path.front().repetition)
            fail(current(), "transition bin requires a transition operator or repetition");
        return path;
    }

    std::vector<CoverageCrossRangeSyntax> parse_cross_ranges() {
        expect("{");
        std::vector<CoverageCrossRangeSyntax> ranges;
        do {
            if (accept("[")) {
                auto lower = accept("$") ? std::nullopt : std::optional{parse_coverage_value(false)};
                expect(":");
                auto upper = accept("$") ? std::nullopt : std::optional{parse_coverage_value(false)};
                expect("]");
                ranges.push_back({lower, upper});
            } else {
                const auto value = parse_coverage_value(false);
                ranges.push_back({value, value});
            }
        } while (accept(","));
        expect("}");
        return ranges;
    }

    void parse_cross_matches(CoverageSelectionSyntax& node) {
        if (!accept("matches")) return;
        const bool parenthesized = accept("(");
        node.all_matches = accept("$");
        if (!node.all_matches) {
            const auto first = index_;
            parse_expression(parenthesized ? 0 : 3);
            node.minimum_matches = ExpressionSpan{first, index_};
        }
        if (parenthesized) expect(")");
    }

    void parse_cross_set(CoverageSelectionSyntax& node, const std::vector<std::string>& points) {
        if (accept("{")) {
            expect("}");
            return;
        }
        const auto first = index_;
        const auto entries = parse_assignment_pattern(first, 0, true);
        for (const auto& entry : entries) {
            if (entry.key || entry.key_expression || entry.value || entry.nested.size() != points.size())
                throw ParseError(entry.location, "cross set entries require a tuple with one value per coverpoint",
                                 InputDiagnosticKind::Unsupported);
            const bool named = entry.nested.front().key.has_value();
            std::vector<ExpressionSpan> values(points.size());
            for (std::size_t i = 0; i < points.size(); ++i) {
                const auto& field = entry.nested[i];
                if (!field.value || field.key.has_value() != named)
                    throw ParseError(field.location, "cross set tuple requires constant positional or named fields",
                                     InputDiagnosticKind::Unsupported);
                std::size_t axis = i;
                if (named) {
                    const auto found = std::find(points.begin(), points.end(), *field.key);
                    if (found == points.end() || values[found - points.begin()].after_last_token)
                        throw ParseError(field.location, "unknown or duplicate cross set tuple field '" + *field.key + "'");
                    axis = static_cast<std::size_t>(found - points.begin());
                }
                values[axis] = {field.value->first_token + first, field.value->after_last_token + first};
            }
            node.value_tuples.push_back(std::move(values));
        }
    }

    std::size_t parse_cross_selection(const CoverageCrossSyntax& cross,
        std::vector<CoverageSelectionSyntax>& nodes, unsigned depth = 0, int precedence = 0) {
        using Kind = CoverageSelectionKind;
        if (depth >= 64 || nodes.size() >= 4096)
            fail(current(), "cross selection expression exceeds its syntax limit", InputDiagnosticKind::Unsupported);
        const auto append = [&](CoverageSelectionSyntax node) {
            if (nodes.size() >= 4096)
                throw ParseError(node.location, "cross selection exceeds 4096 nodes", InputDiagnosticKind::Unsupported);
            nodes.push_back(std::move(node));
            return nodes.size() - 1;
        };
        const auto location = current().location;
        std::size_t left;
        if (accept("!")) {
            const auto inner = parse_cross_selection(cross, nodes, depth + 1, 4);
            left = append({Kind::Not, location, {}, {}, {}, inner, 0});
        } else if (accept("(")) {
            left = parse_cross_selection(cross, nodes, depth + 1);
            expect(")");
        } else if (accept("binsof")) {
            expect("(");
            auto point = expect_identifier("coverpoint in binsof").text;
            std::optional<std::string> bin;
            if (accept(".")) bin = expect_identifier("coverpoint bin in binsof").text;
            expect(")");
            auto ranges = accept("intersect") ? parse_cross_ranges() : std::vector<CoverageCrossRangeSyntax>{};
            left = append({Kind::Binsof, location, std::move(point), std::move(bin), std::move(ranges)});
        } else if (accept(cross.name)) {
            left = append({Kind::All, location, {}, {}, {}});
        } else if (at("'{") || (at("{") && look().text == "}")) {
            CoverageSelectionSyntax node{Kind::Set, location, {}, {}, {}};
            parse_cross_set(node, cross.points);
            parse_cross_matches(node);
            left = append(std::move(node));
        } else {
            fail(current(), "cross selector requires binsof, a cross name, a tuple set or a nested selection",
                 InputDiagnosticKind::Unsupported);
        }
        while (precedence <= 3 && at("with")) {
            const auto where = advance().location;
            expect("(");
            const auto filter = parse_expression_span();
            expect(")");
            CoverageSelectionSyntax node{Kind::With, where, {}, {}, {}, left};
            node.filter = filter;
            parse_cross_matches(node);
            left = append(std::move(node));
        }
        while ((at("&&") && precedence <= 2) || (at("||") && precedence <= 1)) {
            const auto op = advance();
            const bool conjunction = op.text == "&&";
            const auto right = parse_cross_selection(cross, nodes, depth + 1, conjunction ? 3 : 2);
            left = append({conjunction ? Kind::And : Kind::Or, op.location, {}, {}, {}, left, right});
        }
        return left;
    }

    void parse_coverage_option(const Token& option, CoverageOptionsSyntax& options, bool group, bool point = false) {
        std::optional<ExpressionSpan>* destination = nullptr;
        if (option.text == "weight") destination = &options.weight;
        else if (option.text == "at_least") destination = &options.at_least;
        else if (group && option.text == "per_instance") destination = &options.per_instance;
        else if ((group || point) && option.text == "auto_bin_max") destination = &options.auto_bin_max;
        else if (option.text == "goal") destination = &options.goal;
        else if ((group || point) && option.text == "detect_overlap") destination = &options.detect_overlap;
        else fail(option, "unsupported coverage option '" + option.text + "'", InputDiagnosticKind::Unsupported);
        if (*destination) fail(option, "duplicate coverage option '" + option.text + "'");
        expect("=");
        *destination = parse_expression_span();
        expect(";");
    }

    void parse_coverage_type_option(CoverageOptionsSyntax& options, bool group) {
        expect(".");
        const auto option = expect_identifier("coverage type option name");
        std::optional<ExpressionSpan>* destination = nullptr;
        if (option.text == "weight") destination = &options.type_weight;
        else if (option.text == "goal") destination = &options.type_goal;
        else if (group && option.text == "merge_instances") destination = &options.merge_instances;
        else fail(option, "unsupported coverage type option '" + option.text + "'", InputDiagnosticKind::Unsupported);
        if (*destination) fail(option, "duplicate coverage type option '" + option.text + "'");
        expect("=");
        *destination = parse_constant_expression_span();
        expect(";");
    }

    CoverageCrossSyntax parse_static_cross(const Token& label) {
        std::vector<std::string> points{expect_identifier("first cross item").text};
        expect(",");
        do {
            if (points.size() == 64)
                fail(current(), "static cross exceeds 64 coverpoints", InputDiagnosticKind::Unsupported);
            points.push_back(expect_identifier("cross item").text);
        } while (accept(","));
        const auto condition = parse_coverage_iff();
        CoverageCrossSyntax cross{label.text, label.location, std::move(points), condition, {}, true, {}};
        if (accept(";")) return cross;
        if (!at("{"))
            fail(current(), "a static cross expects coverpoint or signal names followed by ';' or a bin body",
                 InputDiagnosticKind::Unsupported);
        expect("{");
        bool option_seen = false;
        while (!at_end() && !at("}")) {
            if (accept("type_option")) {
                parse_coverage_type_option(cross.options, false);
                continue;
            }
            if (accept("option")) {
                expect(".");
                const auto option = expect_identifier("cross option name");
                if (option.text != "cross_retain_auto_bins") {
                    parse_coverage_option(option, cross.options, false);
                    continue;
                }
                if (option_seen) fail(option, "duplicate cross_retain_auto_bins option");
                expect("=");
                if (!at("0") && !at("1")) fail(current(), "cross_retain_auto_bins requires 0 or 1", InputDiagnosticKind::Unsupported);
                cross.retain_automatic = advance().text == "1";
                option_seen = true;
                expect(";");
                continue;
            }
            if (!at("bins") && !at("ignore_bins") && !at("illegal_bins"))
                fail(current(), "unsupported cross bin declaration", InputDiagnosticKind::Unsupported);
            const auto kind = at("bins") ? CoverageBinKind::Value
                : at("ignore_bins") ? CoverageBinKind::Ignore : CoverageBinKind::Illegal;
            advance();
            const auto bin_name = expect_identifier("cross bin name");
            expect("=");
            CoverageCrossBinSyntax bin{kind, bin_name.text, bin_name.location, {}, {}};
            parse_cross_selection(cross, bin.selection);
            bin.iff = parse_coverage_iff();
            if (!at(";"))
                fail(current(), "unsupported cross bin selector suffix", InputDiagnosticKind::Unsupported);
            expect(";");
            cross.bins.push_back(std::move(bin));
        }
        expect("}");
        accept(";");
        return cross;
    }

    std::vector<CovergroupFormalSyntax> parse_covergroup_formals() {
        std::vector<CovergroupFormalSyntax> formals;
        if (!accept("(") || accept(")")) return formals;

        bool integral = false;
        bool is_signed = false;
        std::optional<PackedRangeSyntax> range;
        std::set<std::string> names;
        do {
            const bool direction = accept("input");
            if (at("ref") || at("inout") || at("output") || at("const"))
                fail(current(), "static covergroup constructor requires by-value inputs", InputDiagnosticKind::Unsupported);
            const bool declared_type = at("int") || at("logic") || at("bit");
            if (declared_type || direction || formals.empty() || at("signed") || at("unsigned") || at("[")) {
                integral = declared_type && advance().text == "int";
                is_signed = accept("signed");
                if (!is_signed && !accept("unsigned")) is_signed = integral;
                range = integral ? std::nullopt : parse_optional_range();
            }
            const auto name = expect_identifier("covergroup constructor formal name");
            if (!names.insert(name.text).second) fail(name, "duplicate covergroup constructor formal");
            std::optional<ExpressionSpan> fallback;
            if (accept("=")) fallback = parse_constant_expression_span();
            formals.push_back({name.text, name.location, range, is_signed, integral, fallback});
        } while (accept(","));
        expect(")");
        return formals;
    }

    void parse_covergroup() {
        const auto location = expect("covergroup").location;
        if (profile_ != SyntaxProfile::ExpandedReleased && profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
            throw ParseError(location, "static covergroup requires Q3A-P0-R0.10 or Event Mask Synthesis Development",
                             InputDiagnosticKind::Unsupported);
        const auto name = expect_identifier("covergroup name");
        auto formals = parse_covergroup_formals();
        if (!at("@"))
            fail(current(), "covergroup requires an explicit positive-edge sampling event",
                 InputDiagnosticKind::Unsupported);
        CovergroupSyntax group{name.text, name.location, parse_event_control(), {}, {}, {}, std::move(formals)};
        expect(";");
        while (!at_end() && !at("endgroup")) {
            if (accept("type_option")) {
                parse_coverage_type_option(group.options, true);
                continue;
            }
            if (accept("option")) {
                expect(".");
                parse_coverage_option(expect_identifier("covergroup option name"), group.options, true);
                continue;
            }
            std::optional<Token> label;
            if (look().text == ":") {
                label = expect_identifier("coverage item name");
                expect(":");
            }
            if (accept("cross")) {
                if (!label)
                    fail(current(), "a static cross requires an explicit label", InputDiagnosticKind::Unsupported);
                group.crosses.push_back(parse_static_cross(*label));
                continue;
            }
            if (!at("coverpoint"))
                fail(current(), "expected static coverpoint or cross in covergroup", InputDiagnosticKind::Unsupported);
            const auto point_location = advance().location;
            const auto expression = parse_expression_span();
            if (!label && expression.after_last_token == expression.first_token + 1 &&
                    tokens_[expression.first_token].kind == TokenKind::Identifier)
                label = tokens_[expression.first_token];
            if (!label)
                throw ParseError(point_location, "a coverpoint expression requires an explicit label",
                                 InputDiagnosticKind::Unsupported);
            CoverpointSyntax point{label->text, label->location, expression, parse_coverage_iff(), {}, {}};
            if (accept(";")) {
                group.points.push_back(std::move(point));
                continue;
            }
            if (!at("{"))
                fail(current(), "expected ';' or a coverpoint bin body");
            expect("{");
            while (!at_end() && !at("}")) {
                if (accept("type_option")) {
                    parse_coverage_type_option(point.options, false);
                    continue;
                }
                if (accept("option")) {
                    expect(".");
                    parse_coverage_option(expect_identifier("coverpoint option name"), point.options, false, true);
                    continue;
                }
                const bool wildcard = accept("wildcard");
                if (!at("bins") && !at("ignore_bins") && !at("illegal_bins"))
                    fail(current(), "unsupported coverpoint bin declaration", InputDiagnosticKind::Unsupported);
                const auto kind = at("bins") ? CoverageBinKind::Value
                    : at("ignore_bins") ? CoverageBinKind::Ignore : CoverageBinKind::Illegal;
                advance();
                const auto bin_name = expect_identifier("coverage bin name");
                if (at("["))
                    fail(current(), "coverage bin arrays are outside the static coverage profile",
                         InputDiagnosticKind::Unsupported);
                expect("=");
                CoverageBinSyntax bin{kind, wildcard, bin_name.text, bin_name.location, {}, {}, std::nullopt};
                if (at("default")) {
                    const auto keyword = advance();
                    if (kind == CoverageBinKind::Ignore)
                        fail(keyword, "ignore_bins cannot specify default");
                    if (wildcard)
                        fail(keyword, "wildcard default bins are outside the static coverage profile",
                             InputDiagnosticKind::Unsupported);
                    bin.fallback = accept("sequence") ? CoverageDefault::Sequence : CoverageDefault::Value;
                    if (std::any_of(point.bins.begin(), point.bins.end(), [&](const auto& other) {
                            return other.fallback == bin.fallback;
                        }))
                        fail(keyword, "multiple default bins of the same kind are outside the static coverage profile",
                             InputDiagnosticKind::Unsupported);
                } else if (accept("{")) {
                    bin.ranges = parse_coverage_ranges(wildcard);
                    expect("}");
                } else if (at("(")) {
                    do { bin.transitions.push_back(parse_coverage_transition(wildcard)); } while (accept(","));
                } else {
                    fail(current(), "coverage bin requires explicit values, ranges or finite transitions",
                         InputDiagnosticKind::Unsupported);
                }
                bin.iff = parse_coverage_iff();
                expect(";");
                point.bins.push_back(std::move(bin));
            }
            expect("}");
            group.points.push_back(std::move(point));
        }
        expect("endgroup");
        if (accept(":")) {
            const auto end_name = expect_identifier("endgroup label");
            if (end_name.text != group.name) fail(end_name, "endgroup label differs from declaration");
        }
        current_module_.covergroups.push_back(std::move(group));
    }

    void parse_covergroup_instance() {
        auto type = advance().text;
        const auto name = expect_identifier("covergroup instance name");
        if (!accept("=") || !accept("new"))
            fail(current(), "covergroup instance must use a static new initializer",
                 InputDiagnosticKind::Unsupported);
        std::vector<ExpressionSpan> arguments;
        if (accept("(") && !accept(")")) {
            do { arguments.push_back(parse_constant_expression_span()); } while (accept(","));
            expect(")");
        }
        expect(";");
        current_module_.covergroup_instances.push_back({name.text, name.location, std::move(type), std::move(arguments)});
    }

    void parse_module_item() {
        parse_synthesis_attributes();
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
            if (at("clocking") || (at("default") && look().text == "clocking")) {
                parse_assertion_clocking(module_assertion_defaults_, current_module_.first_token);
                return;
            }
            if (at("default") && look().text == "disable") {
                parse_default_disable(module_assertion_defaults_, current_module_.first_token);
                return;
            }
        }
        reject_unsupported_clocking_declaration();
        if (!legacy_ports_.empty() && (at("input") || at("output") || at("inout"))) {
            parse_legacy_port_declaration();
        } else if (at("assign")) {
            current_module_.continuous_assignments.push_back(
                parse_continuous_assignment());
        } else if (profile_ == SyntaxProfile::FourStateDevelopment && at("always_ff") &&
                   look().text == "@" && look(2).text == "(" && look(3).text == "negedge" &&
                   look(5).text == ")" && starts_falling_display()) {
            parse_falling_edge_display();
        } else if (at("always_comb") || at("always_ff") || at("always") || at("always_latch")) {
            current_module_.processes.push_back(parse_process());
        } else if (at("initial") && starts_startup_parameter_check()) {
            current_module_.generate_items.push_back(parse_startup_parameter_checks());
        } else if (at("initial") && (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                                    profile_ == SyntaxProfile::FourStateDevelopment)) {
            current_module_.generate_items.push_back(parse_startup_assertion());
        } else if (at("covergroup")) {
            parse_covergroup();
        } else if (std::any_of(current_module_.covergroups.begin(), current_module_.covergroups.end(),
                       [&](const auto& group) { return group.name == current().text; })) {
            parse_covergroup_instance();
        } else if (at("let")) {
            parse_module_let();
        } else if (at("property")) {
            parse_property_declaration();
        } else if (at("sequence")) {
            if (!supports_finite_sequence_composition()) reject_sequence_declaration();
            parse_sequence_declaration();
        } else if (property_check_at()) {
            parse_property_check();
        } else if (labeled_property_check()) {
            const auto label = advance();
            expect(":");
            parse_property_check(label);
        } else if (at("generate")) {
            parse_generate_region();
        } else if (at("if") || at("for") || at("case")) {
            ++generate_depth_;
            auto item = parse_generate_item();
            --generate_depth_;
            current_module_.generate_items.push_back(std::move(*item));
        } else if (at("localparam")) {
            parse_parameter_declaration(true);
        } else if (at("parameter")) {
            parse_parameter_declaration(false);
        } else if (at("genvar")) {
            parse_genvar_declaration();
        } else if (at("typedef")) {
            parse_typedef();
        } else if (at("import")) {
            parse_type_import();
        } else if (at("real") || at("realtime")) {
            const auto& type = current();
            const auto message = "unsupported type '" + type.text +
                "' (simulation-only); define the synthesis view, for example VLSIT_SYNTHESIS";
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
                fail(type, message, InputDiagnosticKind::Unsupported);
            const auto location = advance().location;
            do {
                expect_identifier("simulation-only variable");
                while (accept("[")) parse_selector(true);
                if (accept("=")) parse_expression();
            } while (accept(","));
            expect(";");
            const ParseError unsupported(location, message, InputDiagnosticKind::Unsupported);
            current_module_.unsupported_items.push_back(unsupported.diagnostics().front());
        } else if (packed_type_at() || integer_signal_at() || at("wire") || at("reg")) {
            auto declarations = parse_signal_declaration(SignalScope::Module);
            if (current_module_active_) {
                current_module_.signals.insert(current_module_.signals.end(),
                    declarations.begin(), declarations.end());
            }
        } else if (at("function")) {
            parse_function();
        } else if (at("task")) {
            parse_task();
        } else if (at("interface") || at("union") || at("class") || at("modport") || at("checker")) {
            reject_declaration();
        } else if (current().kind == TokenKind::Identifier &&
                   current().text.front() != '$') {
            current_module_.instances.push_back(parse_module_instantiation());
        } else {
            fail(current(), "unsupported or malformed module item " + describe(current()));
        }
    }

    PortSyntax parse_subprogram_type(bool allow_aggregate = false) {
        const auto location = current().location;
        if (accept("int") || accept("integer")) {
            const bool is_signed = !accept("unsigned");
            if (is_signed) accept("signed");
            return {{}, location, PortDirection::Input, ScalarType::Integer, is_signed, std::nullopt};
        }
        const auto type = parse_packed_type();
        const bool shaped_array = !type.additional_ranges.empty() || (type.range && type.range->signed_element);
        if (!allow_aggregate && (type.enum_type || !type.fields.empty() ||
            (shaped_array && profile_ != SyntaxProfile::FourStateDevelopment))) {
            throw ParseError(location, "subprogram types require scalar packed values",
                             InputDiagnosticKind::Unsupported);
        }
        return {{}, location, PortDirection::Input, type.scalar, type.is_signed, type.range,
                type.fields, type.enum_type, type.additional_ranges};
    }

    FunctionSyntax parse_function_declaration() {
        const auto location = expect("function").location;
        const bool automatic = accept("automatic");
        const std::string unsupported_lifetime = "the supported function subset requires automatic lifetime";
        if (!automatic) {
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment || !current_module_active_)
                throw ParseError(location, unsupported_lifetime, InputDiagnosticKind::Unsupported);
            accept("static");
        }
        FunctionSyntax function;
        function.package_name = active_package_;
        function.result = parse_subprogram_type(profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment);
        const auto name = expect_identifier("function name");
        const auto result_token = index_ - 1;
        function.result.name = name.text;
        function.result.location = name.location;
        for (auto& argument : parse_subprogram_arguments(name, false)) {
            function.inputs.push_back(std::move(argument.value));
        }
        std::map<std::string, PackedType> subprogram_types;
        for (const auto& input : function.inputs) {
            subprogram_types.emplace(input.name, PackedType{input.type, input.is_signed, input.packed_range,
                input.enum_type, input.packed_fields, input.additional_packed_ranges});
        }
        subprogram_types.emplace(function.result.name, PackedType{function.result.type, function.result.is_signed,
            function.result.packed_range, function.result.enum_type, function.result.packed_fields,
            function.result.additional_packed_ranges});
        auto* previous_subprogram_types = active_subprogram_types_;
        active_subprogram_types_ = &subprogram_types;
        function_result_ = ExpressionSpan{result_token, result_token + 1};
        function.body.location = location;
        procedural_let_parse_scopes_.emplace_back();
        parse_block_declarations(function.body);
        while (!at_end() && !at("endfunction")) {
            function.body.body.push_back(parse_statement());
        }
        procedural_let_parse_scopes_.pop_back();
        function_result_.reset();
        active_subprogram_types_ = previous_subprogram_types;
        expect("endfunction");
        if (accept(":")) {
            const auto end_name = expect_identifier("endfunction label");
            if (end_name.text != name.text) fail(end_name, "endfunction label differs from declaration");
        }
        if (!automatic) {
            const ParseError error(location, unsupported_lifetime, InputDiagnosticKind::Unsupported);
            current_module_.unsupported_items.push_back(error.diagnostics().front());
        }
        return function;
    }

    void parse_function() {
        auto function = parse_function_declaration();
        const auto name = function.result.name;
        const auto location = function.result.location;
        if (active_package_.empty()) {
            if (!current_module_.functions.emplace(name, std::move(function)).second) {
                throw ParseError(location, "duplicate function '" + name + "'");
            }
        } else {
            const auto qualified = active_package_ + "::" + name;
            if (package_types_.count(qualified) || package_constant_index_.count(qualified) ||
                !package_functions_.emplace(qualified, std::move(function)).second) {
                throw ParseError(location, "duplicate package member '" + qualified + "'");
            }
        }
    }

    std::vector<ArgumentSyntax> parse_subprogram_arguments(const Token& name, bool task) {
        if (!task && accept(";")) {
            if (at("input") || at("output") || at("inout") || at("ref")) {
                fail(current(), "functions with non-ANSI argument declarations are outside the supported profile",
                     InputDiagnosticKind::Unsupported);
            }
            return {};
        }
        expect("(");
        std::set<std::string> names{name.text};
        std::optional<PortSyntax> argument_type;
        auto direction = ArgumentDirection::Input;
        std::vector<ArgumentSyntax> arguments;
        const bool synthesis_task = task && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
        if (!at(")")) {
            do {
                if (at("ref") || at("const") || (!task && (at("output") || at("inout")))) {
                    fail(current(), task ? "tasks support only input, output and inout arguments" :
                         "pure functions require input-only arguments", InputDiagnosticKind::Unsupported);
                }
                bool declares_direction = true;
                if (accept("input")) direction = ArgumentDirection::Input;
                else if (accept("output")) direction = ArgumentDirection::Output;
                else if (accept("inout")) direction = ArgumentDirection::InOut;
                else declares_direction = false;
                if (declares_direction || !argument_type || packed_type_at() || at("int") || at("integer")) {
                    const bool implicit_input = synthesis_task && direction == ArgumentDirection::Input &&
                        current().kind == TokenKind::Identifier && !packed_type_at() &&
                        !at("int") && !at("integer") &&
                        (look().text == "," || look().text == ")" || look().text == "=");
                    argument_type = implicit_input ? PortSyntax{} :
                        parse_subprogram_type(profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                            (!task && profile_ == SyntaxProfile::FourStateDevelopment));
                }
                const auto argument_name = expect_identifier("subprogram argument name");
                if (!names.insert(argument_name.text).second) {
                    fail(argument_name, "duplicate argument '" + argument_name.text + "'");
                }
                auto value = *argument_type;
                value.name = argument_name.text;
                value.location = argument_name.location;
                std::optional<ExpressionSpan> default_value;
                if (synthesis_task && accept("=")) {
                    if (direction != ArgumentDirection::Input) {
                        fail(argument_name, "only input task arguments can have a default value",
                             InputDiagnosticKind::Unsupported);
                    }
                    default_value = parse_constant_expression_span();
                }
                arguments.push_back({direction, std::move(value), default_value});
            } while (accept(","));
        }
        expect(")");
        expect(";");
        return arguments;
    }

    void parse_task() {
        const auto location = expect("task").location;
        if (!accept("automatic")) {
            throw ParseError(location, "the supported task subset requires automatic lifetime",
                             InputDiagnosticKind::Unsupported);
        }
        const auto name = expect_identifier("task name");
        TaskSyntax task;
        task.location = name.location;
        task.arguments = parse_subprogram_arguments(name, true);
        std::map<std::string, PackedType> subprogram_types;
        for (const auto& argument : task.arguments) {
            const auto& value = argument.value;
            subprogram_types.emplace(value.name, PackedType{value.type, value.is_signed, value.packed_range,
                value.enum_type, value.packed_fields, value.additional_packed_ranges});
        }
        auto* previous_subprogram_types = active_subprogram_types_;
        active_subprogram_types_ = &subprogram_types;
        task.body.location = location;
        parsing_task_ = true;
        procedural_let_parse_scopes_.emplace_back();
        parse_block_declarations(task.body);
        while (!at_end() && !at("endtask")) task.body.body.push_back(parse_statement());
        procedural_let_parse_scopes_.pop_back();
        parsing_task_ = false;
        active_subprogram_types_ = previous_subprogram_types;
        expect("endtask");
        if (accept(":")) {
            const auto end_name = expect_identifier("endtask label");
            if (end_name.text != name.text) fail(end_name, "endtask label differs from declaration");
        }
        if (!current_module_.tasks.emplace(name.text, std::move(task)).second) {
            fail(name, "duplicate task '" + name.text + "'");
        }
    }

    void parse_display_expression() {
        const auto expression = parse_expression_span();
        for (auto i = expression.first_token; i + 1 < expression.after_last_token; ++i) {
            if (tokens_[i].kind == TokenKind::Identifier && tokens_[i + 1].text == "(") {
                fail(tokens_[i], "falling-edge display expressions cannot call functions",
                     InputDiagnosticKind::Unsupported);
            }
        }
    }

    void parse_display_statement() {
        if (accept("begin")) {
            while (!at("end")) parse_display_statement();
            expect("end");
            return;
        }
        if (accept("if")) {
            expect("(");
            parse_display_expression();
            expect(")");
            parse_display_statement();
            if (accept("else")) parse_display_statement();
            return;
        }
        if (!accept("$display")) {
            fail(current(), "falling-edge process supports only read-only $display diagnostics",
                 InputDiagnosticKind::Unsupported);
        }
        expect("(");
        if (current().kind != TokenKind::String) {
            fail(current(), "falling-edge $display requires a literal format string",
                 InputDiagnosticKind::Unsupported);
        }
        advance();
        while (accept(",")) {
            if (!accept("$time")) parse_display_expression();
        }
        expect(")");
        expect(";");
    }

    bool starts_falling_display() const {
        auto i = index_ + 6; // First token after always_ff @(negedge clock).
        while (i < tokens_.size()) {
            if (tokens_[i].text == "begin") {
                ++i;
            } else if (tokens_[i].text == "if" && i + 1 < tokens_.size() && tokens_[i + 1].text == "(") {
                std::size_t depth = 1;
                i += 2;
                for (; i < tokens_.size() && depth; ++i) {
                    if (tokens_[i].text == "(") ++depth;
                    if (tokens_[i].text == ")") --depth;
                }
            } else {
                return tokens_[i].text == "$display";
            }
        }
        return false;
    }

    void parse_falling_edge_display() {
        expect("always_ff");
        expect("@");
        expect("(");
        expect("negedge");
        expect_identifier("diagnostic clock");
        expect(")");
        // This process emits text and contributes no transition or assertion.
        parse_display_statement();
    }

    ProcessSyntax parse_process() {
        const auto keyword = advance();
        auto kind = ProcessKind::AlwaysComb;
        std::optional<std::string> clock;
        std::vector<AsyncResetSyntax> async_resets;
        auto* controls = profile_ == SyntaxProfile::EventMaskDevelopment ||
                      profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                      profile_ == SyntaxProfile::FourStateDevelopment ? &async_resets : nullptr;
        bool wildcard = false;
        bool falling_edge = false;
        std::vector<ExpressionSpan> sensitivity;
        if (keyword.text == "always_latch") {
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                fail(keyword, "always_latch requires the event-mask synthesis development profile",
                    InputDiagnosticKind::Unsupported);
            }
            kind = ProcessKind::AlwaysLatch;
        } else if (keyword.text == "always_ff") {
            clock = parse_event_control(controls, &falling_edge);
        } else if (keyword.text == "always") {
            if (!at("@")) {
                fail(current(), "always requires wildcard sensitivity or one positive-edge event",
                    InputDiagnosticKind::Unsupported);
            }
            if (look().text == "*") {
                wildcard = true;
                advance();
                advance();
            } else if (look().text == "(" && look(2).text == "*") {
                wildcard = true;
                advance();
                advance();
                advance();
                expect(")");
            } else if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && look().text == "(" &&
                       look(2).text != "posedge" && look(2).text != "negedge") {
                expect("@");
                expect("(");
                do {
                    const auto first = index_;
                    parse_lvalue();
                    sensitivity.push_back({first, index_});
                } while (accept("or") || accept(","));
                expect(")");
            } else {
                clock = parse_event_control(controls, &falling_edge);
            }
        }
        if (clock) kind = ProcessKind::AlwaysFF;
        return ProcessSyntax{kind, keyword.location, clock, parse_statement(), wildcard, std::move(async_resets),
                             std::move(sensitivity), falling_edge};
    }

    std::vector<AssignmentPatternEntry> parse_assignment_pattern(std::size_t start, std::size_t depth,
                                                                  bool constant) {
        const auto opening = expect("'{");
        if (depth >= 32) fail(opening, "assignment pattern exceeds the nesting limit", InputDiagnosticKind::Unsupported);
        const auto prior_depth = runtime_assignment_pattern_depth_;
        runtime_assignment_pattern_depth_ = depth + 1;
        std::vector<AssignmentPatternEntry> entries;
        do {
            AssignmentPatternEntry entry{std::nullopt, current().location, std::nullopt, {}};
            if (current().kind == TokenKind::Identifier && tokens_[index_ + 1].text == ":") {
                const auto key_index = index_;
                entry.key = advance().text;
                entry.key_expression = ExpressionSpan{key_index - start, index_ - start};
                if (constant && !active_package_.empty() && entry.key != "default" &&
                    package_constant_index_.count(active_package_ + "::" + *entry.key)) {
                    // Keep the field spelling separately when the same name is also a package constant.
                    qualify_package_references({key_index, index_});
                }
                expect(":");
            }
            const auto read_value = [&] {
                const auto value = constant ? parse_constant_expression_span() : parse_expression_span();
                if (constant && !active_package_.empty()) qualify_package_references(value);
                return ExpressionSpan{value.first_token - start, value.after_last_token - start};
            };
            if (!entry.key && !at("'{")) {
                const auto value = read_value();
                if ((profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                     profile_ == SyntaxProfile::FourStateDevelopment) && accept(":")) {
                    entry.key_expression = value;
                } else {
                    entry.value = value;
                }
            }
            if (!entry.value && at("'{")) {
                entry.nested = parse_assignment_pattern(start, depth + 1, constant);
            } else if (!entry.value) {
                entry.value = read_value();
            }
            entries.push_back(std::move(entry));
            if (entries.size() > 1024) fail(opening, "assignment pattern exceeds the entry limit", InputDiagnosticKind::Unsupported);
        } while (accept(","));
        expect("}");
        runtime_assignment_pattern_depth_ = prior_depth;
        return entries;
    }

    std::optional<PackedRangeSyntax> parse_array_range() {
        if (!accept("[")) return std::nullopt;
        const auto first = parse_constant_expression_span();
        const auto left = accept(":") ? first : ExpressionSpan{};
        const auto right = left.after_last_token ? parse_constant_expression_span() : first;
        expect("]");
        if (!active_package_.empty()) {
            if (left.after_last_token) qualify_package_references(left);
            qualify_package_references(right);
        }
        return PackedRangeSyntax{left, right};
    }

    std::vector<PackedRangeSyntax> parse_remaining_dimensions() {
        std::vector<PackedRangeSyntax> dimensions;
        while (auto range = parse_array_range()) dimensions.push_back(*range);
        return dimensions;
    }

    void parse_parameter_initializer(ParameterSyntax& declaration) {
        declaration.allow_large_constant_array = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment;
        if (!at("'{")) {
            declaration.initializer = parse_constant_initializer_span(*declaration.token_order);
            if (!active_package_.empty()) qualify_package_references(*declaration.initializer);
            return;
        }
        const bool packed_array = (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment) && declaration.packed_range.has_value();
        if (declaration.packed_fields.empty() && !declaration.unpacked_range && !packed_array) {
            fail(current(), "assignment pattern requires a packed struct or fixed unpacked array parameter type",
                 InputDiagnosticKind::Unsupported);
        }
        const auto start = index_;
        const auto prior_order = initializer_order_;
        initializer_order_ = *declaration.token_order - 1;
        declaration.pattern = parse_assignment_pattern(start, 0, true);
        initializer_order_ = prior_order;
        declaration.initializer = ExpressionSpan{start, index_};
    }

    void parse_parameter_declaration(bool local,
                                     std::vector<ParameterSyntax>* scoped = nullptr) {
        advance();
        // A parameter in the module body is local when a parameter port
        // list is present, including an empty list.
        local = local || has_parameter_port_list_ || scoped;
        auto& declarations = scoped ? *scoped
            : local ? current_module_.localparams : current_module_.parameters;
        const auto type = parse_optional_parameter_type();
        do {
            const auto& name = expect_identifier(local ? "localparam name" : "parameter name");
            const auto unpacked = parse_array_range();
            expect("=");
            ParameterSyntax declaration{name.text, name.location, type.scalar, type.is_signed, std::nullopt,
                local, type.range, std::nullopt, token_order(name), type.fields, {}, type.additional_ranges,
                unpacked, type.enum_type};
            parse_parameter_initializer(declaration);
            if (!active_package_.empty()) {
                declaration.name = active_package_ + "::" + name.text;
                add_package_constant(std::move(declaration));
            } else if (current_module_active_) {
                declarations.push_back(std::move(declaration));
            }
        } while (accept(","));
        expect(";");
    }

    void parse_genvar_declaration() {
        expect("genvar");
        expect_identifier("genvar name");
        while (accept(",")) {
            expect_identifier("genvar name");
        }
        expect(";");
    }

    enum class SignalScope { Procedural, Module, Generate };

    std::vector<SignalSyntax> parse_signal_declaration(SignalScope scope = SignalScope::Procedural,
        std::vector<StatementSyntax>* automatic_initializers = nullptr) {
        if (at("real") || at("realtime")) {
            fail(current(), "unsupported type '" + current().text +
                 "' (simulation-only); define the synthesis view, for example VLSIT_SYNTHESIS",
                 InputDiagnosticKind::Unsupported);
        }
        const bool module_scope = scope == SignalScope::Module;
        const bool generate_aggregates = scope == SignalScope::Generate &&
            (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
             profile_ == SyntaxProfile::FourStateDevelopment);
        const bool procedural_aggregates = scope == SignalScope::Procedural &&
            (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
             profile_ == SyntaxProfile::FourStateDevelopment);
        std::vector<SignalSyntax> declarations;
        const bool wire = module_scope && accept("wire");
        const bool reg = !wire && accept("reg");
        const auto parse_type = [&]() -> PackedType {
            if (wire || reg) return parse_port_type();
            if ((!module_scope || integer_signal_at()) && (accept("int") || accept("integer"))) {
                const bool is_signed = !accept("unsigned");
                if (is_signed) accept("signed");
                return {ScalarType::Integer, is_signed, std::nullopt};
            }
            return parse_packed_type();
        };
        const auto [type, is_signed, range, enum_type, fields, dimensions] = parse_type();
        if ((!module_scope && !generate_aggregates && !procedural_aggregates &&
             (enum_type || has_enum_fields(fields))) ||
            (scope == SignalScope::Procedural && !procedural_aggregates &&
             (!fields.empty() || !dimensions.empty() || (range && range->signed_element)))) {
            fail(current(), "this scoped declaration requires a supported packed type",
                 InputDiagnosticKind::Unsupported);
        }
        do {
            const auto name_token = index_;
            const auto name = expect_identifier("signal name");
            SignalSyntax declaration{name.text, name.location, type, is_signed, range, enum_type, fields, false, dimensions};
            if (wire) wire_names_.insert(name.text);
            if (automatic_initializers && accept("=")) {
                StatementSyntax initializer;
                initializer.kind = StatementKind::Assignment;
                initializer.location = name.location;
                initializer.lvalue = ExpressionSpan{name_token, name_token + 1};
                initializer.assignment = parse_assignment_value(initializer.assignment_pattern);
                automatic_initializers->push_back(std::move(initializer));
            } else if (wire && accept("=")) {
                const auto token = token_order(tokens_[index_ - 2]);
                const auto initializer = parse_expression_span();
                current_module_.continuous_assignments.push_back(
                    {ExpressionSpan{token, token + 1}, initializer, name.location});
            }
            const auto port = module_scope ? legacy_ports_.find(name.text) : legacy_ports_.end();
            if (port != legacy_ports_.end() && (wire || reg)) {
                if (at("=")) {
                    fail(current(), "non-ANSI port redeclaration initializers are outside the modeled profile",
                         InputDiagnosticKind::Unsupported);
                }
                if (port->second.redeclaration) fail(name, "duplicate non-ANSI port storage redeclaration");
                port->second.redeclaration = std::move(declaration);
                port->second.redeclared_reg = reg;
                continue;
            }
            if (generate_aggregates || procedural_aggregates ||
                (module_scope && (profile_ == SyntaxProfile::ExpandedReleased ||
                                  profile_ == SyntaxProfile::FourStateDevelopment))) {
                declaration.unpacked_range = parse_array_range();
            } else if (module_scope && (profile_ == SyntaxProfile::ExactMemoryDevelopment ||
                profile_ == SyntaxProfile::EventMaskDevelopment || profile_ == SyntaxProfile::EventMaskSynthesisDevelopment)) {
                const bool synthesis = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
                if (const auto indices = synthesis ? parse_array_range() : parse_optional_range()) {
                    const bool aggregate = enum_type || !fields.empty() || !dimensions.empty() ||
                        (range && range->signed_element);
                    const bool size_only = indices->left.first_token == indices->left.after_last_token;
                    if (synthesis && (aggregate || size_only || wire || at("["))) {
                        declaration.unpacked_range = indices;
                    } else if (aggregate) {
                        fail(name, "unpacked arrays require scalar or one-dimensional packed elements",
                             InputDiagnosticKind::Unsupported);
                    } else if (current_module_active_) {
                        current_module_.memories.push_back({std::move(declaration), *indices});
                        continue;
                    }
                }
            }
            if (declaration.unpacked_range && scope != SignalScope::Procedural) {
                declaration.additional_unpacked_ranges = parse_remaining_dimensions();
            }
            if (module_scope && !wire && accept("=")) {
                if (!supports_variable_initialization() || declaration.unpacked_range) {
                    fail(name, "declaration initialization requires a supported packed two-state model",
                         InputDiagnosticKind::Unsupported);
                }
                declaration.initializer = parse_constant_initializer_span(token_order(name));
            }
            declarations.push_back(std::move(declaration));
        } while (accept(","));
        expect(";");
        return declarations;
    }

    ContinuousAssignmentSyntax parse_continuous_assignment() {
        const auto location = current().location;
        expect("assign");
        const auto lvalue_first = index_;
        std::vector<ExpressionSpan> concatenated_targets;
        if (at("{")) parse_procedural_destination(concatenated_targets);
        else parse_lvalue(true);
        const ExpressionSpan lvalue{lvalue_first, index_};
        expect("=");
        const auto& name = tokens_[lvalue_first].text;
        const auto legacy = legacy_ports_.find(name);
        const bool pending = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment &&
            legacy != legacy_ports_.end() && !legacy->second.declared;
        inout_driver_expression_ = pending ||
            std::any_of(current_module_.ports.begin(), current_module_.ports.end(),
                [&](const auto& port) { return port.name == name && port.direction == PortDirection::Inout; });
        std::vector<AssignmentPatternEntry> assignment_pattern;
        const bool product = profile_ == SyntaxProfile::ExpandedReleased;
        const auto expression = parse_assignment_value(assignment_pattern, !product || concatenated_targets.empty(), product);
        inout_driver_expression_ = false;
        if (pending) pending_inout_literals_.emplace_back(legacy->second.index, expression);
        expect(";");
        return ContinuousAssignmentSyntax{lvalue, expression, location, false,
            std::move(assignment_pattern), std::move(concatenated_targets)};
    }

    void parse_lvalue(bool allow_four_state_indexed = false) {
        expect_identifier("assignment target");
        while (at(".") || at("[")) {
            if (accept(".")) {
                expect_identifier("packed struct field");
            } else {
                expect("[");
                parse_selector(allow_four_state_indexed);
            }
        }
    }

    void parse_procedural_destination(std::vector<ExpressionSpan>& parts, unsigned depth = 0) {
        if (depth == 64) fail(current(), "procedural destination concatenation is nested too deeply");
        if (accept("{")) {
            do { parse_procedural_destination(parts, depth + 1); } while (accept(","));
            expect("}");
        } else {
            const auto first = index_;
            parse_lvalue(true);
            parts.push_back({first, index_});
        }
    }

    void parse_selector(bool allow_four_state_indexed) {
        const bool synthesis = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
        const auto operand = [&] {
            if (synthesis || profile_ == SyntaxProfile::FourStateDevelopment) parse_constant_expression_span();
            else parse_expression();
        };
        operand();
        const bool indexed = synthesis || (allow_four_state_indexed &&
            (profile_ == SyntaxProfile::FourStateDevelopment || profile_ == SyntaxProfile::ExpandedReleased));
        if (accept(":") || (indexed && (accept("+:") || accept("-:")))) {
            operand();
        }
        expect("]");
    }

    StatementSyntax parse_block_statement() {
        const auto begin = expect("begin");
        StatementSyntax block;
        block.kind = StatementKind::Block;
        block.location = begin.location;
        std::optional<std::string> label;
        if (accept(":")) label = expect_identifier("procedural block label").text;
        procedural_let_parse_scopes_.emplace_back();
        parse_block_declarations(block);
        while (!at_end() && !at("end")) {
            block.body.push_back(parse_statement());
        }
        procedural_let_parse_scopes_.pop_back();
        expect("end");
        if (accept(":")) {
            const auto& end_label = expect_identifier("end block label");
            if (!label || end_label.text != *label) fail(end_label, "end block label differs from declaration");
        }
        return block;
    }

    void parse_block_declarations(StatementSyntax& block) {
        while (packed_type_at() || at("int") || at("integer") || at("reg") ||
               (at("let") && !procedural_let_parse_scopes_.empty())) {
            if (at("let")) {
                const auto first = index_;
                StatementSyntax marker;
                marker.kind = StatementKind::LetDeclaration;
                marker.location = current().location;
                marker.expression = ExpressionSpan{first, first};
                parse_module_let();
                block.body.push_back(std::move(marker));
                continue;
            }
            auto declarations = parse_signal_declaration(SignalScope::Procedural,
                function_result_ || parsing_task_ ? &block.body : nullptr);
            if (active_subprogram_types_) {
                for (const auto& declaration : declarations) {
                    if (!declaration.unpacked_range) {
                        active_subprogram_types_->insert_or_assign(declaration.name,
                            PackedType{declaration.type, declaration.is_signed, declaration.packed_range,
                                declaration.enum_type, declaration.packed_fields,
                                declaration.additional_packed_ranges});
                    }
                }
            }
            block.local_declarations.insert(block.local_declarations.end(),
                std::make_move_iterator(declarations.begin()),
                std::make_move_iterator(declarations.end()));
        }
    }

    struct LoopUpdate {
        int increment = 0;
        std::optional<ExpressionSpan> expression;
    };

    LoopUpdate parse_loop_update(const Token& variable, const char* wrong_variable_message,
                                 bool constant_control = false) {
        LoopUpdate update;
        if (at("++") || at("--")) update.increment = advance().text == "++" ? 1 : -1;
        const auto target = expect_identifier("loop update variable");
        if (variable.text != target.text) fail(target, wrong_variable_message, InputDiagnosticKind::Unsupported);
        if (update.increment != 0) return update;
        if (at("++") || at("--")) {
            update.increment = advance().text == "++" ? 1 : -1;
            return update;
        }
        if (at("+=") || at("-=")) update.increment = advance().text == "+=" ? 1 : -1;
        else expect("=");
        update.expression = constant_control ? parse_constant_expression_span() : parse_expression_span();
        return update;
    }

    StatementSyntax parse_procedural_for() {
        const auto keyword = expect("for");
        expect("(");
        const bool declares_variable = accept("int") || accept("integer");
        const bool allow_unsigned = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment;
        bool declared_signed = true;
        if (declares_variable) {
            if (at("unsigned") && !allow_unsigned) {
                fail(current(), "unsigned procedural for counters are outside this profile",
                     InputDiagnosticKind::Unsupported);
            }
            declared_signed = !accept("unsigned");
            if (declared_signed) accept("signed");
        }
        const auto variable = expect_identifier("loop variable");
        const auto previous_local_types = active_local_types_;
        if (declares_variable) {
            active_local_types_.insert_or_assign(variable.text,
                PackedType{ScalarType::Integer, declared_signed, std::nullopt, std::nullopt, {}, {}});
        }
        expect("=");
        const auto initial = parse_expression_span();
        expect(";");
        // Loop bounds are evaluated by the bounded procedural-loop expander.
        // Parse them in the constant-expression context so legal constant
        // operators such as ** are accepted consistently with declaration ranges.
        const auto condition = parse_constant_expression_span();
        expect(";");
        const auto update = parse_loop_update(variable, "procedural for must update its own loop variable");
        expect(")");
        StatementSyntax result;
        result.kind = StatementKind::For;
        result.location = keyword.location;
        result.loop = ProceduralForSyntax{variable.text, initial, condition, update.expression, update.increment,
            declares_variable, declared_signed, allow_unsigned, allow_unsigned};
        ++procedural_loop_depth_;
        result.body.push_back(parse_statement());
        --procedural_loop_depth_;
        active_local_types_ = previous_local_types;
        return result;
    }

    StatementSyntax parse_procedural_foreach() {
        const auto keyword = expect("foreach");
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
            fail(keyword, "procedural foreach requires the event-mask synthesis profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect("(");
        auto array = expect_identifier("foreach array name").text;
        if (accept("::")) array += "::" + expect_identifier("qualified foreach array name").text;
        expect("[");
        ProceduralForeachSyntax loop{array, {}};
        std::set<std::string> seen;
        do {
            std::optional<std::string> index;
            if (!at(",") && !at("]")) {
                const auto& name = expect_identifier("foreach index");
                if (name.text == array || !seen.insert(name.text).second) {
                    fail(name, "foreach index conflicts with the array name or another index");
                }
                index = name.text;
            }
            if (loop.indices.size() == 32) fail(current(), "foreach exceeds 32 index positions");
            loop.indices.push_back(std::move(index));
        } while (accept(","));
        expect("]");
        expect(")");
        if (seen.empty()) fail(keyword, "foreach requires at least one named index",
                               InputDiagnosticKind::Unsupported);
        StatementSyntax result;
        result.kind = StatementKind::Foreach;
        result.location = keyword.location;
        result.foreach_loop = std::move(loop);
        ++procedural_loop_depth_;
        result.body.push_back(parse_statement());
        --procedural_loop_depth_;
        return result;
    }

    StatementSyntax parse_statement() {
        if (at(";")) {
            StatementSyntax empty;
            empty.location = advance().location;
            return empty;
        }
        if (at("restrict")) {
            fail(current(), "procedural restrict property is outside the supported RTL profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (property_check_at()) {
            fail(current(), "immediate procedural assertions are outside the supported RTL profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (parsing_task_ && at("return")) {
            StatementSyntax result;
            result.kind = StatementKind::TaskReturn;
            result.location = advance().location;
            if (!accept(";")) {
                throw ParseError(result.location, "task return must not have a value");
            }
            return result;
        }
        if (function_result_ && at("return")) {
            StatementSyntax result;
            result.kind = StatementKind::Assignment;
            result.location = advance().location;
            result.lvalue = *function_result_;
            result.assignment = parse_assignment_value(result.assignment_pattern);
            result.function_return = true;
            expect(";");
            return result;
        }
        if (at("for")) return parse_procedural_for();
        if (at("foreach")) return parse_procedural_foreach();
        if (at("break") || at("continue")) {
            const auto keyword = advance();
            if (procedural_loop_depth_ == 0)
                fail(keyword, keyword.text + " requires an enclosing procedural loop");
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
                fail(keyword, keyword.text + " requires the event-mask synthesis profile",
                     InputDiagnosticKind::Unsupported);
            expect(";");
            StatementSyntax result;
            result.kind = keyword.text == "break" ? StatementKind::Break : StatementKind::Continue;
            result.location = keyword.location;
            return result;
        }
        if (at("begin")) {
            return parse_block_statement();
        }
        if (at("unique") || at("unique0") || at("priority")) {
            const auto qualifier = advance();
            if (!at("if") && !at("case") && !at("casez") && !at("casex")) {
                fail(current(), "'" + qualifier.text + "' must qualify an if or case statement");
            }
            // Keep ordered branch semantics. The simulation check implied by the
            // qualifier does not introduce an assumption in the formal model.
        }
        if (at("if")) {
            const auto if_token = advance();
            expect("(");
            const auto condition = parse_expression_span();
            expect(")");
            StatementSyntax result;
            result.kind = StatementKind::If;
            result.location = if_token.location;
            result.expression = condition;
            result.body.push_back(parse_statement());
            if (accept("else")) {
                result.else_body.push_back(parse_statement());
            }
            return result;
        }
        if (at("case") || at("casez") || at("casex")) {
            if (at("casex") && profile_ != SyntaxProfile::FourStateDevelopment &&
                profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                fail(current(), "casex requires the four-state development profile",
                     InputDiagnosticKind::Unsupported);
            }
            return parse_case_statement();
        }
        if (current().kind == TokenKind::Identifier && look().text == "(") {
            const auto name = advance();
            StatementSyntax result;
            result.kind = StatementKind::TaskCall;
            result.location = name.location;
            result.task_call = TaskCallSyntax{name.text, {}};
            expect("(");
            if (!at(")")) {
                do {
                    const auto first = index_;
                    const bool omitted = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment &&
                        (at(",") || at(")"));
                    result.task_call->arguments.push_back(omitted ? ExpressionSpan{first, first} :
                        parse_expression_span());
                } while (accept(","));
            }
            expect(")");
            expect(";");
            return result;
        }
        const auto location = current().location;
        const auto lvalue_first = index_;
        std::vector<ExpressionSpan> concatenated_targets;
        if (at("{") && (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                         profile_ == SyntaxProfile::FourStateDevelopment || profile_ == SyntaxProfile::ExpandedReleased)) {
            parse_procedural_destination(concatenated_targets);
        } else {
            parse_lvalue(true);
        }
        const ExpressionSpan lvalue{lvalue_first, index_};
        bool nonblocking = false;
        std::optional<std::string> compound_operator;
        if (accept("<=")) {
            nonblocking = true;
        } else if (at("+=") || at("-=") || at("&=") || at("|=") || at("^=")) {
            const auto op = advance();
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                profile_ != SyntaxProfile::FourStateDevelopment) {
                fail(op, "procedural compound assignments are outside this profile", InputDiagnosticKind::Unsupported);
            }
            compound_operator = op.text.substr(0, 1);
        } else if (!accept("=")) {
            fail(current(), "procedural assignment requires '=' or '<='");
        }
        std::optional<ExpressionSpan> delay;
        if (at("#")) {
            const auto marker = advance();
            if (!nonblocking || profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                fail(marker, "assignment delays require the event-mask synthesis profile and a nonblocking assignment",
                     InputDiagnosticKind::Unsupported);
            }
            if (accept("(")) {
                delay = parse_expression_span();
                expect(")");
            } else {
                const auto first = index_;
                if (current().kind == TokenKind::Number) advance();
                else {
                    expect_identifier("nonblocking assignment delay");
                    if (accept("::")) expect_identifier("package delay constant");
                }
                delay = ExpressionSpan{first, index_};
            }
        }
        std::vector<AssignmentPatternEntry> assignment_pattern;
        const auto expression = parse_assignment_value(assignment_pattern,
            !compound_operator && concatenated_targets.empty(), profile_ == SyntaxProfile::ExpandedReleased);
        if (!concatenated_targets.empty() && compound_operator) {
            fail(tokens_[lvalue_first], "compound assignment to a concatenated destination is unsupported");
        }
        expect(";");
        StatementSyntax result;
        result.kind = StatementKind::Assignment;
        result.location = location;
        result.nba_delay = delay;
        result.lvalue = lvalue;
        result.assignment = expression;
        result.nonblocking = nonblocking;
        result.compound_operator = std::move(compound_operator);
        result.assignment_pattern = std::move(assignment_pattern);
        result.concatenated_targets = std::move(concatenated_targets);
        return result;
    }

    ExpressionSpan parse_assignment_value(std::vector<AssignmentPatternEntry>& pattern, bool allow = true,
                                         bool product_assignment = false) {
        const bool supported = product_assignment || profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment;
        if (!at("'{")) {
            const auto prior = allow_runtime_assignment_pattern_;
            allow_runtime_assignment_pattern_ = allow && supported;
            const auto value = parse_expression_span();
            allow_runtime_assignment_pattern_ = prior;
            return value;
        }
        if (!supported || !allow) {
            fail(current(), product_assignment ? "assignment patterns require a simple assignment in R0.10" :
                 "assignment patterns require a simple assignment in the event-mask synthesis or four-state profile",
                 InputDiagnosticKind::Unsupported);
        }
        const auto start = index_;
        allow_runtime_assignment_pattern_ = true;
        pattern = parse_assignment_pattern(start, 0, false);
        allow_runtime_assignment_pattern_ = false;
        return {start, index_};
    }

    StatementSyntax parse_case_statement() {
        const auto location = current().location;
        const auto keyword = advance().text;
        expect("(");
        const auto selector = parse_expression_span();
        expect(")");
        if (accept("inside")) {
            fail(tokens_[index_ - 1], "case inside item matching is outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
        StatementSyntax result;
        result.kind = keyword == "casex" ? StatementKind::CaseX :
            keyword == "casez" ? StatementKind::CaseZ : StatementKind::Case;
        result.location = location;
        result.expression = selector;
        bool saw_item = false;
        while (!at_end() && !at("endcase")) {
            CaseItemSyntax item;
            item.location = current().location;
            if (accept("default")) {
                item.is_default = true;
                // IEEE 1800 permits the colon after default to be omitted.
                accept(":");
            } else {
                const auto previous = case_pattern_;
                case_pattern_ = keyword == "case" ? std::string{} : keyword;
                item.labels.push_back(parse_expression_span());
                while (accept(",")) {
                    item.labels.push_back(parse_expression_span());
                }
                case_pattern_ = previous;
                expect(":");
            }
            auto* enclosing_default = deferred_case_default_;
            if (item.is_default && (keyword == "case" || keyword == "casez") &&
                profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
                deferred_case_default_ = &item;
            }
            item.statements.push_back(parse_statement());
            deferred_case_default_ = enclosing_default;
            result.case_items.push_back(std::move(item));
            saw_item = true;
        }
        if (!saw_item) {
            fail(current(), "case statement must contain at least one item");
        }
        expect("endcase");
        return result;
    }

    std::string parse_scoped_operand() {
        auto name = at("$root") ? advance().text : expect_identifier("signal name").text;
        for (;;) {
            if (at("[") && look(2).text == "]" && look(3).text == ".") {
                advance();
                const auto& index = advance();
                std::uint64_t value = 0;
                const auto parsed = std::from_chars(index.text.data(), index.text.data() + index.text.size(), value);
                if (index.kind != TokenKind::Number || parsed.ec != std::errc{} ||
                    parsed.ptr != index.text.data() + index.text.size()) {
                    fail(index, "hierarchy indices must be nonnegative decimal literals",
                        InputDiagnosticKind::Unsupported);
                }
                expect("]");
                name += "[" + std::to_string(value) + "]";
            }
            if (!accept(".")) break;
            name += "." + expect_identifier("hierarchical signal component").text;
        }
        return name;
    }

    bool is_checker_event(const Token& token) const {
        return current_module_active_ && checker_event_names_.count(token.text) != 0;
    }

    std::string parse_event_control(std::vector<AsyncResetSyntax>* async_controls = nullptr,
                                    bool* falling_edge = nullptr, bool* bare_event_formal = nullptr,
                                    bool allow_checker_event = false) {
        expect("@");
        if (is_checker_event(current())) {
            if (!allow_checker_event)
                fail(current(), "checker event input is supported only as a leading assertion or clocking event",
                     InputDiagnosticKind::Unsupported);
            return advance().text;
        }
        expect("(");
        const auto edge = current();
        if (!async_controls && falling_edge && sva_formals_in_scope_) {
            const auto uses_event = [&](const Token& name, bool accepts_untyped) {
                return std::any_of(sva_formals_in_scope_->begin(), sva_formals_in_scope_->end(),
                    [&](const auto& formal) {
                        return formal.port.name == name.text && (formal.kind == SvaFormalKind::Event ||
                            (accepts_untyped && formal.kind == SvaFormalKind::Untyped));
                    });
            };
            if (uses_event(edge, true)) {
                if (bare_event_formal) *bare_event_formal = true;
                advance();
                expect(")");
                *falling_edge = false;
                return edge.text;
            }
            if ((at("posedge") || at("negedge")) && uses_event(look(), false))
                fail(look(), "an event formal already specifies its edge", InputDiagnosticKind::Unsupported);
        }
        if (is_checker_event(edge)) {
            if (!allow_checker_event)
                fail(edge, "checker event input is supported only as a leading assertion or clocking event",
                     InputDiagnosticKind::Unsupported);
            advance();
            expect(")");
            return edge.text;
        }
        if ((at("posedge") || at("negedge")) && is_checker_event(look()))
            fail(look(), "checker event input already carries a sampling edge", InputDiagnosticKind::Unsupported);
        const bool falling = accept("negedge");
        if (!falling) expect("posedge");
        const auto clock = current_module_active_ ? expect_identifier("edge clock").text
                                                  : parse_scoped_operand();
        if (falling && (!falling_edge || (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                                         profile_ != SyntaxProfile::EventMaskDevelopment &&
                                         profile_ != SyntaxProfile::FourStateDevelopment))) {
            fail(edge, "unsupported: falling-edge clock '" + clock + "' (RTL-024)",
                 InputDiagnosticKind::Unsupported);
        }
        if (falling_edge) *falling_edge = falling;
        // SystemVerilog treats commas and 'or' as equivalent event separators.
        while (at("or") || at(",")) {
            const auto& separator = advance();
            if (!async_controls) {
                fail(separator, "event lists and event qualifiers are outside the single positive-edge profile",
                     InputDiagnosticKind::Unsupported);
            }
            if (!async_controls->empty() && profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                fail(separator, "sequential processes support one clock and at most one asynchronous reset edge",
                     InputDiagnosticKind::Unsupported);
            }
            const bool active_high = accept("posedge");
            if (!active_high) expect("negedge");
            const auto& reset = expect_identifier("asynchronous control input");
            if (reset.text == clock) fail(reset, "clock and asynchronous reset must be distinct inputs");
            if (std::any_of(async_controls->begin(), async_controls->end(), [&](const auto& previous) {
                    return previous.signal == reset.text && previous.active_high == active_high;
                })) fail(reset, "duplicate asynchronous control edge: " + reset.text);
            async_controls->push_back({reset.text, active_high});
        }
        if (at("iff")) {
            fail(current(), async_controls ? "event qualifiers are outside the supported event-mask process profile" :
                 "event lists and event qualifiers are outside the single positive-edge profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect(")");
        return clock;
    }

    std::optional<ExpressionSpan> parse_disable_iff(std::string_view terminator) {
        if (!at("disable") || look().text != "iff") return std::nullopt;
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
            profile_ != SyntaxProfile::FourStateDevelopment && profile_ != SyntaxProfile::LivenessDevelopment) {
            fail(look(), "expected '" + std::string(terminator) + "', found 'iff'",
                 InputDiagnosticKind::Unsupported);
        }
        advance();
        advance();
        expect("(");
        allow_case_equality_ = true;
        in_disable_condition_ = true;
        const auto condition = parse_expression_span();
        in_disable_condition_ = false;
        allow_case_equality_ = false;
        expect(")");
        return condition;
    }

    bool at_property_abort(std::size_t offset = 0) const {
        const auto& text = look(offset).text;
        return text == "sync_accept_on" || text == "sync_reject_on" ||
            text == "accept_on" || text == "reject_on";
    }

    bool at_sequence_strength(std::size_t offset = 0) const {
        const auto& keyword = look(offset).text;
        const auto& next = look(offset + 1).text;
        return ((keyword == "strong" || keyword == "weak") && next == "(") ||
            (keyword == "not" && (next == "strong" || next == "weak"));
    }

    void parse_property_body(std::string_view terminator, bool actual_argument = false) {
        std::size_t wrappers = 0;
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment || profile_ == SyntaxProfile::LivenessDevelopment) {
            // Accept parentheses around a complete property, as used by
            // assertion macros. Do not consume a parenthesized operand.
            std::size_t boundary = tokens_.size();
            while (at("(")) {
                std::size_t depth = 1;
                auto end = index_ + 1;
                for (; end < boundary && depth != 0; ++end) {
                    if (tokens_[end].text == "(") ++depth;
                    if (tokens_[end].text == ")") --depth;
                    const bool match_item = depth == 1 && tokens_[end].text == "," &&
                        end + 2 < boundary && tokens_[end + 1].kind == TokenKind::Identifier &&
                        tokens_[end + 2].text == "=";
                    if (tokens_[end].text == ";" || match_item) break;
                }
                if (depth != 0 || (wrappers == 0 ? end >= boundary ||
                    (tokens_[end].text != terminator && tokens_[end].text != "else" &&
                     !(actual_argument && tokens_[end].text == ",")) : end != boundary)) break;
                boundary = end - 1;
                ++wrappers;
                advance();
            }
        }
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && at("if")) {
            if (++sva_conditional_depth_ > 32)
                fail(current(), "conditional property exceeds the nesting limit", InputDiagnosticKind::Unsupported);
            advance();
            expect("(");
            const auto previous = in_sva_;
            in_sva_ = true;
            parse_expression();
            in_sva_ = previous;
            expect(")");
            parse_property_body(wrappers ? ")" : terminator, actual_argument);
            if (accept("else")) parse_property_body(wrappers ? ")" : terminator, actual_argument);
            --sva_conditional_depth_;
        } else if (at_property_abort()) {
            const auto keyword = advance();
            const bool synchronous = keyword.text == "sync_accept_on" || keyword.text == "sync_reject_on";
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                (profile_ != SyntaxProfile::LivenessDevelopment || !synchronous))
                fail(keyword, "property operator '" + keyword.text + "' requires a matching Event Mask or liveness profile",
                    InputDiagnosticKind::Unsupported);
            if (++sva_conditional_depth_ > 32)
                fail(keyword, "property exceeds the nesting limit", InputDiagnosticKind::Unsupported);
            expect("(");
            const auto previous = in_sva_;
            in_sva_ = true;
            parse_expression();
            in_sva_ = previous;
            expect(")");
            parse_property_body(wrappers ? ")" : terminator, actual_argument);
            --sva_conditional_depth_;
        } else if (profile_ != SyntaxProfile::LivenessDevelopment || !parse_liveness_temporal(wrappers ? ")" : terminator)) {
            if (at_sequence_strength()) {
                if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
                    fail(current(), "explicit sequence strength requires the Event Mask synthesis profile",
                         InputDiagnosticKind::Unsupported);
                accept("not");
                advance();
                expect("(");
                parse_sva_sequence(false);
                expect(")");
            } else {
                parse_sva_sequence(true, wrappers ? ")" : terminator);
                if (accept_property_operator()) parse_sva_sequence(false);
            }
        }
        for (; wrappers != 0; --wrappers) expect(")");
    }

    std::vector<SvaLocalVariableSyntax> parse_sva_local_variables() {
        std::vector<SvaLocalVariableSyntax> locals;
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment || !current_module_active_)
            return locals;
        std::set<std::string> names;
        while (packed_type_at() || at("int") || at("integer")) {
            const auto type = parse_subprogram_type(true);
            do {
                const auto name = expect_identifier("SVA local variable name");
                if (!names.insert(name.text).second)
                    fail(name, "duplicate SVA local variable '" + name.text + "'");
                if (at("["))
                    fail(current(), "unpacked SVA local variables are outside this profile",
                         InputDiagnosticKind::Unsupported);
                auto variable = type;
                variable.name = name.text;
                variable.location = name.location;
                std::optional<ExpressionSpan> initializer;
                if (accept("=")) {
                    const auto begin = index_;
                    const bool previous = in_sva_;
                    in_sva_ = true;
                    parse_expression();
                    in_sva_ = previous;
                    initializer = ExpressionSpan{begin, index_};
                }
                locals.push_back({std::move(variable), initializer});
            } while (accept(","));
            expect(";");
        }
        return locals;
    }

    void parse_sva_match_items() {
        while (accept(",")) {
            const auto target = expect_identifier("SVA match item assignment target");
            if (!at("="))
                fail(target, "this profile recognizes whole-variable SVA match item assignments",
                     InputDiagnosticKind::Unsupported);
            advance();
            parse_expression();
        }
    }

    void parse_packed_assertion_actuals() {
        do {
            if (accept(".")) {
                expect_identifier("named assertion argument");
                expect("(");
                if (!at(")")) parse_expression();
                expect(")");
            } else if (!at(",") && !at(")")) {
                parse_expression();
            }
        } while (accept(","));
    }

    void parse_sva_actual_argument() {
        std::size_t groups = 0;
        while (look(groups).text == "(") ++groups;
        const auto& first = look(groups);
        if (first.text != "posedge" && first.text != "negedge") {
            parse_property_body(")", true);
            return;
        }
        for (std::size_t i = 0; i < groups; ++i) expect("(");
        advance();
        expect_identifier("event actual clock");
        if (at("or") || at("iff") || (groups && at(",")))
            fail(current(), "event actual requires a single unqualified clock edge",
                 InputDiagnosticKind::Unsupported);
        for (std::size_t i = 0; i < groups; ++i) expect(")");
    }

    void parse_sva_formals(std::vector<SvaFormalSyntax>& formals,
        std::map<std::string, ExpressionSpan>& formal_defaults, const std::string& kind) {
        std::set<std::string> names;
        do {
            auto formal_kind = SvaFormalKind::Untyped;
            PortSyntax type;
            if (accept("sequence")) formal_kind = SvaFormalKind::Sequence;
            else if (accept("event")) formal_kind = SvaFormalKind::Event;
            else if (kind == "property" && accept("property")) formal_kind = SvaFormalKind::Property;
            else if (!accept("untyped") && (packed_type_at() || at("int") || at("integer"))) {
                formal_kind = SvaFormalKind::Packed;
                type = parse_subprogram_type(true);
            }
            if (kind == "let" && (formal_kind == SvaFormalKind::Sequence || formal_kind == SvaFormalKind::Event))
                fail(current(), "let currently accepts expression formals in Event Mask",
                     InputDiagnosticKind::Unsupported);
            if (!type.packed_fields.empty() || type.enum_type)
                fail(current(), "aggregate and enum " + kind + " formals are outside Event Mask",
                     InputDiagnosticKind::Unsupported);
            do {
                const auto formal = expect_identifier(kind + " formal name");
                if (!names.insert(formal.text).second)
                    fail(formal, "duplicate " + kind + " formal '" + formal.text + "'");
                if (at("["))
                    fail(current(), "unpacked " + kind + " formals are outside Event Mask",
                         InputDiagnosticKind::Unsupported);
                if (accept("=")) {
                    const auto start = index_;
                    if (kind == "let") {
                        parse_expression();
                    } else if ((formal_kind == SvaFormalKind::Event || formal_kind == SvaFormalKind::Untyped) &&
                        accept("$inferred_clock")) {
                        if (accept("(")) expect(")");
                    } else if (formal_kind == SvaFormalKind::Event || formal_kind == SvaFormalKind::Property ||
                               formal_kind == SvaFormalKind::Untyped)
                        parse_sva_actual_argument();
                    else if (formal_kind == SvaFormalKind::Sequence) parse_sva_sequence(false);
                    else parse_expression();
                    formal_defaults.emplace(formal.text, ExpressionSpan{start, index_});
                }
                type.name = formal.text;
                type.location = formal.location;
                formals.push_back({type, formal_kind});
                if (!accept(",")) break;
                if (packed_type_at() || at("int") || at("integer") || at("sequence") ||
                    at("event") || at("untyped") || (kind == "property" && at("property"))) break;
            } while (true);
        } while (!at(")"));
        expect(")");
    }

    struct LetDefinition {
        Token name;
        std::size_t token = 0;
        std::string package;
        ExpressionSpan expression;
        std::vector<SvaFormalSyntax> formals;
        std::map<std::string, ExpressionSpan> formal_defaults;
        std::vector<std::shared_ptr<const PackedCastType>> casts;
    };

    void parse_module_let() {
        const auto first_token = index_;
        const auto keyword = expect("let");
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
            fail(keyword, "let requires the Event Mask synthesis development profile",
                 InputDiagnosticKind::Unsupported);
        LetDefinition definition;
        definition.token = first_token;
        definition.name = expect_identifier("let name");
        definition.package = active_package_;
        const auto package_order = definition.package.empty() ? 0 : package_let_order_++;
        const auto old_sva = std::exchange(in_sva_, true);
        const auto old_let = std::exchange(in_let_declaration_, true);
        if (accept("(") && !accept(")"))
            parse_sva_formals(definition.formals, definition.formal_defaults, "let");
        expect("=");
        const auto first = index_;
        const auto old_patterns = std::exchange(allow_runtime_assignment_pattern_, true);
        parse_expression();
        allow_runtime_assignment_pattern_ = old_patterns;
        definition.expression = {first, index_};
        expect(";");
        in_sva_ = old_sva;
        in_let_declaration_ = old_let;
        for (const auto& formal : definition.formals) {
            std::shared_ptr<const PackedCastType> cast;
            if (formal.kind == SvaFormalKind::Packed) {
                const auto& port = formal.port;
                const PackedType type{port.type, port.is_signed, port.packed_range, std::nullopt,
                                      {}, port.additional_packed_ranges};
                const auto site = append_tokens({definition.name}).first_token;
                const auto stable_name = definition.package.empty() ? std::string{} :
                    definition.package + "::" + std::to_string(package_order) + "/" + port.name;
                cast = std::make_shared<PackedCastType>(PackedCastType{
                    register_type_width_query(type, port.location, site, true, std::nullopt, stable_name),
                    std::nullopt, type.is_signed, {}});
            }
            definition.casts.push_back(std::move(cast));
        }
        const auto name = definition.name;
        if (!procedural_let_parse_scopes_.empty()) {
            if (!procedural_let_parse_scopes_.back().insert(name.text).second)
                fail(name, "duplicate local let '" + name.text + "'");
            procedural_lets_.emplace(first_token, std::move(definition));
            return;
        }
        auto& declarations = !definition.package.empty() ? package_lets_ : generate_scopes_.empty()
            ? module_lets_ : generated_lets_[generate_scopes_.back().first_token];
        const auto qualified = definition.package.empty() ? name.text : definition.package + "::" + name.text;
        if (!declarations.emplace(qualified, std::move(definition)).second)
            fail(name, "duplicate let '" + qualified + "'");
    }

    const LetDefinition* imported_let(const Token& name, bool diagnose_ambiguity = true) const {
        if (package_lets_.empty() || module_let_values_.count(name.text)) return nullptr;
        const auto from = [&](const auto& imports) -> const std::string* {
            const auto found = imports.find(name.text);
            return found == imports.end() ? nullptr : &found->second;
        };
        const auto* origin = from(module_imports_);
        if (!origin) origin = from(unit_imports_);
        if (origin) {
            const auto definition = package_lets_.find(*origin);
            return definition == package_lets_.end() ? nullptr : &definition->second;
        }
        const LetDefinition* definition = nullptr;
        const auto consider = [&](const auto& packages) {
            for (const auto& package : packages) {
                const auto found = package_lets_.find(package + "::" + name.text);
                if (found == package_lets_.end()) continue;
                if (diagnose_ambiguity && definition && definition != &found->second)
                    fail(name, "ambiguous wildcard import of let '" + name.text + "'");
                definition = &found->second;
            }
        };
        consider(module_let_wildcards_);
        consider(unit_let_wildcards_);
        return definition;
    }

    using LetArguments = std::map<std::string, std::vector<Token>>;

    struct LetScope {
        const LetScope* parent;
        const std::map<std::string, LetDefinition>* definitions;
        std::set<std::string> values{};
        bool procedural = false;
    };

    struct LetSite {
        const LetScope* scope = nullptr;
        std::optional<std::size_t> declaration = std::nullopt;
        std::string_view package{};
        bool at_declaration() const { return declaration.has_value(); }
        bool module_declaration() const { return at_declaration() && !scope && package.empty(); }
    };

    struct LetExpansion {
        const std::set<std::string>& shadowed;
        std::vector<std::size_t> active{};
        std::size_t budget = 10000;
        bool changed = false;
    };

    void emit_let_token(std::vector<Token>& output, Token token, LetExpansion& expansion) const {
        if (expansion.budget == 0)
            fail(token, "let expansion exceeds 10000 tokens", InputDiagnosticKind::Unsupported);
        --expansion.budget;
        output.push_back(std::move(token));
    }

    std::vector<Token> expand_let_pattern(ExpressionSpan span, std::vector<AssignmentPatternEntry>& entries,
        const LetArguments& bindings, LetExpansion& expansion, LetSite site) {
        std::vector<Token> output;
        auto cursor = span.first_token;
        const auto copy_until = [&](std::size_t end) {
            if (end < cursor || end > span.after_last_token)
                fail(tokens_[span.first_token], "assignment pattern has invalid expression spans");
            while (cursor < end) {
                auto token = tokens_[cursor++];
                if (site.module_declaration()) token.property_declaration_scope = true;
                emit_let_token(output, std::move(token), expansion);
            }
        };
        const auto expand_entry = [&](ExpressionSpan& relative) {
            const ExpressionSpan source{span.first_token + relative.first_token,
                                        span.first_token + relative.after_last_token};
            copy_until(source.first_token);
            if (source.after_last_token < source.first_token || source.after_last_token > span.after_last_token)
                fail(tokens_[span.first_token], "assignment pattern has an invalid value span");
            auto expanded = expand_let_tokens(source, bindings, expansion, site);
            relative.first_token = output.size();
            output.insert(output.end(), std::make_move_iterator(expanded.begin()),
                std::make_move_iterator(expanded.end()));
            relative.after_last_token = output.size();
            cursor = source.after_last_token;
        };
        const auto visit = [&](const auto& self, std::vector<AssignmentPatternEntry>& list) -> void {
            for (auto& entry : list) {
                if (entry.key && entry.key_expression) {
                    // The identifier spelling is a field name for packed structs.
                    const auto end = span.first_token + entry.key_expression->after_last_token;
                    copy_until(span.first_token + entry.key_expression->first_token);
                    entry.key_expression->first_token = output.size();
                    copy_until(end);
                    entry.key_expression->after_last_token = output.size();
                } else if (entry.key_expression) {
                    expand_entry(*entry.key_expression);
                }
                if (entry.value) expand_entry(*entry.value);
                self(self, entry.nested);
            }
        };
        visit(visit, entries);
        copy_until(span.after_last_token);
        return output;
    }

    void validate_let_actual(const std::vector<Token>& actual, const std::set<std::string>& shadowed) const {
        for (std::size_t i = 0; i < actual.size(); ++i) {
            const auto& token = actual[i];
            if (token.text == "##" || token.text == "|->" || token.text == "|=>" ||
                token.text == "#-#" || token.text == "#=#")
                fail(token, "let actual requires a value expression");
            if (token.kind != TokenKind::Identifier || token.packed_cast ||
                (!token.property_declaration_scope && shadowed.count(token.text)) ||
                (i > 0 && (actual[i - 1].text == "." || actual[i - 1].text == "::")))
                continue;
            auto after = i + 1;
            if (after + 1 < actual.size() && actual[after].text == "(" && actual[after + 1].text == ")")
                after += 2;
            if (after + 1 < actual.size() && actual[after].text == "." &&
                (actual[after + 1].text == "triggered" || actual[after + 1].text == "matched"))
                continue;
            const auto has_name = [&](const auto& declarations) {
                return std::any_of(declarations.begin(), declarations.end(),
                    [&](const auto& declaration) { return declaration.name == token.text; });
            };
            if (has_name(current_module_.sequence_declarations) || has_name(current_module_.property_declarations))
                fail(token, "let actual requires a value expression, not a named sequence or property");
        }
    }


    std::vector<Token> expand_let_tokens(ExpressionSpan span, const LetArguments& bindings,
        LetExpansion& expansion, LetSite site, bool skip_first_size_cast = false) {
        std::vector<Token> output;
        const auto emit = [&](Token token) { emit_let_token(output, std::move(token), expansion); };
        const auto append = [&](std::vector<Token> part) {
            output.insert(output.end(), std::make_move_iterator(part.begin()), std::make_move_iterator(part.end()));
        };
        for (auto i = span.first_token; i < span.after_last_token; ++i) {
            auto token = tokens_[i];
            if (token.assignment_pattern) {
                auto pattern = *token.assignment_pattern;
                if (pattern.token_count == 0 || pattern.token_count > span.after_last_token - i)
                    fail(token, "assignment pattern exceeds its expression span");
                const auto end = i + pattern.token_count;
                auto rebuilt = expand_let_pattern({i, end}, pattern.entries, bindings, expansion, site);
                pattern.token_count = rebuilt.size();
                rebuilt.front().assignment_pattern = std::make_shared<const AssignmentPatternSyntax>(std::move(pattern));
                append(std::move(rebuilt));
                i = end - 1;
                continue;
            }
            if (token.size_cast_prefix && !(skip_first_size_cast && i == span.first_token)) {
                if (token.size_cast_prefix >= span.after_last_token - i)
                    fail(token, "size cast prefix exceeds its expression span");
                const auto end = i + token.size_cast_prefix;
                auto width = expand_let_tokens({i, end}, bindings, expansion, site, true);
                width.front().size_cast_prefix = width.size();
                append(std::move(width));
                i = end - 1;
                continue;
            }
            const bool member = i > span.first_token &&
                (tokens_[i - 1].text == "." || tokens_[i - 1].text == "::");
            const bool package_member = i + 2 < span.after_last_token && tokens_[i + 1].text == "::";
            if (site.module_declaration()) token.property_declaration_scope = true;
            if (token.kind != TokenKind::Identifier || member || token.packed_cast) {
                emit(std::move(token));
                continue;
            }
            if (const auto formal = bindings.find(token.text); !package_member && formal != bindings.end()) {
                for (const auto& actual : formal->second) emit(actual);
                continue;
            }
            const LetDefinition* chosen = nullptr;
            const LetScope* defining_scope = nullptr;
            const LetScope* value_scope = nullptr;
            const bool caller_shadow = !site.at_declaration() && !token.property_declaration_scope &&
                expansion.shadowed.count(token.text);
            if (package_member) {
                const auto found = package_lets_.find(token.text + "::" + tokens_[i + 2].text);
                if (found != package_lets_.end()) {
                    chosen = &found->second;
                    i += 2;
                }
            } else if (!caller_shadow || (site.scope && site.scope->procedural)) {
                for (auto scope = token.property_declaration_scope ? nullptr : site.scope;
                     scope; scope = scope->parent) {
                    if (scope->definitions) {
                        const auto found = scope->definitions->find(token.text);
                        if (found != scope->definitions->end()) {
                            chosen = &found->second;
                            defining_scope = scope;
                            break;
                        }
                    }
                    if (scope->values.count(token.text)) {
                        value_scope = scope;
                        break;
                    }
                }
                if (!chosen && !value_scope && !caller_shadow) {
                    if (site.package.empty()) {
                        const auto found = module_lets_.find(token.text);
                        chosen = found != module_lets_.end() ? &found->second : imported_let(token);
                    } else {
                        const auto qualified = std::string(site.package) + "::" + token.text;
                        const auto found = package_lets_.find(qualified);
                        if (found != package_lets_.end()) chosen = &found->second;
                        else if (site.at_declaration() && !token.text.empty() && token.text.front() != '$' &&
                                 token.text.front() != '@' &&
                                 !(i + 1 < span.after_last_token && tokens_[i + 1].text == "'"))
                            token.text = qualified;
                    }
                }
            }
            if (!chosen) {
                if (site.at_declaration() && site.scope && !site.scope->procedural && value_scope) {
                    auto& captures = let_captures_[*site.declaration];
                    captures.insert(token.text);
                    token.text = std::string(let_capture_prefix) + std::to_string(*site.declaration) + "/" + token.text;
                } else if (site.at_declaration() && !value_scope && site.package.empty()) {
                    token.property_declaration_scope = true;
                }
                emit(std::move(token));
                continue;
            }
            expansion.changed = true;
            const auto& definition = *chosen;
            const LetSite defined{defining_scope, definition.token, definition.package};
            if (expansion.active.size() >= 32 ||
                std::find(expansion.active.begin(), expansion.active.end(), definition.token) != expansion.active.end())
                fail(token, "recursive or excessively nested let '" + token.text + "'",
                     InputDiagnosticKind::Unsupported);
            if (token.location.file == definition.name.location.file &&
                token.location.byte_offset < definition.name.location.byte_offset)
                fail(token, "let '" + token.text + "' must be declared before use");

            ExpressionSpan call{i + 1, i + 1};
            if (call.first_token < span.after_last_token && tokens_[call.first_token].text == "(") {
                ++call.first_token;
                call.after_last_token = call.first_token;
                std::size_t parens = 1;
                for (; call.after_last_token < span.after_last_token; ++call.after_last_token) {
                    const auto& delimiter = tokens_[call.after_last_token].text;
                    if (delimiter == "(") ++parens;
                    else if (delimiter == ")" && --parens == 0) break;
                }
                if (parens != 0) fail(token, "unterminated argument list for let '" + token.text + "'");
                i = call.after_last_token;
            }
            const auto actuals = read_sva_actuals(token, call, definition.formals, "let");
            LetArguments expanded;
            for (std::size_t formal_index = 0; formal_index < actuals.size(); ++formal_index) {
                const auto& formal = definition.formals[formal_index].port;
                const auto actual = actuals[formal_index];
                const bool defaulted = !actual || actual->first_token == actual->after_last_token;
                const auto fallback = definition.formal_defaults.find(formal.name);
                if (defaulted && fallback == definition.formal_defaults.end())
                    fail(token, "missing argument for let formal '" + formal.name + "'");
                if (defaulted) expansion.active.push_back(definition.token);
                auto value = expand_let_tokens(defaulted ? fallback->second : *actual,
                    defaulted ? LetArguments{} : bindings, expansion, defaulted ? defined : site);
                if (defaulted) expansion.active.pop_back();
                validate_let_actual(value, expansion.shadowed);
                std::vector<Token> replacement;
                if (const auto& cast = definition.casts[formal_index]) {
                    Token type{TokenKind::Identifier, cast->width_constant, token.location};
                    type.packed_cast = cast;
                    replacement.push_back(std::move(type));
                    replacement.push_back({TokenKind::Symbol, "'", token.location});
                }
                // Keep a single untyped name intact for direct signal forms such as $bits(name).
                if (!replacement.empty() || value.size() != 1) {
                    replacement.push_back({TokenKind::Symbol, "(", token.location});
                    for (auto& item : value) replacement.push_back(std::move(item));
                    replacement.push_back({TokenKind::Symbol, ")", token.location});
                } else {
                    replacement = std::move(value);
                }
                expanded.emplace(formal.name, std::move(replacement));
            }
            expansion.active.push_back(definition.token);
            auto body = expand_let_tokens(definition.expression, expanded, expansion, defined);
            expansion.active.pop_back();
            emit({TokenKind::Symbol, "(", token.location});
            for (auto& part : body) emit(std::move(part));
            emit({TokenKind::Symbol, ")", token.location});
        }
        return output;
    }

    void expand_module_lets() {
        if (module_lets_.empty() && generated_lets_.empty() && package_lets_.empty() && procedural_lets_.empty()) return;
        const auto remember = [&](const auto& declarations) {
            for (const auto& item : declarations) module_let_values_.insert(item.name);
        };
        remember(current_module_.ports);
        remember(current_module_.signals);
        remember(current_module_.parameters);
        remember(current_module_.localparams);
        remember(current_module_.property_declarations);
        remember(current_module_.sequence_declarations);
        for (const auto& memory : current_module_.memories) module_let_values_.insert(memory.element.name);
        for (const auto& function : current_module_.functions) module_let_values_.insert(function.first);
        for (const auto& task : current_module_.tasks) module_let_values_.insert(task.first);
        const LetScope* current_scope = nullptr;
        std::string_view current_package;
        const auto expand = [&](ExpressionSpan& span, const std::set<std::string>& shadowed,
                                bool assertion = true, std::vector<AssignmentPatternEntry>* direct_pattern = nullptr) {
            LetExpansion expansion{shadowed};
            const bool has_direct_pattern = direct_pattern && !direct_pattern->empty();
            auto entries = has_direct_pattern ? *direct_pattern : std::vector<AssignmentPatternEntry>{};
            const LetSite site{current_scope, std::nullopt, current_package};
            auto tokens = has_direct_pattern ? expand_let_pattern(span, entries, {}, expansion, site)
                                             : expand_let_tokens(span, {}, expansion, site);
            if (!expansion.changed) return;
            if (has_direct_pattern) *direct_pattern = std::move(entries);
            for (const auto& token : tokens) {
                if (!assertion && (token.text == "$past" || token.text == "$sampled" ||
                                   is_sampled_value_function(token.text))) {
                    fail(token, "sampled-value function in let requires a concurrent assertion in Event Mask",
                         InputDiagnosticKind::Unsupported);
                }
            }
            span = append_tokens(tokens);
        };
        const auto expand_optional = [&](std::optional<ExpressionSpan>& span, const std::set<std::string>& shadowed) {
            if (span) expand(*span, shadowed);
        };
        const auto expand_check = [&](PropertyCheckSyntax& check, const std::set<std::string>& shadowed) {
            expand_optional(check.sequence, shadowed);
            expand_optional(check.disable_iff, shadowed);
        };
        const auto expand_context_disable = [&](std::size_t declaration) {
            const auto found = current_module_.assertion_disable_expressions.find(declaration);
            if (found != current_module_.assertion_disable_expressions.end()) expand(found->second, {});
        };
        expand_context_disable(current_module_.first_token);
        const auto declaration_scope = [](const auto& declaration, std::set<std::string> shadowed) {
            for (const auto& formal : declaration.formals) shadowed.insert(formal.port.name);
            for (const auto& local : declaration.locals) shadowed.insert(local.type.name);
            return shadowed;
        };
        for (auto& property : current_module_.property_declarations) {
            const auto names = declaration_scope(property, {});
            expand(property.sequence, names);
            expand_optional(property.disable_iff, names);
        }
        for (auto& sequence : current_module_.sequence_declarations)
            expand(sequence.body, declaration_scope(sequence, {}));
        for (auto& check : current_module_.property_checks) expand_check(check, {});
        const auto expand_destination = [&](ExpressionSpan& span, std::set<std::string> names) {
            if (span.first_token == span.after_last_token) return;
            names.insert(tokens_[span.first_token].text);
            expand(span, names, false);
        };
        const auto expand_continuous = [&](ContinuousAssignmentSyntax& assignment,
                                           const std::set<std::string>& names) {
            expand(assignment.expression, names, false, &assignment.assignment_pattern);
            if (assignment.concatenated_targets.empty()) expand_destination(assignment.lvalue, names);
            for (auto& target : assignment.concatenated_targets) expand_destination(target, names);
        };
        const auto expand_statement = [&](const auto& self, StatementSyntax& statement,
                                           std::set<std::string> names) -> void {
            const auto* parent = current_scope;
            std::map<std::string, LetDefinition> definitions;
            for (const auto& child : statement.body) {
                if (child.kind != StatementKind::LetDeclaration) continue;
                const auto& definition = procedural_lets_.at(child.expression->first_token);
                definitions.emplace(definition.name.text, definition);
            }
            for (const auto& declaration : statement.local_declarations) {
                if (definitions.count(declaration.name))
                    throw ParseError(declaration.location, "local declaration conflicts with let '" + declaration.name + "'");
                names.insert(declaration.name);
            }
            std::set<std::string> values;
            for (const auto& declaration : statement.local_declarations) values.insert(declaration.name);
            if (!parent || !parent->procedural) values.insert(names.begin(), names.end());
            if (statement.loop && statement.loop->declares_variable) values.insert(statement.loop->variable);
            if (statement.foreach_loop) {
                for (const auto& index : statement.foreach_loop->indices)
                    if (index) values.insert(*index);
            }
            const LetScope scope{parent, &definitions, std::move(values), true};
            current_scope = &scope;
            if (statement.loop) {
                auto& loop = *statement.loop;
                if (loop.declares_variable) names.insert(loop.variable);
                expand(loop.initial, names, false);
                expand(loop.condition, names, false);
                if (loop.update) expand(*loop.update, names, false);
            }
            if (statement.foreach_loop) {
                for (const auto& index : statement.foreach_loop->indices)
                    if (index) names.insert(*index);
            }
            if (statement.expression) expand(*statement.expression, names, false);
            if (statement.assignment) expand(*statement.assignment, names, false, &statement.assignment_pattern);
            if (statement.nba_delay) expand(*statement.nba_delay, names, false);
            if (statement.lvalue && statement.concatenated_targets.empty())
                expand_destination(*statement.lvalue, names);
            for (auto& target : statement.concatenated_targets) expand_destination(target, names);
            if (statement.task_call) {
                for (auto& argument : statement.task_call->arguments) expand(argument, names, false);
            }
            statement.body.erase(std::remove_if(statement.body.begin(), statement.body.end(), [](const auto& child) {
                return child.kind == StatementKind::LetDeclaration;
            }), statement.body.end());
            for (auto& child : statement.body) self(self, child, names);
            for (auto& child : statement.else_body) self(self, child, names);
            for (auto& item : statement.case_items) {
                for (auto& label : item.labels) expand(label, names, false);
                for (auto& child : item.statements) self(self, child, names);
            }
            current_scope = parent;
        };
        const auto expand_function = [&](FunctionSyntax& function, std::set<std::string> names) {
            names.insert(function.result.name);
            for (const auto& input : function.inputs) names.insert(input.name);
            for (const auto& child : function.body.body) {
                if (child.kind != StatementKind::LetDeclaration) continue;
                const auto& definition = procedural_lets_.at(child.expression->first_token);
                if (names.count(definition.name.text))
                    fail(definition.name, "function declaration conflicts with let '" + definition.name.text + "'");
            }
            const auto saved_package = std::exchange(current_package, function.package_name);
            expand_statement(expand_statement, function.body, std::move(names));
            current_package = saved_package;
        };
        for (auto& assignment : current_module_.continuous_assignments) expand_continuous(assignment, {});
        for (auto& process : current_module_.processes) expand_statement(expand_statement, process.body, {});
        for (auto& entry : current_module_.functions) expand_function(entry.second, {});
        for (auto& entry : current_module_.tasks) {
            auto& task = entry.second;
            std::set<std::string> names;
            for (auto& argument : task.arguments) {
                names.insert(argument.value.name);
                if (argument.default_value) expand(*argument.default_value, names, false);
            }
            for (const auto& child : task.body.body) {
                if (child.kind != StatementKind::LetDeclaration) continue;
                const auto& definition = procedural_lets_.at(child.expression->first_token);
                if (names.count(definition.name.text))
                    fail(definition.name, "task argument conflicts with let '" + definition.name.text + "'");
            }
            expand_statement(expand_statement, task.body, std::move(names));
        }
        const auto visit = [&](const auto& self, GenerateSyntax& item, const LetScope* parent,
                               std::optional<std::string> genvar = std::nullopt) -> void {
            LetScope scope{parent, nullptr};
            if (genvar) scope.values.insert(*genvar);
            if (item.kind == GenerateKind::Block) {
                const auto found = generated_lets_.find(item.first_token);
                if (found != generated_lets_.end()) scope.definitions = &found->second;
                for (const auto& child : item.body) {
                    for (const auto& signal : child.declarations) scope.values.insert(signal.name);
                    for (const auto& constant : child.constants) scope.values.insert(constant.name);
                    if (child.function) scope.values.insert(child.function->result.name);
                    if (child.property_declaration) scope.values.insert(child.property_declaration->name);
                    if (child.sequence_declaration) scope.values.insert(child.sequence_declaration->name);
                }
                if (scope.definitions) {
                    for (const auto& entry : *scope.definitions) {
                        if (scope.values.count(entry.first))
                            fail(entry.second.name, "let conflicts with generate declaration '" + entry.first + "'");
                    }
                }
                parent = &scope;
            }
            current_scope = parent;
            if (item.assertion_default) expand_context_disable(item.first_token);
            if (item.property_check) expand_check(*item.property_check, {});
            if (item.assignment) expand_continuous(*item.assignment, {});
            if (item.process) expand_statement(expand_statement, item.process->body, {});
            if (item.function) expand_function(*item.function, {});
            for (auto& child : item.body)
                self(self, child, parent, item.kind == GenerateKind::Loop ? std::optional(item.variable) : std::nullopt);
            for (auto& child : item.else_body) self(self, child, parent);
        };
        for (auto& item : current_module_.generate_items) visit(visit, item, nullptr);

        const auto attach = [&](const auto& self, GenerateSyntax& item) -> void {
            if (item.kind == GenerateKind::Let) {
                if (const auto found = let_captures_.find(item.first_token); found != let_captures_.end()) {
                    for (const auto& name : found->second) {
                        GenerateSyntax capture;
                        capture.variable = name;
                        item.body.push_back(std::move(capture));
                    }
                }
                return;
            }
            for (auto& child : item.body) self(self, child);
            for (auto& child : item.else_body) self(self, child);
        };
        for (auto& item : current_module_.generate_items) attach(attach, item);
    }

    void parse_sequence_declaration(std::optional<SequenceDeclarationSyntax>* generated = nullptr) {
        const auto keyword = expect("sequence");
        const auto name = expect_identifier("sequence name");
        std::vector<SvaFormalSyntax> formals;
        std::map<std::string, ExpressionSpan> formal_defaults;
        if (accept("(") && !accept(")")) {
            if (!current_module_active_ || generate_depth_ != 0 ||
                profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
                fail(current(), "named sequence parameters require module scope in Event Mask",
                     InputDiagnosticKind::Unsupported);
            parse_sva_formals(formals, formal_defaults, "sequence");
        }
        expect(";");
        auto locals = parse_sva_local_variables();
        const auto begin = index_;
        sva_formals_in_scope_ = &formals;
        parse_sva_sequence(false);
        sva_formals_in_scope_ = nullptr;
        const ExpressionSpan body{begin, index_};
        expect(";");
        expect("endsequence");
        if (accept(":")) {
            const auto end_name = expect_identifier("endsequence label");
            if (end_name.text != name.text) fail(end_name, "endsequence label differs from declaration");
        }
        if (locals.empty() && generate_depth_ == 0 &&
            (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment || profile_ == SyntaxProfile::LivenessDevelopment)) {
            for (auto i = body.first_token; i < body.after_last_token; ++i)
                tokens_[i].property_declaration_scope = true;
        }
        SequenceDeclarationSyntax declaration{name.text, keyword.location, body,
            std::move(locals), std::move(formals), std::move(formal_defaults)};
        if (generated) *generated = std::move(declaration);
        else current_module_.sequence_declarations.push_back(std::move(declaration));
    }

    void parse_property_declaration(std::optional<PropertyDeclarationSyntax>* generated = nullptr) {
        const auto keyword = expect("property");
        const auto name = expect_identifier("property name");
        const bool reusable = current_module_active_ && profile_ == SyntaxProfile::FourStateDevelopment;
        const bool liveness = current_module_active_ && profile_ == SyntaxProfile::LivenessDevelopment;
        const bool typed_formals = current_module_active_ && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
        std::vector<SvaFormalSyntax> formals;
        std::map<std::string, ExpressionSpan> formal_defaults;
        if ((reusable || liveness || typed_formals) && accept("(") && !accept(")")) {
            if ((!typed_formals && !liveness) || (generate_depth_ != 0 && (!liveness || generate_scopes_.empty())))
                fail(current(), profile_ == SyntaxProfile::FourStateDevelopment
                    ? "named property parameters are outside the four-state profile"
                    : "typed property parameters require module scope",
                     InputDiagnosticKind::Unsupported);
            parse_sva_formals(formals, formal_defaults, "property");
            if (liveness && std::any_of(formals.begin(), formals.end(), [](const auto& formal) {
                    return formal.kind != SvaFormalKind::Packed;
                }))
                fail(name, "named liveness properties require packed data formals",
                     InputDiagnosticKind::Unsupported);
        }
        expect(";");
        auto locals = parse_sva_local_variables();
        bool falling_edge = false;
        const bool edge_sampling = reusable || profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
        const bool infer_clock = reusable || liveness ||
            (current_module_active_ && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment);
        sva_formals_in_scope_ = &formals;
        bool bare_event_formal = false;
        const auto clock = infer_clock && !at("@") ? std::string{} :
            parse_event_control(nullptr, edge_sampling ? &falling_edge : nullptr, &bare_event_formal, true);
        const auto disabled = parse_disable_iff(";");
        const auto sequence_first = index_;
        parse_property_body(";");
        sva_formals_in_scope_ = nullptr;
        const ExpressionSpan sequence{sequence_first, index_};
        if (!reusable || !at("endproperty")) expect(";");
        expect("endproperty");
        if ((reusable || liveness) && accept(":")) {
            const auto end_name = expect_identifier("endproperty label");
            if (end_name.text != name.text) fail(end_name, "endproperty label differs from declaration");
        }
        PropertyDeclarationSyntax declaration{name.text, keyword.location, clock, sequence, disabled, falling_edge,
            std::move(locals), std::move(formals), std::move(formal_defaults), bare_event_formal};
        if (generated) {
            *generated = std::move(declaration);
        } else if (generate_depth_ == 0) {
            if (liveness)
                for (auto i = sequence.first_token; i < sequence.after_last_token; ++i)
                    tokens_[i].property_declaration_scope = true;
            auto& declarations = current_module_active_
                ? current_module_.property_declarations : standalone_declarations_;
            declarations.push_back(std::move(declaration));
        }
    }

    void parse_property_check(std::optional<Token> label = std::nullopt,
                              std::optional<PropertyCheckSyntax>* generated = nullptr) {
        const auto keyword = advance();
        const bool restriction = keyword.text == "restrict";
        expect("property");
        expect("(");
        PropertyCheckSyntax check;
        check.location = label ? label->location : keyword.location;
        if (label) check.label = label->text;
        if (keyword.text == "assert") {
            check.kind = PropertyCheckKind::Assert;
        } else if (keyword.text == "assume" || restriction) {
            // Formal restrictions constrain the same traces as assumptions.
            check.kind = PropertyCheckKind::Assume;
        } else {
            check.kind = PropertyCheckKind::Cover;
        }
        if (at("@")) {
            const bool edge_sampling = profile_ == SyntaxProfile::FourStateDevelopment ||
                profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
            check.clock = parse_event_control(nullptr, edge_sampling ? &check.falling_edge : nullptr, nullptr, true);
            check.disable_iff = parse_disable_iff(")");
            const auto sequence_first = index_;
            parse_property_body(")");
            check.sequence = ExpressionSpan{sequence_first, index_};
        } else if (current_module_active_ && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
            if (current().kind == TokenKind::Identifier && look().text == ")") {
                const auto begin = index_;
                check.property_reference = advance().text;
                check.sequence = ExpressionSpan{begin, index_};
            } else {
                check.disable_iff = parse_disable_iff(")");
                const auto begin = index_;
                parse_property_body(")");
                check.sequence = ExpressionSpan{begin, index_};
            }
        } else {
            const auto reference_first = index_;
            const auto reference = expect_identifier("property reference");
            check.property_reference = reference.text;
            if (current_module_active_ && (profile_ == SyntaxProfile::FourStateDevelopment ||
                profile_ == SyntaxProfile::LivenessDevelopment) && accept("(") && !accept(")")) {
                if (profile_ != SyntaxProfile::LivenessDevelopment)
                    fail(current(), "named property arguments are outside this development profile",
                         InputDiagnosticKind::Unsupported);
                parse_packed_assertion_actuals();
                expect(")");
            }
            if (current_module_active_ && profile_ == SyntaxProfile::LivenessDevelopment)
                check.sequence = ExpressionSpan{reference_first, index_};
        }
        expect(")");
        if (restriction && !at(";")) {
            fail(current(), "restrict property requires ';' immediately after the property");
        }
        if ((profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                profile_ == SyntaxProfile::FourStateDevelopment) &&
            check.kind != PropertyCheckKind::Cover && at("else")) {
            parse_assertion_diagnostic();
        } else {
            expect(";");
        }
        if (generated) {
            if (!check.sequence &&
                !(profile_ == SyntaxProfile::LivenessDevelopment && check.property_reference)) {
                fail(keyword, "generated property check requires an inline clocked property",
                     InputDiagnosticKind::Unsupported);
            }
            *generated = std::move(check);
        } else if (generate_depth_ == 0) {
            auto& checks = current_module_active_ ? current_module_.property_checks : standalone_checks_;
            if (label && std::any_of(checks.begin(), checks.end(), [&](const auto& previous) {
                        return previous.label == check.label;
                    })) {
                fail(*label, "duplicate property check name '" + label->text + "'");
            }
            checks.push_back(std::move(check));
        }
    }

    void parse_assertion_diagnostic() {
        expect("else");
        const bool block = accept("begin");
        if (!at("$error")) fail(current(), "only $error diagnostic actions are supported for concurrent checks",
                               InputDiagnosticKind::Unsupported);
        advance();
        expect("(");
        if (!at(")")) {
            do {
                const auto& argument = current();
                if (argument.kind != TokenKind::String && argument.kind != TokenKind::Number &&
                    argument.text != "$time") {
                    fail(argument, "assertion $error arguments must be literals or $time",
                         InputDiagnosticKind::Unsupported);
                }
                advance();
            } while (accept(","));
        }
        expect(")");
        expect(";");
        if (block) expect("end");
    }

    bool supports_finite_sequence_composition() const {
        return profile_ == SyntaxProfile::FourStateDevelopment ||
            profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::LivenessDevelopment;
    }

    bool property_operator_at(std::string_view keyword) const {
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment)
            return keyword == "implies" || keyword == "until" || keyword == "until_with";
        if (profile_ == SyntaxProfile::LivenessDevelopment)
            return keyword == "until" || keyword == "until_with" ||
                keyword == "s_until" || keyword == "s_until_with";
        return false;
    }

    bool accept_property_operator() {
        if (!property_operator_at(current().text)) return false;
        advance();
        return true;
    }

    bool parenthesized_property_operator() const {
        if (!at("(")) return false;
        std::size_t nesting = 1;
        for (auto i = index_ + 1; i < tokens_.size(); ++i) {
            const auto& text = tokens_[i].text;
            if (property_operator_at(text)) return true;
            if (text == ";" || (text == ")" && --nesting == 0)) return false;
            if (text == "(") ++nesting;
        }
        return false;
    }

    void parse_sva_sequence(bool allow_implication, std::string_view property_terminator = {},
                            bool stop_before_property_operator = false) {
        const bool previous = in_sva_;
        in_sva_ = true;
        const auto sample_clock = [&]() {
            if (!at("@")) return;
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment || !current_module_active_) {
                fail(current(), "explicit SVA clock handoff requires a module Event Mask property",
                     InputDiagnosticKind::Unsupported);
            }
            bool falling = false;
            parse_event_control(nullptr, &falling);
        };
        sample_clock();
        if (at("not")) {
            fail(current(), "SVA property operator 'not' is outside the finite sequence profile",
                 InputDiagnosticKind::Unsupported);
        }
        do {
            // A sequence expression may begin with a delay, including the
            // consequent of an implication (for example, req |-> ##2 ack).
            // The lowerer represents a leading delay with an implicit true
            // match at the delayed sample.
            if (accept("##"))
                parse_sva_sequence_delay();
            parse_expression();
            parse_repetition_suffix();
            while (accept("##")) {
                parse_sva_sequence_delay();
                sample_clock();
                parse_expression();
                parse_repetition_suffix();
            }
        } while (supports_finite_sequence_composition() &&
                 (accept("or") || accept("and") || accept("intersect") ||
                  accept("within") || accept("throughout")));
        if (allow_implication && (at("|->") || at("|=>"))) {
            advance();
            std::size_t wrappers = 0;
            while (look(wrappers).text == "(") ++wrappers;
            const auto after_clock = wrappers + 5;
            auto keyword = after_clock;
            while (look(keyword).text == "(") ++keyword;
            const auto& response = look(keyword).text;
            const bool nexttime = response == "nexttime" || response == "s_nexttime";
            const bool finite_range = response == "eventually" || response == "s_always";
            const bool event_liveness = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment &&
                look(wrappers).text == "@" && look(wrappers + 1).text == "(" &&
                look(wrappers + 4).text == ")" &&
                (nexttime || finite_range || response == "s_eventually" || response == "always");
            if (event_liveness) {
                for (std::size_t i = 0; i < wrappers; ++i) expect("(");
                bool falling = false;
                parse_event_control(nullptr, &falling);
                for (auto i = after_clock; i < keyword; ++i) expect("(");
                advance();
                if (nexttime) {
                    if (accept("[")) {
                        parse_constant_bound("nexttime offset", true);
                        expect("]");
                    }
                } else if (finite_range || at("[")) {
                    parse_liveness_eventual_range(finite_range);
                }
                parse_expression();
                for (auto i = after_clock; i < keyword; ++i) expect(")");
                for (std::size_t i = 0; i < wrappers; ++i) expect(")");
            } else if (!parse_liveness_temporal(property_terminator)) {
                std::size_t operand = 0;
                while (look(operand).text == "(") ++operand;
                const bool event_property = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
                if (at_sequence_strength(operand) || at_property_abort(operand) ||
                    (event_property && look(operand).text == "if") || parenthesized_property_operator()) {
                    parse_property_body(property_terminator);
                } else {
                    parse_sva_sequence(false, {}, true);
                    if (accept_property_operator()) parse_sva_sequence(false);
                }
            }
            if (at("|->") || at("|=>")) {
                fail(current(), "chained SVA implications are outside the Phase 0 grammar",
                     InputDiagnosticKind::Unsupported);
            }
        }
        if (at("and") || at("or") || at("intersect") || at("throughout") ||
            at("within") || at("iff") ||
            ((at("implies") || at("until") || at("until_with") || at("s_until") || at("s_until_with")) &&
             (!property_operator_at(current().text) || (!stop_before_property_operator && !allow_implication)))) {
            fail(current(), "temporal operator '" + current().text + "' is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        in_sva_ = previous;
    }

    bool parse_liveness_temporal(std::string_view terminator) {
        const bool nexttime = at("nexttime") || at("s_nexttime");
        const bool temporal = nexttime || at("s_eventually") || at("eventually") || at("always") || at("s_always");
        if (temporal && profile_ != SyntaxProfile::LivenessDevelopment)
            fail(current(), current().text + " requires the liveness development profile",
                 InputDiagnosticKind::Unsupported);
        const bool finite_range_required = at("eventually") || at("s_always");
        const bool strong_delay = profile_ == SyntaxProfile::LivenessDevelopment &&
            at("strong") && look().text == "(";
        if (!temporal && !strong_delay) return false;
        const auto keyword = advance();
        if (strong_delay) {
            expect("(");
            if (!accept("##")) {
                parse_expression();
                if (accept("[*")) {
                    parse_constant_bound("liveness repetition lower bound", false);
                    expect(":");
                    if (!accept("$"))
                        fail(current(), "liveness repetition requires an unbounded upper bound",
                             InputDiagnosticKind::Unsupported);
                    expect("]");
                } else if (accept("[")) {
                    expect("+");
                    expect("]");
                } else {
                    fail(keyword, "liveness strong requires ##[m:$] or a positive unbounded repetition",
                         InputDiagnosticKind::Unsupported);
                }
                expect("##");
                if (current().kind != TokenKind::Number)
                    fail(current(), "liveness repetition requires ##0 or ##1",
                         InputDiagnosticKind::Unsupported);
                validate_number(current(), {});
                advance();
            } else {
                if (!at("["))
                    fail(keyword, "liveness strong requires a leading ##[m:$] delay",
                         InputDiagnosticKind::Unsupported);
                parse_liveness_eventual_range();
            }
        } else if (nexttime) {
            if (accept("[")) {
                parse_constant_bound("nexttime offset", true);
                expect("]");
            }
            std::size_t operand = 0;
            while (look(operand).text == "(") ++operand;
            const auto& head = look(operand).text;
            if (head == "nexttime" || head == "s_nexttime" || head == "always" || head == "s_always" ||
                head == "eventually" || head == "s_eventually" || at_sequence_strength(operand) ||
                at_property_abort(operand) || parenthesized_property_operator()) {
                if (++sva_conditional_depth_ > 32)
                    fail(keyword, "nexttime property exceeds the nesting limit", InputDiagnosticKind::Unsupported);
                parse_property_body(terminator);
                --sva_conditional_depth_;
                return true;
            }
        } else if (at("[")) {
            parse_liveness_eventual_range(finite_range_required);
        } else if (finite_range_required) {
            fail(current(), keyword.text + " requires a finite range [m:n]");
        }
        parse_sva_sequence(false);
        if (strong_delay) expect(")");
        return true;
    }

    void parse_liveness_eventual_range(bool finite_range_required = false) {
        expect("[");
        parse_constant_bound("liveness delay lower bound", true);
        expect(":");
        if (finite_range_required && at("$"))
            fail(current(), "this liveness operator requires a finite upper bound");
        if (!accept("$")) parse_constant_bound("liveness delay upper bound", true);
        expect("]");
    }

    void parse_sva_sequence_delay() {
        if (at("[*") || (at("[") && look().text == "+" && look(2).text == "]")) {
            fail(current(), "unbounded sequence delay is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (!accept("[")) {
            if (accept("(")) {
                parse_constant_bound("sequence delay", true);
                expect(")");
            } else if (current().kind == TokenKind::Number) {
                validate_number(current(), {});
                advance();
            } else {
                if (at("$")) {
                    fail(current(), "unbounded sequence or repetition bounds are unsupported",
                         InputDiagnosticKind::Unsupported);
                }
                expect_identifier("sequence delay constant");
            }
            return;
        }
        const auto minimum = parse_constant_bound(
            "sequence delay lower bound", true);
        expect(":");
        const auto maximum = parse_constant_bound(
            "sequence delay upper bound", true);
        if (minimum.has_value() && maximum.has_value() &&
            *maximum < *minimum) {
            fail(current(),
                "sequence delay upper bound must be at least its lower bound");
        }
        expect("]");
    }

    void parse_repetition_suffix() {
        const bool counted = at("[") && (look().text == "->" || look().text == "=");
        if (counted) {
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                fail(look(), "goto and nonconsecutive repetition require the Event Mask synthesis profile",
                     InputDiagnosticKind::Unsupported);
            }
            advance();
            advance();
        }
        if (at("[") && look().text == "+" && look(2).text == "]") {
            fail(look(), "unbounded repetition is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (!counted && !accept("[*")) return;
        if (at("]")) {
            fail(current(), "unbounded repetition is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        const auto minimum = parse_constant_bound("repetition lower bound", false);
        auto maximum = minimum;
        if (accept(":")) {
            maximum = parse_constant_bound("repetition upper bound", false);
        }
        if (maximum.has_value() && minimum.has_value() &&
            *maximum < *minimum) {
            fail(current(), "repetition upper bound must be at least its lower bound");
        }
        expect("]");
    }

    std::optional<std::uint64_t> parse_constant_bound(const std::string& context,
                                                      bool allow_zero) {
        if (current().kind != TokenKind::Number ||
            binary_operator_precedence(look().text) >= 0 || look().text == "?") {
            if (at("$")) {
                fail(current(), "unbounded sequence or repetition bounds are unsupported",
                     InputDiagnosticKind::Unsupported);
            }
            parse_expression();
            return std::nullopt;
        }
        // Sized literals must be interpreted with their declared width and signedness.
        // Leave their numeric checks to the same typed evaluator used by lowering.
        if (current().text.find('\'') != std::string::npos) {
            validate_number(current(), {});
            advance();
            return std::nullopt;
        }
        auto digits = current().text;
        digits.erase(std::remove(digits.begin(), digits.end(), '_'), digits.end());
        std::uint64_t value = 0;
        const auto result = std::from_chars(digits.data(),
                                            digits.data() + digits.size(), value,
                                            10);
        if (result.ec != std::errc{} || result.ptr != digits.data() + digits.size()) {
            parse_expression();
            return std::nullopt;
        }
        if (!allow_zero && value == 0) {
            fail(current(), context + " must be positive in Phase 0", InputDiagnosticKind::Unsupported);
        }
        advance();
        return value;
    }

    void parse_generate_region() {
        expect("generate");
        ++generate_depth_;
        while (!at_end() && !at("endgenerate")) {
            auto item = parse_generate_item();
            if (item) current_module_.generate_items.push_back(std::move(*item));
        }
        expect("endgenerate");
        --generate_depth_;
    }

    void parse_dpi_export() {
        expect("export");
        expect("\"DPI-C\"");
        expect("function");
        const auto& name = expect_identifier("DPI-C export");
        if (!generate_scopes_.back().pending_dpi_exports.emplace(name.text, token_order(name)).second)
            fail(name, "duplicate DPI-C export");
        dpi_stub_names_.insert(name.text);
        dpi_stub_name_tokens_.insert(token_order(name));
        expect(";");
    }

    void parse_dpi_stub() {
        expect("function");
        expect("automatic");
        expect("int");
        const auto& name = expect_identifier("DPI-C stub");
        generate_scopes_.back().pending_dpi_exports.erase(name.text);
        dpi_stub_name_tokens_.insert(token_order(name));
        expect("(");
        expect("output");
        expect("bit");
        expect("[");
        const auto& bound = current();
        if (bound.kind != TokenKind::Number || bound.text.find_first_not_of("0123456789") != std::string::npos)
            fail(bound, "DPI-C stub output requires a literal packed bound", InputDiagnosticKind::Unsupported);
        advance();
        expect(":");
        expect("0");
        expect("]");
        expect_identifier("DPI-C stub output");
        expect(")");
        expect(";");
        if (!accept("return") || !accept("0") || !at(";")) {
            fail(current(), "DPI-C stub body must only return zero", InputDiagnosticKind::Unsupported);
        }
        expect(";");
        expect("endfunction");
        if (accept(":")) {
            const auto& label = expect_identifier("DPI-C stub end label");
            if (label.text != name.text) fail(label, "DPI-C stub end label differs from declaration");
            dpi_stub_name_tokens_.insert(token_order(label));
        }
    }

    bool assertion_default_at() const {
        return profile_ == SyntaxProfile::EventMaskSynthesisDevelopment &&
            (at("clocking") || (at("default") && (look().text == "clocking" || look().text == "disable")));
    }

    std::optional<GenerateSyntax> parse_generate_item() {
        if (at("covergroup"))
            fail(current(), "covergroup in generate is outside the static coverage profile",
                 InputDiagnosticKind::Unsupported);
        parse_synthesis_attributes();
        if (assertion_default_at()) {
            const bool local = !generate_scopes_.empty();
            auto& defaults = local ? generate_scopes_.back().assertions : module_assertion_defaults_;
            GenerateSyntax item;
            item.first_token = index_;
            item.location = current().location;
            item.assertion_default = true;
            const auto source = local ? index_ : current_module_.first_token;
            if (at("default") && look().text == "disable") parse_default_disable(defaults, source);
            else parse_assertion_clocking(defaults, source);
            item.after_last_token = index_;
            if (local) return item;
            return std::nullopt;
        }
        reject_unsupported_clocking_declaration();
        const auto first = index_;
        const auto location = current().location;
        const bool synthesis = profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
        const auto parse_control = [&] {
            return synthesis || profile_ == SyntaxProfile::FourStateDevelopment
                ? parse_constant_expression_span() : parse_expression_span();
        };
        if (accept("if")) {
            expect("(");
            const auto condition = parse_control();
            expect(")");
            GenerateSyntax node;
            node.kind = GenerateKind::Conditional;
            node.location = location;
            node.condition = condition;
            node.first_token = first;
            node.body.push_back(parse_generate_branch());
            if (accept("else")) {
                node.else_body.push_back(parse_generate_branch());
            }
            node.after_last_token = index_;
            return node;
        }
        if (accept("case")) {
            if (!synthesis && profile_ != SyntaxProfile::FourStateDevelopment &&
                profile_ != SyntaxProfile::LivenessDevelopment) {
                fail(tokens_[first], "generate case requires the event-mask, four-state or liveness development profile",
                     InputDiagnosticKind::Unsupported);
            }
            expect("(");
            GenerateSyntax node;
            node.kind = GenerateKind::Case;
            node.location = location;
            node.condition = parse_control();
            node.first_token = first;
            expect(")");
            bool seen_default = false;
            while (!at_end() && !at("endcase")) {
                auto& labels = node.case_labels.emplace_back();
                if (accept("default")) {
                    if (seen_default) fail(tokens_[index_ - 1], "generate case has multiple default arms");
                    seen_default = true;
                    accept(":");
                } else {
                    do {
                        labels.push_back(parse_control());
                    } while (accept(","));
                    expect(":");
                }
                node.body.push_back(parse_generate_branch());
            }
            if (node.body.empty()) fail(current(), "generate case requires at least one arm");
            expect("endcase");
            node.after_last_token = index_;
            return node;
        }
        if (accept("for")) {
            expect("(");
            accept("genvar");
            const auto variable = expect_identifier("generate loop variable");
            expect("=");
            const auto initial_value = parse_control();
            expect(";");
            const auto condition = parse_control();
            expect(";");
            const auto update = parse_loop_update(variable, "generate-for update must assign the declared genvar",
                                                  synthesis);
            expect(")");
            GenerateSyntax node;
            node.kind = GenerateKind::Loop;
            node.location = location;
            node.variable = variable.text;
            node.update_variable = variable.text;
            node.initial_value = initial_value;
            node.condition = condition;
            node.update_value = update.expression;
            node.update_increment = update.increment;
            node.first_token = first;
            node.body.push_back(parse_generate_branch(variable.text));
            node.after_last_token = index_;
            return node;
        }
        if (at("begin")) {
            return parse_generate_branch();
        }
        if (at("let")) {
            if (generate_scopes_.empty())
                fail(current(), "a generated let requires a lexical generate block",
                     InputDiagnosticKind::Unsupported);
            GenerateSyntax item;
            item.kind = GenerateKind::Let;
            item.location = location;
            item.first_token = first;
            parse_module_let();
            item.after_last_token = index_;
            return item;
        }
        if (profile_ == SyntaxProfile::FourStateDevelopment && !generate_scopes_.empty()) {
            if (at("export")) {
                parse_dpi_export();
                return std::nullopt;
            }
            if (at("function") && look().text == "automatic" && look(2).text == "int" &&
                generate_scopes_.back().pending_dpi_exports.count(look(3).text)) {
                parse_dpi_stub();
                return std::nullopt;
            }
        }
        if (at("initial") && starts_startup_parameter_check()) return parse_startup_parameter_checks();
        if (at("initial") && (synthesis || profile_ == SyntaxProfile::FourStateDevelopment))
            return parse_startup_assertion();
        if (at("$fatal") && (synthesis || profile_ == SyntaxProfile::FourStateDevelopment)) {
            GenerateSyntax node;
            node.location = location;
            node.first_token = first;
            node.elaboration_fatal = parse_elaboration_fatal();
            node.after_last_token = index_;
            return node;
        }
        if (at("assign")) {
            GenerateSyntax node;
            node.kind = GenerateKind::Other;
            node.location = location;
            node.first_token = first;
            node.assignment = parse_continuous_assignment();
            node.after_last_token = index_;
            return node;
        } else if (at("localparam") || at("parameter")) {
            GenerateSyntax node;
            node.kind = GenerateKind::Other;
            node.location = location;
            node.first_token = first;
            parse_parameter_declaration(true, &node.constants);
            if (!generate_scopes_.empty()) {
                for (const auto& value : node.constants) {
                    generate_scopes_.back().values.emplace(value.name, GenerateValue{
                        {value.type, value.is_signed, value.packed_range, value.enum_type,
                            value.packed_fields, value.additional_packed_ranges}, unpacked_dimensions(value)});
                }
            }
            node.after_last_token = index_;
            return node;
        } else if (at("typedef") && (synthesis || profile_ == SyntaxProfile::FourStateDevelopment)) {
            parse_typedef();
        } else if (at("function") && (synthesis || profile_ == SyntaxProfile::FourStateDevelopment)) {
            if (generate_scopes_.empty()) reject_unscoped_generate_function();
            GenerateSyntax node;
            node.location = location;
            node.first_token = first;
            node.function = parse_function_declaration();
            node.after_last_token = index_;
            return node;
        } else if (!at("enum") && (packed_type_at() || integer_signal_at())) {
            GenerateSyntax node;
            node.kind = GenerateKind::Other;
            node.location = location;
            node.first_token = first;
            node.declarations = parse_signal_declaration(SignalScope::Generate);
            if (!generate_scopes_.empty()) {
                for (const auto& value : node.declarations) {
                    generate_scopes_.back().values.emplace(value.name, GenerateValue{
                        {value.type, value.is_signed, value.packed_range, value.enum_type,
                            value.packed_fields, value.additional_packed_ranges}, unpacked_dimensions(value)});
                }
            }
            node.after_last_token = index_;
            return node;
        } else if ((synthesis || profile_ == SyntaxProfile::FourStateDevelopment ||
                    profile_ == SyntaxProfile::LivenessDevelopment) &&
                   (property_check_at() || labeled_property_check())) {
            GenerateSyntax node;
            node.location = location;
            node.first_token = first;
            std::optional<Token> label;
            if (labeled_property_check()) {
                label = advance();
                expect(":");
            }
            parse_property_check(label, &node.property_check);
            node.after_last_token = index_;
            return node;
        } else if (profile_ == SyntaxProfile::LivenessDevelopment && (at("property") || at("sequence"))) {
            GenerateSyntax node;
            node.location = location;
            node.first_token = first;
            if (at("property")) parse_property_declaration(&node.property_declaration);
            else parse_sequence_declaration(&node.sequence_declaration);
            node.after_last_token = index_;
            return node;
        } else if (at("sequence")) {
            reject_sequence_declaration();
        } else if (at("always") || at("always_comb") || at("always_ff") || at("always_latch")) {
            GenerateSyntax node;
            node.kind = GenerateKind::Other;
            node.location = location;
            node.first_token = first;
            node.process = parse_process();
            node.after_last_token = index_;
            return node;
        } else if (current().kind == TokenKind::Identifier &&
                   current().text.front() != '$') {
            GenerateSyntax node;
            node.kind = GenerateKind::Instance;
            node.location = location;
            node.first_token = first;
            node.instance = parse_module_instantiation();
            node.after_last_token = index_;
            return node;
        } else {
            fail(current(), "unsupported generate construct " + describe(current()));
        }
        GenerateSyntax node;
        node.kind = GenerateKind::Other;
        node.location = location;
        node.first_token = first;
        node.after_last_token = index_;
        return node;
    }

    bool starts_startup_parameter_check() const {
        auto cursor = index_ + 1;
        if (tokens_[cursor].text == "begin") {
            ++cursor;
            if (tokens_[cursor].text == ":") cursor += 2;
        }
        if (cursor + 1 >= source_end_ || tokens_[cursor].text != "if" ||
            tokens_[cursor + 1].text != "(") return false;
        std::size_t depth = 1;
        cursor += 2;
        while (cursor < source_end_ && depth != 0) {
            const auto& token = tokens_[cursor++].text;
            if (token == "(") ++depth;
            else if (token == ")") --depth;
        }
        if (cursor < source_end_ && tokens_[cursor].text == "begin") ++cursor;
        return cursor < source_end_ && tokens_[cursor].text == "$fatal";
    }

    GenerateSyntax parse_startup_parameter_checks() {
        GenerateSyntax item;
        item.first_token = index_;
        item.location = expect("initial").location;
        const bool block = accept("begin");
        std::optional<std::string> label;
        if (block && accept(":")) label = expect_identifier("startup block label").text;
        do {
            expect("if");
            expect("(");
            const auto condition = parse_constant_expression_span();
            expect(")");
            const bool branch_block = accept("begin");
            const auto fatal = current().location;
            auto message = parse_elaboration_fatal();
            if (branch_block) expect("end");
            item.startup_parameter_checks.push_back({fatal, condition, std::move(message)});
        } while (block && at("if"));
        if (block) {
            expect("end");
            if (accept(":")) {
                const auto& end_label = expect_identifier("startup end block label");
                if (!label || end_label.text != *label)
                    fail(end_label, "startup end block label differs from declaration");
            }
        }
        item.after_last_token = index_;
        return item;
    }

    GenerateSyntax parse_startup_assertion() {
        GenerateSyntax item;
        item.first_token = index_;
        item.location = expect("initial").location;
        const bool block = accept("begin");
        std::optional<std::string> block_label;
        if (block && accept(":")) block_label = expect_identifier("startup block label").text;
        const bool delayed = accept("#");
        if (delayed) {
            const auto delay = advance();
            if (delay.kind != TokenKind::Number || delay.text.empty() ||
                delay.text.find_first_not_of("0123456789") != std::string::npos)
                fail(delay, "startup assertion delay must be a decimal integer",
                     InputDiagnosticKind::Unsupported);
            if (profile_ == SyntaxProfile::FourStateDevelopment && delay.text.find_first_not_of('0') != std::string::npos)
                fail(delay, "four-state startup checks require zero delay", InputDiagnosticKind::Unsupported);
            if (current().leading_space == 0 &&
                (at("s") || at("ms") || at("us") || at("ns") || at("ps") || at("fs"))) advance();
            if (block) accept(";");
        }
        StatementSyntax setup;
        setup.kind = StatementKind::Block;
        setup.location = item.location;
        if (block && !delayed) {
            parse_block_declarations(setup);
            while (!at("assert") && !(look().text == ":" && look(2).text == "assert")) {
                if (at_end() || at("end")) fail(current(), "startup block must end with an immediate assertion");
                setup.body.push_back(parse_statement());
            }
        }
        std::optional<std::string> label;
        if (current().kind == TokenKind::Identifier && look().text == ":") {
            label = advance().text;
            expect(":");
        }
        const auto assertion = expect("assert").location;
        expect("(");
        allow_case_equality_ = true;
        const auto condition = parse_expression_span();
        allow_case_equality_ = false;
        expect(")");
        if (at("else")) parse_assertion_diagnostic();
        else expect(";");
        if (block) {
            expect("end");
            if (accept(":")) {
                const auto& end_label = expect_identifier("startup end block label");
                if (!block_label || end_label.text != *block_label)
                    fail(end_label, "startup end block label differs from declaration");
            }
        }
        item.startup_assertion = StartupAssertionSyntax{assertion, std::move(label), condition};
        if (!setup.body.empty() || !setup.local_declarations.empty())
            item.startup_assertion->setup = std::move(setup);
        item.after_last_token = index_;
        return item;
    }

    std::string parse_elaboration_fatal() {
        expect("$fatal");
        std::string message;
        if (accept("(")) {
            if (!at(")")) {
                const auto code = advance();
                if (code.text != "0" && code.text != "1" && code.text != "2")
                    fail(code, "elaboration $fatal requires a literal finish code of 0, 1 or 2");
                if (accept(",")) {
                    const auto format = advance();
                    if (format.kind != TokenKind::String)
                        fail(format, "elaboration $fatal requires a literal message format");
                    message = format.text;
                    while (accept(",")) parse_constant_expression_span();
                }
            }
            expect(")");
        }
        expect(";");
        return message;
    }

    void reject_unscoped_generate_function() {
        fail(current(), "generate-local function requires a begin/end generate block",
             InputDiagnosticKind::Unsupported);
    }

    GenerateSyntax parse_generate_branch(const std::string& genvar = {}) {
        if (at("function") && (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                               profile_ == SyntaxProfile::FourStateDevelopment)) {
            reject_unscoped_generate_function();
        }
        const bool single_item_scope = (profile_ == SyntaxProfile::FourStateDevelopment ||
            profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) &&
            (at("typedef") || at("let") || property_check_at() || labeled_property_check() || assertion_default_at());
        if (!at("begin") && !single_item_scope) {
            auto item = parse_generate_item();
            if (!item) {
                fail(current(), "expected a generate branch item");
            }
            return std::move(*item);
        }
        const auto first = index_;
        const auto location = current().location;
        std::string label;
        if (!single_item_scope) {
            expect("begin");
            if (accept(":")) label = expect_identifier("generate block label").text;
        }
        GenerateSyntax block;
        block.kind = GenerateKind::Block;
        block.label = std::move(label);
        block.location = location;
        block.first_token = first;
        generate_scopes_.emplace_back();
        generate_scopes_.back().first_token = first;
        if (!genvar.empty()) {
            generate_scopes_.back().values.emplace(genvar, GenerateValue{
                {ScalarType::Integer, true, std::nullopt}, {}});
        }
        while (!at_end() && !at("end")) {
            auto item = parse_generate_item();
            if (item) {
                auto& implicit = generate_scopes_.back().constants;
                if (!implicit.empty()) {
                    implicit.insert(implicit.end(), std::make_move_iterator(item->constants.begin()),
                        std::make_move_iterator(item->constants.end()));
                    std::stable_sort(implicit.begin(), implicit.end(), [](const auto& left, const auto& right) {
                        return left.token_order < right.token_order;
                    });
                    item->constants = std::move(implicit);
                    implicit.clear();
                }
                block.body.push_back(std::move(*item));
            }
            if (single_item_scope) break;
        }
        const auto& exports = generate_scopes_.back().pending_dpi_exports;
        if (!exports.empty())
            fail(tokens_[exports.begin()->second], "DPI-C export needs a supported stub in the same generate block",
                 InputDiagnosticKind::Unsupported);
        auto& defaults = generate_scopes_.back().assertions;
        if (defaults.default_clocking || defaults.disable || !defaults.clocks.empty()) {
            generated_assertion_defaults_.emplace(first, std::move(defaults));
        }
        generate_scopes_.pop_back();
        if (!single_item_scope) {
            expect("end");
            if (accept(":")) {
                const auto end_label = expect_identifier("generate end block label");
                if (end_label.text != block.label)
                    fail(end_label, "generate end block label differs from declaration");
            }
        }
        block.after_last_token = index_;
        return block;
    }

    BindSyntax parse_bind() {
        BindSyntax binding;
        binding.location = expect("bind").location;
        binding.target = expect_identifier("bind target").text;
        while (accept(".")) {
            binding.hierarchical = true;
            binding.target += "." + expect_identifier("bind target instance").text;
            if (accept("[")) {
                const auto& index = advance();
                std::uint64_t value = 0;
                const auto parsed = std::from_chars(index.text.data(), index.text.data() + index.text.size(), value);
                if (index.kind != TokenKind::Number || parsed.ec != std::errc{} ||
                    parsed.ptr != index.text.data() + index.text.size()) {
                    fail(index, "bind target indices must be nonnegative decimal literals",
                         InputDiagnosticKind::Unsupported);
                }
                expect("]");
                binding.target += "[" + std::to_string(value) + "]";
            }
        }
        if (at(":")) {
            fail(current(), "bind target instance lists are unsupported", InputDiagnosticKind::Unsupported);
        }
        binding.instance = parse_module_instantiation();
        return binding;
    }

    InstanceSyntax parse_module_instantiation() {
        const auto module_type = expect_identifier("module type");
        InstanceSyntax instance;
        instance.module_type = module_type.text;
        instance.location = module_type.location;
        std::vector<ParameterOverrideSyntax> parameter_overrides;
        if (accept("#")) {
            expect("(");
            if (!at(")")) {
                do {
                    ParameterOverrideSyntax override;
                    override.location = current().location;
                    if (accept(".")) {
                        override.name = expect_identifier("named parameter override").text;
                        expect("(");
                        override.value = parse_expression_span();
                        expect(")");
                    } else {
                        override.value = parse_expression_span();
                    }
                    parameter_overrides.push_back(std::move(override));
                } while (accept(","));
            }
            expect(")");
        }
        const auto instance_name = expect_identifier("instance name");
        instance.instance_name = instance_name.text;
        instance.parameter_overrides = std::move(parameter_overrides);
        expect("(");
        const auto parse_actual = [&]() -> ExpressionSpan {
            const auto begin = index_;
            if (at(",") || at(")")) return {begin, begin};
            if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && (at("posedge") || at("negedge"))) {
                advance();
                expect_identifier("checker event actual clock signal");
                if (!at(",") && !at(")"))
                    fail(current(), "checker event actual requires one scalar identifier without a qualifier",
                         InputDiagnosticKind::Unsupported);
                return {begin, index_};
            }
            return parse_expression_span();
        };
        if (!at(")")) {
            do {
                if (accept(".")) {
                    if (!accept("*")) {
                        const auto name_index = index_;
                        PortConnectionSyntax connection;
                        connection.location = current().location;
                        connection.formal_name = expect_identifier("named port connection").text;
                        if (at(",") || at(")")) {
                            connection.actual = {name_index, name_index + 1};
                            connection.implicit_named = true;
                        } else {
                            expect("(");
                            connection.actual = parse_actual();
                            expect(")");
                        }
                        instance.port_connections.push_back(std::move(connection));
                        continue;
                    }
                    if (instance.wildcard_port_connection) {
                        fail(tokens_[index_ - 1], "duplicate wildcard port connection");
                    }
                    instance.wildcard_port_connection = true;
                    continue;
                }
                PortConnectionSyntax connection;
                connection.location = current().location;
                connection.actual = parse_actual();
                instance.port_connections.push_back(std::move(connection));
            } while (accept(","));
        }
        expect(")");
        expect(";");
        return instance;
    }

    ExpressionSpan parse_constant_expression_span() {
        const auto prior = in_constant_expression_;
        in_constant_expression_ = true;
        const auto span = parse_expression_span();
        in_constant_expression_ = prior;
        return span;
    }

    ExpressionSpan parse_constant_initializer_span(std::size_t owner) {
        const auto previous = initializer_order_;
        initializer_order_ = owner - 1;
        const auto result = parse_constant_expression_span();
        initializer_order_ = previous;
        return result;
    }

    std::string register_type_width_query(const PackedType& type, const SourceLocation& location,
                                          std::size_t start, bool cast = false,
                                          std::optional<std::size_t> owner_depth = std::nullopt,
                                          std::string_view stable_package_name = {},
                                          std::vector<ParameterSyntax>* local_constants = nullptr,
                                          std::vector<PackedRangeSyntax> dimensions = {}) {
        const auto name = !stable_package_name.empty()
            ? std::string(type_width_prefix) + "package-let/" + std::string(stable_package_name)
            : std::string(type_width_prefix) + (active_package_.empty()
                ? "module/" + current_module_.name : "package/" + active_package_ + "::") + "/" + std::to_string(start);
        if (!stable_package_name.empty() && package_constant_index_.count(name)) return name;
        ParameterSyntax query{name, location, type.scalar, type.is_signed, std::nullopt, true,
            type.range, std::nullopt, initializer_order_.value_or(start), type.fields, {}, type.additional_ranges,
            std::nullopt, std::nullopt, true};
        query.width_query_dimensions = std::move(dimensions);
        const auto depth = owner_depth.value_or(generate_scopes_.size());
        if (local_constants) {
            local_constants->push_back(std::move(query));
        } else if (depth != 0) {
            if (cast) query.enum_type = type.enum_type;
            generate_scopes_[depth - 1].constants.push_back(std::move(query));
        } else if (active_package_.empty()) current_module_.localparams.push_back(std::move(query));
        else add_package_constant(std::move(query));
        return name;
    }

    static std::vector<PackedRangeSyntax> unpacked_dimensions(const ParameterSyntax& value) {
        if (value.unpacked_range) return {*value.unpacked_range};
        return {};
    }

    template <typename Declaration>
    static std::vector<PackedRangeSyntax> unpacked_dimensions(const Declaration& value) {
        if (!value.unpacked_range) return {};
        std::vector<PackedRangeSyntax> dimensions{*value.unpacked_range};
        dimensions.insert(dimensions.end(), value.additional_unpacked_ranges.begin(),
                          value.additional_unpacked_ranges.end());
        return dimensions;
    }

    std::optional<PackedType> packed_signal_type(const std::string& name,
                                                 std::vector<PackedRangeSyntax>* dimensions = nullptr,
                                                 std::size_t* owner_depth = nullptr) const {
        const auto local = active_local_types_.find(name);
        if (local != active_local_types_.end()) return local->second;
        if (active_subprogram_types_) {
            const auto found = active_subprogram_types_->find(name);
            if (found != active_subprogram_types_->end()) return found->second;
        }
        for (auto depth = generate_scopes_.size(); depth > 0; --depth) {
            const auto& values = generate_scopes_[depth - 1].values;
            const auto found = values.find(name);
            if (found == values.end()) continue;
            if (!dimensions && !found->second.unpacked.empty()) return std::nullopt;
            if (dimensions) *dimensions = found->second.unpacked;
            if (owner_depth) *owner_depth = depth;
            return found->second.type;
        }
        if (owner_depth) *owner_depth = 0;
        const auto type_of = [&](const auto& value) -> std::optional<PackedType> {
            if (!dimensions && value.unpacked_range) return std::nullopt;
            if (dimensions) *dimensions = unpacked_dimensions(value);
            return PackedType{value.type, value.is_signed, value.packed_range, value.enum_type,
                              value.packed_fields, value.additional_packed_ranges};
        };
        for (const auto& signal : current_module_.signals)
            if (signal.name == name) return type_of(signal);
        // Event Mask classifies some memory candidates as combinational arrays after parsing.
        for (const auto& memory : current_module_.memories) {
            if (memory.element.name != name) continue;
            if (!dimensions) return std::nullopt;
            auto type = type_of(memory.element);
            dimensions->push_back(memory.index_range);
            return type;
        }
        for (const auto& port : current_module_.ports)
            if (port.name == name) return type_of(port);
        for (const auto* declarations : {&current_module_.localparams, &current_module_.parameters}) {
            for (const auto& parameter : *declarations) {
                if (parameter.name == name && parameter.type != ScalarType::Untyped) return type_of(parameter);
            }
        }
        return std::nullopt;
    }

    // A width query discards the index before lowering, so unresolved operands
    // must be diagnosed here even though the index value is never evaluated.
    void check_width_index_name(const Token& name) const {
        if (at("::")) return; // The scoped operand parser checks package members.
        if (at("(")) {
            if (current_module_.functions.count(name.text) || module_lets_.count(name.text)) return;
        } else {
            std::vector<PackedRangeSyntax> dimensions;
            if (packed_signal_type(name.text, &dimensions) && (dimensions.empty() || at("["))) return;
            for (const auto* declarations : {&current_module_.parameters, &current_module_.localparams}) {
                for (const auto& parameter : *declarations) {
                    if (parameter.name == name.text && parameter.type == ScalarType::Untyped &&
                        !parameter.unpacked_range) return;
                }
            }
        }
        fail(name, "$bits element index requires an integral expression with declared operands",
             InputDiagnosticKind::Unsupported);
    }

    std::optional<PackedRangeSyntax> parse_width_query_index(bool allow_part_select) {
        const auto previous = in_width_index_;
        in_width_index_ = true;
        const auto left = parse_constant_expression_span();
        in_width_index_ = previous;
        if (allow_part_select && accept(":")) {
            const auto right = parse_constant_expression_span();
            expect("]");
            return PackedRangeSyntax{left, right};
        }
        if (at(":") || at("+:") || at("-:")) {
            fail(current(), "$bits part-select operands are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect("]");
        return std::nullopt;
    }

    void parse_type_width_query() {
        const auto start = index_;
        const auto keyword = expect("$bits");
        if (active_package_.empty() && !current_module_active_) {
            fail(keyword, "$bits of a packed type requires module or package scope", InputDiagnosticKind::Unsupported);
        }
        expect("(");
        if (is_checker_event(current()))
            fail(current(), "checker event input has no packed data width", InputDiagnosticKind::Unsupported);
        std::optional<PackedType> expression_type;
        const bool expression_scope = active_subprogram_types_ || (current_module_active_ && active_package_.empty());
        std::vector<PackedRangeSyntax> dimensions;
        auto owner_depth = generate_scopes_.size();
        if (expression_scope && look().text == "[") {
            expression_type = packed_signal_type(current().text, &dimensions, &owner_depth);
        }
        if (!expression_type && (packed_type_at() || integer_signal_at()) && look().text != ".") {
            owner_depth = generate_scopes_.size();
            expression_type = parse_optional_parameter_type(&owner_depth);
        } else if (expression_scope && current().kind == TokenKind::Identifier) {
            const auto& expression_name = advance();
            if (!expression_type) expression_type = packed_signal_type(expression_name.text, &dimensions, &owner_depth);
            if (!expression_type) {
                fail(expression_name, "$bits expression must name a supported packed value, fixed array or array element",
                     InputDiagnosticKind::Unsupported);
            }
            while (at("[") || at(".")) {
                auto& type = *expression_type;
                if (accept("[")) {
                    // A constant part-select on an integral vector has its own
                    // width, evaluated in the query scope rather than the declaration scope.
                    const bool vector = dimensions.empty() && type.range &&
                        type.additional_ranges.empty() && type.fields.empty();
                    if (const auto range = parse_width_query_index(vector)) {
                        type = PackedType{ScalarType::Logic, false, range};
                        owner_depth = generate_scopes_.size();
                        continue;
                    }
                    if (!dimensions.empty()) {
                        dimensions.erase(dimensions.begin());
                    } else if (type.range) {
                        type.is_signed = type.range->signed_element;
                        if (type.additional_ranges.empty()) {
                            type.range.reset();
                            if (type.fields.empty()) {
                                type.scalar = ScalarType::Logic;
                                type.enum_type.reset();
                            }
                        } else {
                            type.range = std::move(type.additional_ranges.front());
                            type.additional_ranges.erase(type.additional_ranges.begin());
                        }
                    } else {
                        fail(current(), "$bits element selection requires a declared array dimension",
                             InputDiagnosticKind::Unsupported);
                    }
                    continue;
                }
                if (!dimensions.empty() || type.range || !type.additional_ranges.empty() || type.fields.empty()) {
                    fail(current(), "$bits member selection requires a scalar packed aggregate",
                         InputDiagnosticKind::Unsupported);
                }
                advance();
                const auto member = expect_identifier("packed aggregate member");
                const auto field = std::find_if(type.fields.begin(), type.fields.end(), [&](const auto& item) {
                    return item.name == member.text;
                });
                if (field == type.fields.end()) fail(member, "unknown packed aggregate member '" + member.text + "'");
                type = PackedType{field->type, field->is_signed, field->packed_range, field->enum_type,
                    field->fields, field->additional_packed_ranges};
            }
        } else {
            fail(current(), "$bits requires a supported packed data type or packed signal expression",
                 InputDiagnosticKind::Unsupported);
        }
        const auto& type = *expression_type;
        if (type.scalar == ScalarType::Untyped) {
            fail(current(), "$bits requires a supported packed data type or packed signal expression",
                 InputDiagnosticKind::Unsupported);
        }
        expect(")");

        // Keep the operand tokens and source locations in the archived span.
        // Evaluate declaration bounds where the operand was declared, before nested scopes can shadow them.
        tokens_[start].text = register_type_width_query(
            type, keyword.location, start, false, owner_depth, {}, nullptr, std::move(dimensions));
    }

    bool parse_packed_cast() {
        if (look().text != "'" && !(look().text == "::" && look(3).text == "'")) return false;
        const auto start = index_;
        auto end = start;
        const auto name = read_scoped_name(tokens_, end, source_end_);
        if (end >= source_end_ || tokens_[end].text != "'") return false;
        if (!tokens_[start].packed_cast) {
            std::size_t owner_depth = 0;
            const bool builtin_int = name == "int";
            const PackedType int_type{ScalarType::Integer, true, std::nullopt, std::nullopt, {}, {}};
            const auto* type = builtin_int ? &int_type : find_packed_type(name, &owner_depth);
            if (!type) return false;
            const bool product_cast = profile_ == SyntaxProfile::ExpandedReleased &&
                (builtin_int || type->enum_type);
            if ((profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                 profile_ != SyntaxProfile::FourStateDevelopment && !product_cast) ||
                (active_package_.empty() && !current_module_active_)) {
                fail(current(), "static packed casts require module or package scope and a supporting profile (R0.10 for int and enum casts)",
                     InputDiagnosticKind::Unsupported);
            }
            const auto location = current().location;
            const auto width_scope = width_alias_scope(*type, owner_depth);
            std::shared_ptr<const PortSyntax> aggregate;
            if (!type->fields.empty()) {
                auto layout = *type;
                if (width_scope != generate_scopes_.size())
                    capture_type_bounds(layout, location, width_scope, start, false);
                aggregate = std::make_shared<PortSyntax>(PortSyntax{name, location, PortDirection::Input,
                    layout.scalar, layout.is_signed, std::move(layout.range), std::move(layout.fields),
                    std::move(layout.enum_type), std::move(layout.additional_ranges)});
            }
            tokens_[start].packed_cast = std::make_shared<PackedCastType>(PackedCastType{
                register_type_width_query(*type, location, start, true, width_scope),
                type->enum_type, type->is_signed, std::move(aggregate)});
        }
        index_ = end;
        expect("'");
        expect("(");
        parse_expression();
        expect(")");
        return true;
    }

    bool parse_size_cast() {
        const auto start = index_;
        auto apostrophe = start + 1;
        if (current().kind == TokenKind::Identifier && look().text == "::" && look(3).text == "'") {
            apostrophe += 2;
        } else if (current().text == "$bits" && look().text == "(") {
            std::size_t depth = 0;
            apostrophe = start + 1;
            for (; apostrophe < source_end_; ++apostrophe) {
                if (tokens_[apostrophe].text == "(") ++depth;
                else if (tokens_[apostrophe].text == ")") {
                    if (depth == 0) break;
                    --depth;
                    if (depth == 0) {
                        ++apostrophe;
                        break;
                    }
                }
            }
        } else if (at("(")) {
            std::size_t depth = 1;
            while (apostrophe < source_end_ && depth > 0) {
                if (tokens_[apostrophe].text == "(") ++depth;
                if (tokens_[apostrophe].text == ")") --depth;
                ++apostrophe;
            }
        } else if (current().kind != TokenKind::Number && current().kind != TokenKind::Identifier) {
            return false;
        }
        if (apostrophe >= source_end_ || tokens_[apostrophe].text != "'") return false;
        if (profile_ != SyntaxProfile::ExpandedReleased &&
            profile_ != SyntaxProfile::SampledValueDevelopment &&
            profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
            profile_ != SyntaxProfile::FourStateDevelopment) {
            fail(current(), "integral size casts require Q3A-P0-R0.10 or a supporting development profile",
                 InputDiagnosticKind::Unsupported);
        }
        const auto prior = in_constant_expression_;
        in_constant_expression_ = true;
        if (accept("(")) {
            parse_expression();
            expect(")");
        } else {
            const auto previous_prefix = active_size_cast_prefix_;
            active_size_cast_prefix_ = start;
            parse_primary();
            active_size_cast_prefix_ = previous_prefix;
        }
        in_constant_expression_ = prior;
        expect("'");
        expect("(");
        tokens_[start].size_cast_prefix = apostrophe - start;
        parse_expression();
        expect(")");
        return true;
    }

    void parse_expression(int minimum_precedence = 0) {
        parse_unary();
        for (;;) {
            const auto& token = current().text;
            const bool multiplicative = token == "*" || token == "/" || token == "%";
            const bool four_state_operator = token == "===" || token == "!==" ||
                token == "==?" || token == "!=?" || multiplicative || is_shift_operator(token);
            const bool expanded_shift = is_shift_operator(token) &&
                profile_ == SyntaxProfile::ExpandedReleased;
            const bool expanded_arithmetic = (multiplicative || token == "**") &&
                profile_ == SyntaxProfile::ExpandedReleased;
            const bool expanded_case_equality =
                (token == "===" || token == "!==") &&
                profile_ == SyntaxProfile::ExpandedReleased;
            const bool synthesis_shift = is_shift_operator(token) &&
                profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
            const bool synthesis_arithmetic = multiplicative &&
                profile_ == SyntaxProfile::EventMaskSynthesisDevelopment;
            const bool constant_power = token == "**" && in_constant_expression_ &&
                (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                 profile_ == SyntaxProfile::FourStateDevelopment);
            if (is_unsupported_binary(token) &&
                !(in_constant_expression_ && multiplicative) &&
                !expanded_shift && !expanded_arithmetic && !expanded_case_equality &&
                !synthesis_shift && !synthesis_arithmetic && !constant_power &&
                !(allow_case_equality_ && (token == "===" || token == "!==")) &&
                !(four_state_operator && profile_ == SyntaxProfile::FourStateDevelopment)) {
                fail(current(), "operator '" + current().text +
                                "' is outside the Phase 0 RTL expression subset",
                     InputDiagnosticKind::Unsupported);
            }
            const auto precedence = binary_operator_precedence(current().text);
            if (precedence < minimum_precedence) {
                break;
            }
            if (at("inside")) {
                const auto keyword = advance();
                if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                    profile_ != SyntaxProfile::FourStateDevelopment) {
                    fail(keyword, "inside requires the event-mask synthesis or four-state development profile",
                         InputDiagnosticKind::Unsupported);
                }
                parse_membership_entries(
                    [&](const char* text) { return accept(text); },
                    [&](const char* text) { expect(text); },
                    [&] { return parse_expression_span(); },
                    [&](const char* message) { fail(keyword, message, InputDiagnosticKind::Unsupported); });
                continue;
            }
            const auto op = advance().text;
            (void)op;
            parse_expression(precedence + 1);
        }
        if (minimum_precedence == 0 && accept("?")) {
            parse_expression();
            expect(":");
            parse_expression();
        }
    }

    static bool is_unsupported_binary(const std::string& op) {
        return op == "*" || op == "/" || op == "%" || op == "**" ||
               op == "<<<" || op == ">>>" || op == "===" || op == "!==" ||
               op == "==?" || op == "!=?";
    }

    void parse_unary() {
        if (at("+") || at("-") || at("!") || at("~") ||
            (profile_ == SyntaxProfile::ExpandedReleased && is_reduction_operator(current().text)) ||
            ((profile_ == SyntaxProfile::FourStateDevelopment || profile_ == SyntaxProfile::EventMaskDevelopment ||
              profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) && is_reduction_operator(current().text))) {
            advance();
            parse_unary();
            return;
        }
        if (at("~^") || at("^~")) {
            fail(current(), "reduction XNOR is outside the Phase 0 unary operator subset",
                 InputDiagnosticKind::Unsupported);
        }
        if (is_reduction_operator(current().text)) {
            fail(current(), "reduction operator '" + current().text +
                 "' requires Q3A-P0-R0.10, the event-mask synthesis, or the four-state development profile",
                 InputDiagnosticKind::Unsupported);
        }
        parse_primary();
    }

    void parse_integral_value_select() {
        if (!at("[") || (in_sva_ && (look().text == "->" || look().text == "=" ||
                                  (look().text == "+" && look(2).text == "]")))) return;
        advance();
        parse_selector(true);
    }

    void parse_primary() {
        if (is_checker_event(current()))
            fail(current(), "checker event input cannot be read as a data value", InputDiagnosticKind::Unsupported);
        if (current().kind == TokenKind::Identifier && parse_packed_cast()) return;
        if (active_size_cast_prefix_ != index_ && parse_size_cast()) return;
        if (at("'{") && allow_runtime_assignment_pattern_) {
            const auto start = index_;
            auto entries = parse_assignment_pattern(start, runtime_assignment_pattern_depth_, false);
            tokens_[start].assignment_pattern = std::make_shared<const AssignmentPatternSyntax>(
                AssignmentPatternSyntax{index_ - start, std::move(entries)});
            return;
        }
        if (current().kind == TokenKind::Number) {
            validate_number(current(), case_pattern_);
            advance();
            return;
        }
        if (current().kind == TokenKind::String) {
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                profile_ != SyntaxProfile::FourStateDevelopment) {
                fail(current(), "string literals are outside this RTL profile", InputDiagnosticKind::Unsupported);
            }
            auto& token = tokens_[index_++];
            token.text = packed_string_literal(token);
            token.kind = TokenKind::Number;
            return;
        }
        if (current().kind == TokenKind::Identifier) {
            if (at("$bits")) {
                parse_type_width_query();
                return;
            }
            if ((profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                    profile_ == SyntaxProfile::FourStateDevelopment) && is_fixed_array_query(current().text)) {
                const auto function = advance();
                expect("(");
                const auto name = expect_identifier("named fixed array or packed vector");
                if (accept("::")) {
                    const auto member = expect_identifier("package constant");
                    if (!package_constant_index_.count(name.text + "::" + member.text))
                        fail(member, "unknown package constant '" + name.text + "::" + member.text + "'");
                }
                if (at("[") || at(".") || at("("))
                    fail(current(), function.text + " requires a whole named array or packed vector",
                         InputDiagnosticKind::Unsupported);
                if (accept(",")) parse_expression();
                expect(")");
                return;
            }
            if (current().text.compare(0, type_width_prefix.size(), type_width_prefix) == 0) {
                read_scoped_name(tokens_, index_, source_end_);
                return;
            }
            if (at("$signed") || at("$unsigned")) {
                const auto function = advance();
                expect("(");
                parse_expression();
                if (at(",")) fail(current(), function.text + " requires exactly one argument");
                expect(")");
                return;
            }
            if (accept("$clog2")) {
                expect("(");
                parse_expression();
                expect(")");
                return;
            }
            if (at("$isunknown")) {
                const auto function = advance();
                if (profile_ != SyntaxProfile::FourStateDevelopment)
                    fail(function, "$isunknown requires the four-state development profile",
                         InputDiagnosticKind::Unsupported);
                expect("(");
                parse_expression();
                if (at(",")) fail(current(), "$isunknown requires exactly one argument");
                expect(")");
                return;
            }
            if ((in_sva_ || in_disable_condition_) &&
                profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && accept("$sampled")) {
                expect("(");
                parse_expression();
                expect(")");
                return;
            }
            if (current().text == "$past") {
                parse_past_call();
                return;
            }
            if (in_sva_ && ((profile_ == SyntaxProfile::SampledValueDevelopment &&
                 (is_sampled_value_function(current().text) || is_bit_vector_assertion_function(current().text))) ||
                (profile_ == SyntaxProfile::FourStateDevelopment &&
                 (is_sampled_value_function(current().text) || is_bit_vector_assertion_function(current().text))) ||
                (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment &&
                 (is_sampled_value_function(current().text) || is_bit_vector_assertion_function(current().text))))) {
                const bool sampled = is_sampled_value_function(current().text);
                advance();
                expect("(");
                parse_expression();
                if (at(",")) {
                    fail(current(), sampled ? "sampled-value alternate clocks are outside this profile" :
                         "bit-vector assertion functions require one argument", InputDiagnosticKind::Unsupported);
                }
                expect(")");
                return;
            }
            if (in_sva_ && supports_finite_sequence_composition() && accept("first_match")) {
                expect("(");
                parse_sva_sequence(false);
                if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && current_module_active_) {
                    parse_sva_match_items();
                } else if (at(",")) {
                    fail(current(), "first_match sequence match items are outside this profile",
                         InputDiagnosticKind::Unsupported);
                }
                expect(")");
                return;
            }
            if (in_sva_ && (at("eventually") || at("s_eventually") || at("always") ||
                            at("s_always") || at("nexttime") || at("s_nexttime") ||
                            at("strong") || at("weak") || at("first_match"))) {
                fail(current(), "temporal operator '" + current().text + "' is outside the finite SVA profile",
                     InputDiagnosticKind::Unsupported);
            }
            const bool standalone = in_sva_ && !current_module_active_ && !in_let_declaration_;
            if (!current().text.empty() && current().text.front() == '$' &&
                !(standalone && at("$root"))) {
                fail(current(), "unsupported system function " + current().text,
                     InputDiagnosticKind::Unsupported);
            }
            if (standalone) {
                const auto first = index_;
                auto name = parse_scoped_operand();
                if (index_ > first + 1) hierarchical_operands_.emplace(first, std::make_pair(index_, std::move(name)));
            } else {
                const auto name = advance();
                if (in_width_index_) check_width_index_name(name);
                const bool allow_calls = current_module_active_ || function_result_.has_value() || in_let_declaration_;
                bool let_call = !at("::") && (module_lets_.count(name.text) ||
                    (!active_package_.empty() && package_lets_.count(active_package_ + "::" + name.text)) ||
                    (current_module_active_ && imported_let(name, false)) ||
                    std::any_of(procedural_let_parse_scopes_.rbegin(), procedural_let_parse_scopes_.rend(),
                        [&](const auto& scope) { return scope.count(name.text) != 0; }) ||
                    std::any_of(generate_scopes_.rbegin(), generate_scopes_.rend(), [&](const auto& scope) {
                        const auto declarations = generated_lets_.find(scope.first_token);
                        return declarations != generated_lets_.end() && declarations->second.count(name.text);
                    }));
                if (accept("::")) {
                    const auto member = expect_identifier("package member");
                    const auto qualified = name.text + "::" + member.text;
                    let_call = package_lets_.count(qualified) != 0;
                    if (allow_calls && at("(")) {
                        if (!package_names_.count(name.text)) fail(name, "unknown package '" + name.text + "'");
                    } else if (!package_constant_index_.count(qualified) && !let_call) {
                        fail(member, "unknown package constant '" + qualified + "'");
                    }
                }
                if (allow_calls && accept("(")) {
                    if (let_call || (in_sva_ && profile_ == SyntaxProfile::EventMaskSynthesisDevelopment)) {
                        do {
                            if (accept(".")) {
                                expect_identifier(let_call ? "named let argument" : "named assertion argument");
                                expect("(");
                                if (!at(")")) {
                                    if (let_call) parse_expression();
                                    else parse_sva_actual_argument();
                                }
                                expect(")");
                            } else if (!at(",") && !at(")")) {
                                if (let_call) parse_expression();
                                else parse_sva_actual_argument();
                            }
                        } while (accept(","));
                    } else if (in_sva_ && profile_ == SyntaxProfile::LivenessDevelopment) {
                        parse_packed_assertion_actuals();
                    } else if (!at(")")) {
                        do { parse_expression(); } while (accept(","));
                    }
                    expect(")");
                    if (!let_call) parse_integral_value_select();
                    if (!in_sva_ || !at(".") ||
                        (look().text != "triggered" && look().text != "matched")) return;
                }
            }
            while (at(".") || at("[")) {
                if (accept(".")) {
                    expect_identifier("packed struct field");
                    continue;
                }
                if (in_sva_ && (look().text == "->" || look().text == "=" ||
                    (look().text == "+" && look(2).text == "]"))) break;
                advance();
                parse_selector(true);
            }
            if (at("(")) {
                if (in_sva_ && current_module_active_ && profile_ == SyntaxProfile::FourStateDevelopment &&
                    look().text == ")") {
                    advance();
                    advance();
                    return;
                }
                fail(current(), "function calls are outside the Phase 0 RTL subset");
            }
            return;
        }
        if (accept("(")) {
            if (in_sva_) {
                parse_sva_sequence(false);
                if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment && current_module_active_)
                    parse_sva_match_items();
            } else {
                parse_expression();
            }
            expect(")");
            return;
        }
        if (accept("{")) {
            if (at("<<") || at(">>")) {
                const auto op = advance();
                if ((profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                     profile_ != SyntaxProfile::FourStateDevelopment) || in_constant_expression_) {
                    fail(op, "packed streaming requires the event-mask synthesis or four-state RTL profile",
                         InputDiagnosticKind::Unsupported);
                }
                if (!at("{")) parse_expression();
                expect("{");
                do {
                    parse_expression();
                    if (at("with")) fail(current(), "streaming with clauses are outside the profile",
                                         InputDiagnosticKind::Unsupported);
                } while (accept(","));
                expect("}");
                expect("}");
                return;
            }
            parse_expression();
            if (at("{")) {
                parse_primary();
            } else {
                while (accept(",")) parse_expression();
            }
            expect("}");
            parse_integral_value_select();
            return;
        }
        fail(current(), "expected an expression operand, found " + describe(current()),
             in_sva_ && at("@") ? InputDiagnosticKind::Unsupported : InputDiagnosticKind::Invalid);
    }

    void parse_past_call() {
        if (!in_sva_) {
            fail(current(), "$past is supported only in an SVA property");
        }
        advance();
        expect("(");
        parse_expression();
        if (accept(",")) {
            if (!at(",") || profile_ != SyntaxProfile::EventMaskSynthesisDevelopment)
                parse_constant_bound("$past delay", false);
            if (at(",")) {
                if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment) {
                    fail(current(), "$past gating requires Event Mask synthesis",
                         InputDiagnosticKind::Unsupported);
                }
                advance();
                if (!at(",")) parse_expression();
                if (accept(",")) {
                    bool falling = false;
                    parse_event_control(nullptr, &falling);
                }
            }
        }
        expect(")");
    }

    void validate_number(const Token& token, std::string_view case_pattern) const {
        const auto defer_case_default = [&] {
            if (!deferred_case_default_ || !case_pattern.empty()) return false;
            if (!deferred_case_default_->deferred_unknown_literal) {
                deferred_case_default_->deferred_unknown_literal = token.location;
            }
            return true;
        };
        const auto quote = token.text.find('\'');
        if (token.text == "'0" || token.text == "'1") {
            return;
        }
        if (quote == std::string::npos) {
            if (token.text.find_first_of(".eE") != std::string::npos) {
                fail(token, "real-number literals are outside the Phase 0 subset");
            }
            return;
        }
        if (quote == 0) {
            if (token.text.size() == 2 && token.text[0] == '\'' &&
                (std::tolower(static_cast<unsigned char>(token.text[1])) == 'x' ||
                 std::tolower(static_cast<unsigned char>(token.text[1])) == 'z')) {
                if (profile_ == SyntaxProfile::FourStateDevelopment ||
                    (inout_driver_expression_ && (token.text[1] == 'z' || token.text[1] == 'Z')) ||
                    defer_case_default()) return;
                fail(token,
                    "unbased unsized X/Z fill literals are unsupported; only '0 and '1 are supported",
                    InputDiagnosticKind::Unsupported);
            }
            if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                profile_ != SyntaxProfile::FourStateDevelopment) {
                fail(token, "unsized based literals are unsupported in this profile",
                     InputDiagnosticKind::Unsupported);
            }
        }
        std::size_t base_index = quote + 1;
        if (base_index < token.text.size() &&
            (token.text[base_index] == 's' || token.text[base_index] == 'S')) {
            ++base_index;
        }
        if (base_index >= token.text.size()) {
            fail(token, "malformed based literal");
        }
        const char base = static_cast<char>(std::tolower(
            static_cast<unsigned char>(token.text[base_index])));
        const auto digits = token.text.substr(base_index + 1);
        if (digits.empty()) {
            fail(token, "based literal has no digits");
        }
        if (base == 'd' && profile_ == SyntaxProfile::FourStateDevelopment &&
            std::string_view("xXzZ?").find(digits.front()) != std::string_view::npos) {
            if (digits.find_first_not_of('_', 1) != std::string::npos) {
                fail(token, "decimal X/Z literal requires one X or Z digit");
            }
            return;
        }
        for (const char raw : digits) {
            if (raw == '_') continue;
            const char digit = static_cast<char>(std::tolower(
                static_cast<unsigned char>(raw)));
            if (quote == 0 && profile_ != SyntaxProfile::FourStateDevelopment &&
                (digit == 'x' || digit == 'z' || digit == '?')) {
                fail(token, "unsized based literals require known digits in this profile",
                     InputDiagnosticKind::Unsupported);
            }
            if ((!case_pattern.empty() && (digit == 'z' || digit == '?')) ||
                (case_pattern == "casex" && digit == 'x')) {
                continue;
            }
            if (digit == 'x' || digit == 'z' || digit == '?') {
                if ((base == 'b' || base == 'o' || base == 'h') &&
                    (profile_ == SyntaxProfile::FourStateDevelopment ||
                     (inout_driver_expression_ && (digit == 'z' || digit == '?')) ||
                     defer_case_default())) continue;
                fail(token, "X/Z data and wildcard digits are allowed only as static casez patterns",
                     InputDiagnosticKind::Unsupported);
            }
            bool valid = false;
            if (base == 'b') valid = digit == '0' || digit == '1';
            if (base == 'o') valid = digit >= '0' && digit <= '7';
            if (base == 'd') valid = digit >= '0' && digit <= '9';
            if (base == 'h') valid = (digit >= '0' && digit <= '9') ||
                                      (digit >= 'a' && digit <= 'f');
            if (!valid) {
                fail(token, "digit is invalid for the literal base");
            }
        }
    }

    std::vector<Token> tokens_;
    SyntaxProfile profile_;
    std::vector<ParseDiagnostic> diagnostics_;
    std::vector<ParsedModule> modules_;
    std::vector<BindSyntax> binds_;
    std::vector<PropertyDeclarationSyntax> standalone_declarations_;
    std::vector<PropertyCheckSyntax> standalone_checks_;
    std::map<std::size_t, std::pair<std::size_t, std::string>> hierarchical_operands_;
    std::size_t index_ = 0;
    bool in_sva_ = false;
    const std::vector<SvaFormalSyntax>* sva_formals_in_scope_ = nullptr;
    bool in_disable_condition_ = false;
    bool allow_case_equality_ = false;
    bool in_constant_expression_ = false;
    bool in_width_index_ = false;
    std::optional<std::size_t> active_size_cast_prefix_;
    bool allow_runtime_assignment_pattern_ = false;
    std::size_t runtime_assignment_pattern_depth_ = 0;
    std::optional<std::size_t> initializer_order_;
    std::string case_pattern_;
    CaseItemSyntax* deferred_case_default_ = nullptr;
    bool inout_driver_expression_ = false;
    std::vector<std::pair<std::size_t, ExpressionSpan>> pending_inout_literals_;
    bool current_module_active_ = false;
    bool has_parameter_port_list_ = false;
    std::size_t generate_depth_ = 0;
    std::size_t procedural_loop_depth_ = 0;
    std::size_t sva_conditional_depth_ = 0;
    std::size_t packed_struct_depth_ = 0;
    ParsedModule current_module_;
    std::set<std::string> checker_event_names_;
    std::map<std::string, LetDefinition> module_lets_;
    std::map<std::size_t, LetDefinition> procedural_lets_;
    std::vector<std::set<std::string>> procedural_let_parse_scopes_;
    std::map<std::size_t, std::map<std::string, LetDefinition>> generated_lets_;
    std::map<std::size_t, std::set<std::string>> let_captures_;
    std::map<std::string, LetDefinition> package_lets_;
    std::set<std::string> unit_let_wildcards_;
    std::set<std::string> module_let_wildcards_;
    std::set<std::string> module_let_values_;
    bool in_let_declaration_ = false;
    std::size_t package_let_order_ = 0;
    AssertionDefaults module_assertion_defaults_;
    std::map<std::size_t, AssertionDefaults> generated_assertion_defaults_;
    std::optional<ExpressionSpan> function_result_;
    std::map<std::string, PackedType>* active_subprogram_types_ = nullptr;
    std::map<std::string, PackedType> active_local_types_;
    bool parsing_task_ = false;
    std::map<std::string, LegacyPort> legacy_ports_;
    std::set<std::string> wire_names_;
    std::map<std::string, PackedType> packed_types_;
    std::vector<GenerateScope> generate_scopes_;
    std::set<std::string> dpi_stub_names_;
    std::set<std::size_t> dpi_stub_name_tokens_;
    std::map<std::string, PackedType> unit_packed_types_;
    std::map<std::string, PackedType> package_types_;
    std::map<std::string, FunctionSyntax> package_functions_;
    std::vector<ParameterSyntax> package_constants_;
    std::map<std::string, std::size_t> package_constant_index_;
    std::set<std::string> package_names_;
    std::map<std::string, std::string> module_imports_;
    std::set<std::string> explicit_module_imports_;
    std::map<std::string, std::string> unit_imports_;
    PackageTypeContext* external_packages_ = nullptr;
    std::string active_package_;
    std::size_t source_end_ = 0;
    bool declared_package_ = false;
};

} // namespace

ParseError::ParseError(SourceLocation location, const std::string& message, InputDiagnosticKind kind)
    : ParseError(std::vector<ParseDiagnostic>{{location,
                 location.file + ":" + std::to_string(location.line) + ":" +
                 std::to_string(location.column) + ": " + message, kind}}) {}

ParseError::ParseError(std::vector<ParseDiagnostic> diagnostics)
    : std::runtime_error(diagnostics.at(0).message), diagnostics_(std::move(diagnostics)) {}

InputDiagnosticKind ParseError::kind() const noexcept {
    return std::any_of(diagnostics_.begin(), diagnostics_.end(), [](const auto& diagnostic) {
        return diagnostic.kind == InputDiagnosticKind::Invalid;
    }) ? InputDiagnosticKind::Invalid : InputDiagnosticKind::Unsupported;
}

SyntaxUnit parse_source(std::vector<Token> tokens, bool allow_empty, SyntaxProfile profile,
                        PackageTypeContext* packages) {
    return Parser(std::move(tokens), profile, packages).run(allow_empty);
}

} // namespace q3a::frontend
