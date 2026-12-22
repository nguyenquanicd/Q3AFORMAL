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
                restore_package_functions(it->first, it->second.function_tokens);
            }
        }
    }

    SyntaxUnit run(bool allow_empty) {
        while (!at_end()) {
            if (at("module")) parse_module();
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
        return keyword == "assert" || keyword == "assume" || keyword == "cover";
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
        bool unpacked;
    };

    struct GenerateScope {
        std::map<std::string, PackedType> types;
        std::map<std::string, GenerateValue> values;
        std::vector<ParameterSyntax> constants;
        std::map<std::string, std::size_t> pending_dpi_exports;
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
                             std::size_t scope, std::size_t use, bool at_declaration) {
        auto& constants = scope ? generate_scopes_[scope - 1].constants : current_module_.localparams;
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
        const auto first_constant = package_constants_.size();
        std::vector<std::vector<Token>> function_tokens;
        while (!at_end() && !at("endpackage")) {
            if (at("typedef")) parse_typedef();
            else if (at("parameter") || at("localparam")) parse_parameter_declaration(true);
            else if (at("function")) {
                const auto first = index_;
                parse_function();
                if (external_packages_) {
                    function_tokens.emplace_back(tokens_.begin() + first, tokens_.begin() + index_);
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
        if (external_packages_) {
            const auto order = external_packages_->size();
            auto& exported = (*external_packages_)[name.text];
            exported.declaration_order = order;
            exported.function_tokens = std::move(function_tokens);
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

    void restore_package_functions(const std::string& package,
                                   const std::vector<std::vector<Token>>& declarations) {
        const auto original_index = index_;
        const auto original_end = source_end_;
        active_package_ = package;
        for (const auto& declaration : declarations) {
            index_ = append_tokens(declaration).first_token;
            source_end_ = tokens_.size();
            tokens_.push_back(Token{TokenKind::End, {}, declaration.back().location});
            parse_function();
        }
        index_ = original_index;
        source_end_ = original_end;
        active_package_.clear();
    }

    void parse_type_import() {
        expect("import");
        auto& scope = current_module_active_ ? packed_types_ : unit_packed_types_;
        auto& imports = current_module_active_ ? module_imports_ : unit_imports_;
        do {
            const auto package = expect_identifier("import package");
            if (!package_names_.count(package.text)) {
                fail(package, "unknown package '" + package.text + "' or package parsed after its importer");
            }
            expect("::");
            const auto prefix = package.text + "::";
            const auto import = [&](const std::string& name) {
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
                for (auto type = package_types_.lower_bound(prefix);
                     type != package_types_.end() && type->first.compare(0, prefix.size(), prefix) == 0; ++type) {
                    import(type->first.substr(prefix.size()));
                }
                for (auto value = package_constant_index_.lower_bound(prefix);
                     value != package_constant_index_.end() && value->first.compare(0, prefix.size(), prefix) == 0;
                     ++value) {
                    import(value->first.substr(prefix.size()));
                }
                for (auto function = package_functions_.lower_bound(prefix);
                     function != package_functions_.end() && function->first.compare(0, prefix.size(), prefix) == 0;
                     ++function) {
                    import(function->first.substr(prefix.size()));
                }
            } else {
                const auto name = expect_identifier("imported member");
                const auto origin = prefix + name.text;
                if (!package_types_.count(origin) && !package_constant_index_.count(origin) &&
                    !package_functions_.count(origin)) {
                    fail(name, "package contains no member '" + name.text + "'");
                }
                import(name.text);
            }
        } while (accept(","));
        expect(";");
    }

    void add_module_package_members() {
        for (const auto& value : package_constants_) current_module_.localparams.push_back(value);
        current_module_.functions.insert(package_functions_.begin(), package_functions_.end());
        auto imports = unit_imports_;
        for (const auto& [name, origin] : module_imports_) imports.insert_or_assign(name, origin);
        for (const auto& [name, origin] : imports) {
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

    void parse_module() {
        const auto first = index_;
        const auto module_token = expect("module");
        const auto name = expect_identifier("module name");
        current_module_ = ParsedModule{};
        legacy_ports_.clear();
        pending_inout_literals_.clear();
        wire_names_.clear();
        packed_types_.clear();
        module_imports_.clear();
        current_module_.name = name.text;
        current_module_.location = module_token.location;
        current_module_.first_token = first;
        current_module_active_ = true;
        while (at("import")) parse_type_import();
        has_parameter_port_list_ = accept("#");
        if (has_parameter_port_list_) {
            expect("(");
            parse_parameter_port_list();
            expect(")");
        }
        if (accept("(")) {
            if (at("input") || at("output") || at("inout") || at(")")) parse_port_list();
            else parse_legacy_port_list();
            expect(")");
        }
        expect(";");

        while (!at_end() && !at("endmodule")) {
            parse_module_item();
        }
        expect("endmodule");
        if (accept(":")) {
            const auto label = expect_identifier("endmodule label");
            if (label.text != current_module_.name) {
                fail(label, "endmodule label does not match module '" + current_module_.name + "'");
            }
        }
        resolve_legacy_ports();
        for (const auto& [port, span] : pending_inout_literals_) {
            if (current_module_.ports.at(port).direction == PortDirection::Inout) continue;
            for (auto index = span.first_token; index < span.after_last_token; ++index) {
                if (tokens_[index].kind == TokenKind::Number) validate_number(tokens_[index], {});
            }
        }
        add_module_package_members();
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment) {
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
                    unpacked_range, default_value, std::move(default_pattern), initializer});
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

    void reject_unsupported_clocking_declaration() const {
        if (at("clocking") || ((at("default") || at("global")) && look().text == "clocking")) {
            const auto construct = at("clocking") ? std::string("clocking") : current().text + " clocking";
            fail(current(), construct + " declarations are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
    }

    void parse_module_item() {
        parse_synthesis_attributes();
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
        } else if (at("property")) {
            parse_property_declaration();
        } else if (at("sequence")) {
            if (profile_ != SyntaxProfile::FourStateDevelopment) reject_sequence_declaration();
            parse_sequence_declaration();
        } else if (at("assert") || at("assume") || at("cover")) {
            parse_property_check();
        } else if (current().kind == TokenKind::Identifier && look().text == ":" &&
                   (look(2).text == "assert" || look(2).text == "assume" ||
                    look(2).text == "cover")) {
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
            fail(current(), "unsupported type '" + current().text +
                 "' (simulation-only); define the synthesis view, for example VLSIT_SYNTHESIS",
                 InputDiagnosticKind::Unsupported);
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
        if (!accept("automatic")) {
            throw ParseError(location, "the supported function subset requires automatic lifetime",
                             InputDiagnosticKind::Unsupported);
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
        parse_block_declarations(function.body);
        while (!at_end() && !at("endfunction")) {
            function.body.body.push_back(parse_statement());
        }
        function_result_.reset();
        active_subprogram_types_ = previous_subprogram_types;
        expect("endfunction");
        if (accept(":")) {
            const auto end_name = expect_identifier("endfunction label");
            if (end_name.text != name.text) fail(end_name, "endfunction label differs from declaration");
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
        if (!task && (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                profile_ == SyntaxProfile::FourStateDevelopment) && accept(";")) {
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
        parse_block_declarations(task.body);
        while (!at_end() && !at("endtask")) task.body.body.push_back(parse_statement());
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
        std::optional<AsyncResetSyntax> async_reset;
        auto* reset = profile_ == SyntaxProfile::EventMaskDevelopment ||
                      profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                      profile_ == SyntaxProfile::FourStateDevelopment ? &async_reset : nullptr;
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
            clock = parse_event_control(reset, &falling_edge);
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
                clock = parse_event_control(reset, &falling_edge);
            }
        }
        if (clock) kind = ProcessKind::AlwaysFF;
        return ProcessSyntax{kind, keyword.location, clock, parse_statement(), wildcard, async_reset,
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
                    if (synthesis && (aggregate || size_only || wire)) {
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
        parse_block_declarations(block);
        while (!at_end() && !at("end")) {
            block.body.push_back(parse_statement());
        }
        expect("end");
        if (accept(":")) {
            const auto& end_label = expect_identifier("end block label");
            if (!label || end_label.text != *label) fail(end_label, "end block label differs from declaration");
        }
        return block;
    }

    void parse_block_declarations(StatementSyntax& block) {
        while (packed_type_at() || at("int") || at("integer") || at("reg")) {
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
        if (at("assert") || at("assume") || at("cover")) {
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
            if (item.is_default && keyword == "casez" &&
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

    std::string parse_event_control(std::optional<AsyncResetSyntax>* async_reset = nullptr,
                                    bool* falling_edge = nullptr) {
        expect("@");
        expect("(");
        const auto edge = current();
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
        if (at("or") || at(",")) {
            const auto& separator = advance();
            if (!async_reset) {
                fail(separator, "event lists and event qualifiers are outside the single positive-edge profile",
                     InputDiagnosticKind::Unsupported);
            }
            const bool active_high = accept("posedge");
            if (!active_high) expect("negedge");
            const auto& reset = expect_identifier("asynchronous reset input");
            if (reset.text == clock) fail(reset, "clock and asynchronous reset must be distinct inputs");
            *async_reset = AsyncResetSyntax{reset.text, active_high};
            if (at("or") || at(",")) {
                fail(current(), "sequential processes support one clock and at most one asynchronous reset edge",
                     InputDiagnosticKind::Unsupported);
            }
        }
        if (at("iff")) {
            fail(current(), async_reset ? "event qualifiers are outside the supported event-mask process profile" :
                 "event lists and event qualifiers are outside the single positive-edge profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect(")");
        return clock;
    }

    std::optional<ExpressionSpan> parse_disable_iff(std::string_view terminator) {
        if (!at("disable") || look().text != "iff") return std::nullopt;
        if (profile_ != SyntaxProfile::EventMaskSynthesisDevelopment &&
                profile_ != SyntaxProfile::FourStateDevelopment) {
            fail(look(), "expected '" + std::string(terminator) + "', found 'iff'",
                 InputDiagnosticKind::Unsupported);
        }
        advance();
        advance();
        expect("(");
        allow_case_equality_ = true;
        const auto condition = parse_expression_span();
        allow_case_equality_ = false;
        expect(")");
        return condition;
    }

    void parse_property_body(std::string_view terminator) {
        std::size_t wrappers = 0;
        if (profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
            profile_ == SyntaxProfile::FourStateDevelopment) {
            // Accept parentheses around a complete property, as used by
            // assertion macros. Do not consume a parenthesized operand.
            std::size_t boundary = tokens_.size();
            while (at("(")) {
                std::size_t depth = 1;
                auto end = index_ + 1;
                for (; end < boundary && depth != 0; ++end) {
                    if (tokens_[end].text == "(") ++depth;
                    if (tokens_[end].text == ")") --depth;
                    if (tokens_[end].text == ";") break;
                }
                if (depth != 0 || (wrappers == 0 ? end >= boundary || tokens_[end].text != terminator :
                    end != boundary)) break;
                boundary = end - 1;
                ++wrappers;
                advance();
            }
        }
        parse_sva_sequence(true);
        for (; wrappers != 0; --wrappers) expect(")");
    }

    void parse_sequence_declaration() {
        const auto keyword = expect("sequence");
        const auto name = expect_identifier("sequence name");
        if (accept("(") && !accept(")")) {
            fail(current(), "named sequence parameters are outside the four-state development profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect(";");
        const auto begin = index_;
        parse_sva_sequence(false);
        const ExpressionSpan body{begin, index_};
        expect(";");
        expect("endsequence");
        if (accept(":")) {
            const auto end_name = expect_identifier("endsequence label");
            if (end_name.text != name.text) fail(end_name, "endsequence label differs from declaration");
        }
        current_module_.sequence_declarations.push_back({name.text, keyword.location, body});
    }

    void parse_property_declaration() {
        const auto keyword = expect("property");
        const auto name = expect_identifier("property name");
        const bool reusable = current_module_active_ && profile_ == SyntaxProfile::FourStateDevelopment;
        if (reusable && accept("(") && !accept(")")) {
            fail(current(), "named property parameters are outside the four-state development profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect(";");
        bool falling_edge = false;
        const auto clock = reusable && !at("@") ? std::string{} :
            parse_event_control(nullptr, reusable ? &falling_edge : nullptr);
        const auto disabled = parse_disable_iff(";");
        const auto sequence_first = index_;
        parse_property_body(";");
        const ExpressionSpan sequence{sequence_first, index_};
        if (!reusable || !at("endproperty")) expect(";");
        expect("endproperty");
        if (reusable && accept(":")) {
            const auto end_name = expect_identifier("endproperty label");
            if (end_name.text != name.text) fail(end_name, "endproperty label differs from declaration");
        }
        if (generate_depth_ == 0) {
            auto& declarations = current_module_active_
                ? current_module_.property_declarations : standalone_declarations_;
            declarations.push_back(
                PropertyDeclarationSyntax{name.text, keyword.location, clock, sequence, disabled, falling_edge});
        }
    }

    void parse_property_check(std::optional<Token> label = std::nullopt,
                              std::optional<PropertyCheckSyntax>* generated = nullptr) {
        const auto keyword = advance(); // assert, assume, or cover
        expect("property");
        expect("(");
        PropertyCheckSyntax check;
        check.location = label ? label->location : keyword.location;
        if (label) check.label = label->text;
        if (keyword.text == "assert") {
            check.kind = PropertyCheckKind::Assert;
        } else if (keyword.text == "assume") {
            check.kind = PropertyCheckKind::Assume;
        } else {
            check.kind = PropertyCheckKind::Cover;
        }
        if (at("@")) {
            check.clock = parse_event_control(nullptr, profile_ == SyntaxProfile::FourStateDevelopment
                ? &check.falling_edge : nullptr);
            check.disable_iff = parse_disable_iff(")");
            const auto sequence_first = index_;
            parse_property_body(")");
            check.sequence = ExpressionSpan{sequence_first, index_};
        } else {
            const auto reference = expect_identifier("property reference");
            check.property_reference = reference.text;
            if (current_module_active_ && profile_ == SyntaxProfile::FourStateDevelopment &&
                accept("(") && !accept(")")) {
                fail(current(), "named property arguments are outside the four-state development profile",
                     InputDiagnosticKind::Unsupported);
            }
        }
        expect(")");
        if ((profile_ == SyntaxProfile::EventMaskSynthesisDevelopment ||
                profile_ == SyntaxProfile::FourStateDevelopment) &&
            check.kind != PropertyCheckKind::Cover && at("else")) {
            parse_assertion_diagnostic();
        } else {
            expect(";");
        }
        if (generated) {
            if (!check.sequence) {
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

    void parse_sva_sequence(bool allow_implication) {
        const bool previous = in_sva_;
        in_sva_ = true;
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
                parse_expression();
                parse_repetition_suffix();
            }
        } while (profile_ == SyntaxProfile::FourStateDevelopment &&
                 (accept("or") || accept("and") || accept("intersect") ||
                  accept("within") || accept("throughout")));
        if (allow_implication && (at("|->") || at("|=>"))) {
            advance();
            if (at("s_eventually")) {
                if (profile_ != SyntaxProfile::LivenessDevelopment) {
                    fail(current(), "s_eventually requires the liveness development profile",
                         InputDiagnosticKind::Unsupported);
                }
                advance();
                if (at("[")) {
                    fail(current(), "ranged s_eventually is outside the liveness development profile",
                         InputDiagnosticKind::Unsupported);
                }
            }
            parse_sva_sequence(false);
            if (at("|->") || at("|=>")) {
                fail(current(), "chained SVA implications are outside the Phase 0 grammar",
                     InputDiagnosticKind::Unsupported);
            }
        }
        if (at("and") || at("or") || at("intersect") || at("throughout") ||
            at("within") || at("iff") || at("implies") || at("until") ||
            at("s_until") || at("until_with") || at("s_until_with")) {
            fail(current(), "temporal operator '" + current().text + "' is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        in_sva_ = previous;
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
        if (at("[") && (look().text == "->" || look().text == "=")) {
            fail(look(), "goto and nonconsecutive repetition are outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (at("[") && look().text == "+" && look(2).text == "]") {
            fail(look(), "unbounded repetition is outside the finite SVA profile",
                 InputDiagnosticKind::Unsupported);
        }
        if (!accept("[*")) return;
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

    std::optional<GenerateSyntax> parse_generate_item() {
        parse_synthesis_attributes();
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
            if (!synthesis && profile_ != SyntaxProfile::FourStateDevelopment) {
                fail(tokens_[first], "generate case requires the event-mask or four-state development profile",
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
                            value.packed_fields, value.additional_packed_ranges}, value.unpacked_range.has_value()});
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
                            value.packed_fields, value.additional_packed_ranges}, value.unpacked_range.has_value()});
                }
            }
            node.after_last_token = index_;
            return node;
        } else if ((synthesis || profile_ == SyntaxProfile::FourStateDevelopment) &&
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
            (at("typedef") || property_check_at() || labeled_property_check());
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
        if (!genvar.empty()) {
            generate_scopes_.back().values.emplace(genvar, GenerateValue{
                {ScalarType::Integer, true, std::nullopt}, false});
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
                            connection.actual = at(")") ? ExpressionSpan{index_, index_} : parse_expression_span();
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
                connection.actual = (at(",") || at(")")) ? ExpressionSpan{index_, index_} : parse_expression_span();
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
                                          std::optional<std::size_t> owner_depth = std::nullopt) {
        const auto name = std::string(type_width_prefix) + (active_package_.empty() ?
            "module/" + current_module_.name : "package/" + active_package_ + "::") + "/" + std::to_string(start);
        ParameterSyntax query{name, location, type.scalar, type.is_signed, std::nullopt, true,
            type.range, std::nullopt, initializer_order_.value_or(start), type.fields, {}, type.additional_ranges,
            std::nullopt, std::nullopt, true};
        const auto depth = owner_depth.value_or(generate_scopes_.size());
        if (depth != 0) {
            if (cast) query.enum_type = type.enum_type;
            generate_scopes_[depth - 1].constants.push_back(std::move(query));
        } else if (active_package_.empty()) current_module_.localparams.push_back(std::move(query));
        else add_package_constant(std::move(query));
        return name;
    }

    std::optional<PackedType> packed_signal_type(const std::string& name, bool unpacked_element = false,
                                                 std::size_t* owner_depth = nullptr) const {
        const auto local = active_local_types_.find(name);
        if (local != active_local_types_.end()) return unpacked_element ? std::nullopt : std::optional(local->second);
        if (active_subprogram_types_) {
            const auto found = active_subprogram_types_->find(name);
            if (found != active_subprogram_types_->end()) {
                return unpacked_element ? std::nullopt : std::optional(found->second);
            }
        }
        for (auto depth = generate_scopes_.size(); depth > 0; --depth) {
            const auto& values = generate_scopes_[depth - 1].values;
            const auto found = values.find(name);
            if (found == values.end()) continue;
            if (found->second.unpacked != unpacked_element) return std::nullopt;
            if (owner_depth) *owner_depth = depth;
            return found->second.type;
        }
        if (owner_depth) *owner_depth = 0;
        for (const auto& signal : current_module_.signals) {
            if (signal.name != name || signal.unpacked_range.has_value() != unpacked_element) continue;
            return PackedType{signal.type, signal.is_signed, signal.packed_range, signal.enum_type,
                signal.packed_fields, signal.additional_packed_ranges};
        }
        for (const auto& port : current_module_.ports) {
            if (port.name != name || port.unpacked_range.has_value() != unpacked_element) continue;
            return PackedType{port.type, port.is_signed, port.packed_range, port.enum_type,
                port.packed_fields, port.additional_packed_ranges};
        }
        for (const auto* declarations : {&current_module_.localparams, &current_module_.parameters}) {
            for (const auto& parameter : *declarations) {
                if (parameter.name == name && parameter.type != ScalarType::Untyped &&
                    parameter.unpacked_range.has_value() == unpacked_element) {
                    return PackedType{parameter.type, parameter.is_signed, parameter.packed_range,
                        parameter.enum_type, parameter.packed_fields, parameter.additional_packed_ranges};
                }
            }
        }
        return std::nullopt;
    }

    void parse_width_query_index() {
        if (!accept("+")) accept("-");
        const auto index = advance();
        if (index.kind == TokenKind::Number) {
            validate_number(index, {});
        } else if (index.kind != TokenKind::Identifier || !packed_signal_type(index.text)) {
            fail(index, "$bits element index requires an integral literal or a declared packed value",
                 InputDiagnosticKind::Unsupported);
        }
        if (at(":") || at("+:") || at("-:")) {
            fail(current(), "$bits part-select operands are outside the supported profile",
                 InputDiagnosticKind::Unsupported);
        }
        expect("]");
    }

    void parse_type_width_query() {
        const auto start = index_;
        const auto keyword = expect("$bits");
        if (active_package_.empty() && !current_module_active_) {
            fail(keyword, "$bits of a packed type requires module or package scope", InputDiagnosticKind::Unsupported);
        }
        expect("(");
        std::optional<PackedType> expression_type;
        const bool expression_scope = active_subprogram_types_ || (current_module_active_ && active_package_.empty());
        bool unpacked_element = false;
        auto owner_depth = generate_scopes_.size();
        if (expression_scope && look().text == "[") {
            expression_type = packed_signal_type(current().text, false, &owner_depth);
            if (!expression_type) {
                expression_type = packed_signal_type(current().text, true, &owner_depth);
                unpacked_element = expression_type.has_value();
            }
        }
        if (!expression_type && (packed_type_at() || integer_signal_at()) && look().text != ".") {
            owner_depth = generate_scopes_.size();
            expression_type = parse_optional_parameter_type(&owner_depth);
        } else if (expression_scope && current().kind == TokenKind::Identifier) {
            const auto& expression_name = advance();
            if (!expression_type) expression_type = packed_signal_type(expression_name.text, false, &owner_depth);
            if (!expression_type) {
                fail(expression_name, "$bits expression must name a supported packed value or selected fixed-array element",
                     InputDiagnosticKind::Unsupported);
            }
            while (at("[") || at(".")) {
                auto& type = *expression_type;
                if (accept("[")) {
                    if (unpacked_element) {
                        unpacked_element = false;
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
                    parse_width_query_index();
                    continue;
                }
                if (type.range || !type.additional_ranges.empty() || type.fields.empty()) {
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
        tokens_[start].text = register_type_width_query(type, keyword.location, start, false, owner_depth);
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

    void parse_primary() {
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
            if (in_sva_ && profile_ == SyntaxProfile::FourStateDevelopment && accept("first_match")) {
                expect("(");
                parse_sva_sequence(false);
                if (at(",")) {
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
            const bool standalone = in_sva_ && !current_module_active_;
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
                const bool allow_calls = current_module_active_ || function_result_.has_value();
                if (accept("::")) {
                    const auto member = expect_identifier("package member");
                    const auto qualified = name.text + "::" + member.text;
                    if (allow_calls && at("(")) {
                        if (!package_names_.count(name.text)) fail(name, "unknown package '" + name.text + "'");
                    } else if (!package_constant_index_.count(qualified)) {
                        fail(member, "unknown package constant '" + qualified + "'");
                    }
                }
                if (allow_calls && accept("(")) {
                    if (!at(")")) {
                        do { parse_expression(); } while (accept(","));
                    }
                    expect(")");
                    return;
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
                expect("}");
                return;
            }
            while (accept(",")) {
                parse_expression();
            }
            expect("}");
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
            parse_constant_bound("$past delay", false);
            if (at(",")) {
                fail(current(), "$past gating and alternate clocks are outside the finite SVA profile",
                     InputDiagnosticKind::Unsupported);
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
        for (const char raw : digits) {
            if (raw == '_') continue;
            const char digit = static_cast<char>(std::tolower(
                static_cast<unsigned char>(raw)));
            if (quote == 0 && (digit == 'x' || digit == 'z' || digit == '?')) {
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
    std::vector<ParsedModule> modules_;
    std::vector<BindSyntax> binds_;
    std::vector<PropertyDeclarationSyntax> standalone_declarations_;
    std::vector<PropertyCheckSyntax> standalone_checks_;
    std::map<std::size_t, std::pair<std::size_t, std::string>> hierarchical_operands_;
    std::size_t index_ = 0;
    bool in_sva_ = false;
    bool allow_case_equality_ = false;
    bool in_constant_expression_ = false;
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
    std::size_t packed_struct_depth_ = 0;
    ParsedModule current_module_;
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
    std::map<std::string, std::string> unit_imports_;
    PackageTypeContext* external_packages_ = nullptr;
    std::string active_package_;
    std::size_t source_end_ = 0;
    bool declared_package_ = false;
};

} // namespace

ParseError::ParseError(SourceLocation location, const std::string& message, InputDiagnosticKind kind)
    : std::runtime_error(location.file + ":" + std::to_string(location.line) +
                         ":" + std::to_string(location.column) + ": " +
                         message),
      location_(std::move(location)), kind_(kind) {}

SyntaxUnit parse_source(std::vector<Token> tokens, bool allow_empty, SyntaxProfile profile,
                        PackageTypeContext* packages) {
    return Parser(std::move(tokens), profile, packages).run(allow_empty);
}

} // namespace q3a::frontend
