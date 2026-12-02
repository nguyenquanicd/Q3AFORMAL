#pragma once

#include <string>
#include <string_view>

namespace q3a {

enum class JsonStringFormat { Plain, Embedded, EmbeddedHexControls };

inline std::string quote_json_string(std::string_view value, JsonStringFormat format = JsonStringFormat::Plain) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    result.reserve(value.size() + 2);
    result.push_back('"');
    for (const unsigned char ch : value) {
        const bool html = format != JsonStringFormat::Plain && (ch == '<' || ch == '>' || ch == '&');
        if (ch == '"' || ch == '\\') {
            result.push_back('\\');
        } else if (ch < 32 || html) {
            char short_escape = '\0';
            if (format != JsonStringFormat::EmbeddedHexControls) {
                switch (ch) {
                case '\b': short_escape = 'b'; break;
                case '\f': short_escape = 'f'; break;
                case '\n': short_escape = 'n'; break;
                case '\r': short_escape = 'r'; break;
                case '\t': short_escape = 't'; break;
                default: break;
                }
            }
            if (short_escape) {
                result.push_back('\\');
                result.push_back(short_escape);
            } else {
                result += "\\u00";
                result.push_back(hex[ch >> 4]);
                result.push_back(hex[ch & 0x0f]);
            }
            continue;
        }
        result.push_back(static_cast<char>(ch));
    }
    result.push_back('"');
    return result;
}

} // namespace q3a
