#include "json.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace rkrobot {
namespace json {
namespace {

constexpr int kMaxDepth = 32;

struct Parser {
    const std::string& text;
    size_t pos = 0;
    std::string error;

    explicit Parser(const std::string& input) : text(input) {}

    bool fail(const std::string& message) {
        if (error.empty()) {
            error = message + " at byte " + std::to_string(pos);
        }
        return false;
    }

    void skip_space() {
        while (pos < text.size()) {
            char c = text[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool parse_value(Value& out, int depth) {
        if (depth > kMaxDepth) {
            return fail("nesting too deep");
        }
        skip_space();
        if (pos >= text.size()) {
            return fail("unexpected end of input");
        }
        char c = text[pos];
        switch (c) {
            case '{':
                return parse_object(out, depth);
            case '[':
                return parse_array(out, depth);
            case '"':
                out.type = Value::Type::String;
                return parse_string(out.string);
            case 't':
                return literal("true", out, true);
            case 'f':
                return literal("false", out, false);
            case 'n':
                return literal_null(out);
            default:
                if (c == '-' || (c >= '0' && c <= '9')) {
                    return parse_number(out);
                }
                return fail("unexpected character");
        }
    }

    bool literal(const char* word, Value& out, bool value) {
        size_t len = std::strlen(word);
        if (text.compare(pos, len, word) != 0) {
            return fail("invalid literal");
        }
        pos += len;
        out.type = Value::Type::Bool;
        out.boolean = value;
        return true;
    }

    bool literal_null(Value& out) {
        if (text.compare(pos, 4, "null") != 0) {
            return fail("invalid literal");
        }
        pos += 4;
        out.type = Value::Type::Null;
        return true;
    }

    bool parse_string(std::string& out) {
        if (pos >= text.size() || text[pos] != '"') {
            return fail("expected string");
        }
        ++pos;
        out.clear();
        while (pos < text.size()) {
            unsigned char c = static_cast<unsigned char>(text[pos++]);
            if (c == '"') {
                return true;
            }
            if (c < 0x20) {
                return fail("control character in string");
            }
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos >= text.size()) {
                return fail("truncated escape");
            }
            char esc = text[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (!parse_unicode(out)) {
                        return false;
                    }
                    break;
                default:
                    return fail("invalid escape");
            }
        }
        return fail("unterminated string");
    }

    bool parse_hex4(unsigned& value) {
        if (pos + 4 > text.size()) {
            return fail("truncated \\u escape");
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = text[pos++];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= static_cast<unsigned>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value |= static_cast<unsigned>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                value |= static_cast<unsigned>(c - 'A' + 10);
            } else {
                return fail("invalid \\u escape");
            }
        }
        return true;
    }

    static void append_utf8(std::string& out, unsigned cp) {
        if (cp <= 0x7f) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7ff) {
            out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else if (cp <= 0xffff) {
            out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        } else {
            out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
        }
    }

    bool parse_unicode(std::string& out) {
        unsigned cp = 0;
        if (!parse_hex4(cp)) {
            return false;
        }
        if (cp >= 0xd800 && cp <= 0xdbff) {
            if (pos + 6 > text.size() || text[pos] != '\\' || text[pos + 1] != 'u') {
                return fail("missing low surrogate");
            }
            pos += 2;
            unsigned low = 0;
            if (!parse_hex4(low)) {
                return false;
            }
            if (low < 0xdc00 || low > 0xdfff) {
                return fail("invalid low surrogate");
            }
            cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
        } else if (cp >= 0xdc00 && cp <= 0xdfff) {
            return fail("unexpected low surrogate");
        }
        append_utf8(out, cp);
        return true;
    }

    bool parse_number(Value& out) {
        size_t start = pos;
        bool integer = true;
        if (text[pos] == '-') {
            ++pos;
        }
        if (pos >= text.size()) {
            return fail("truncated number");
        }
        if (text[pos] == '0') {
            ++pos;
        } else if (text[pos] >= '1' && text[pos] <= '9') {
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
                ++pos;
            }
        } else {
            return fail("invalid number");
        }
        if (pos < text.size() && text[pos] == '.') {
            integer = false;
            ++pos;
            size_t digits = pos;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
                ++pos;
            }
            if (pos == digits) {
                return fail("invalid fraction");
            }
        }
        if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
            integer = false;
            ++pos;
            if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) {
                ++pos;
            }
            size_t digits = pos;
            while (pos < text.size() && text[pos] >= '0' && text[pos] <= '9') {
                ++pos;
            }
            if (pos == digits) {
                return fail("invalid exponent");
            }
        }
        std::string token = text.substr(start, pos - start);
        errno = 0;
        char* end = nullptr;
        if (integer) {
            errno = 0;
            long long value = std::strtoll(token.c_str(), &end, 10);
            if (errno == 0 && end && *end == '\0') {
                out.type = Value::Type::Number;
                out.is_integer = true;
                out.integer = value;
                out.number = static_cast<double>(value);
                return true;
            }
        }
        errno = 0;
        double value = std::strtod(token.c_str(), &end);
        if (errno != 0 || !end || *end != '\0' || !std::isfinite(value)) {
            return fail("number out of range");
        }
        out.type = Value::Type::Number;
        out.is_integer = false;
        out.number = value;
        return true;
    }

    bool parse_array(Value& out, int depth) {
        ++pos;  // '['
        out.type = Value::Type::Array;
        out.array.clear();
        skip_space();
        if (pos < text.size() && text[pos] == ']') {
            ++pos;
            return true;
        }
        while (true) {
            Value item;
            if (!parse_value(item, depth + 1)) {
                return false;
            }
            out.array.push_back(std::move(item));
            skip_space();
            if (pos >= text.size()) {
                return fail("unterminated array");
            }
            char c = text[pos++];
            if (c == ']') {
                return true;
            }
            if (c != ',') {
                return fail("expected ',' or ']'");
            }
        }
    }

    bool parse_object(Value& out, int depth) {
        ++pos;  // '{'
        out.type = Value::Type::Object;
        out.object.clear();
        skip_space();
        if (pos < text.size() && text[pos] == '}') {
            ++pos;
            return true;
        }
        while (true) {
            skip_space();
            std::string key;
            if (!parse_string(key)) {
                return false;
            }
            skip_space();
            if (pos >= text.size() || text[pos] != ':') {
                return fail("expected ':'");
            }
            ++pos;
            Value item;
            if (!parse_value(item, depth + 1)) {
                return false;
            }
            out.object[key] = std::move(item);
            skip_space();
            if (pos >= text.size()) {
                return fail("unterminated object");
            }
            char c = text[pos++];
            if (c == '}') {
                return true;
            }
            if (c != ',') {
                return fail("expected ',' or '}'");
            }
        }
    }
};

void dump_value(const Value& value, std::string& out);

void dump_string(const std::string& text, std::string& out) {
    out.push_back('"');
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
}

void dump_value(const Value& value, std::string& out) {
    switch (value.type) {
        case Value::Type::Null:
            out += "null";
            break;
        case Value::Type::Bool:
            out += value.boolean ? "true" : "false";
            break;
        case Value::Type::Number:
            if (value.is_integer) {
                out += std::to_string(value.integer);
            } else {
                char buf[40];
                std::snprintf(buf, sizeof(buf), "%.17g", value.number);
                out += buf;
            }
            break;
        case Value::Type::String:
            dump_string(value.string, out);
            break;
        case Value::Type::Array: {
            out.push_back('[');
            bool first = true;
            for (const auto& item : value.array) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                dump_value(item, out);
            }
            out.push_back(']');
            break;
        }
        case Value::Type::Object: {
            out.push_back('{');
            bool first = true;
            for (const auto& entry : value.object) {
                if (!first) {
                    out.push_back(',');
                }
                first = false;
                dump_string(entry.first, out);
                out.push_back(':');
                dump_value(entry.second, out);
            }
            out.push_back('}');
            break;
        }
    }
}

}  // namespace

const Value* Value::find(const std::string& key) const {
    if (type != Type::Object) {
        return nullptr;
    }
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
}

const Value* Value::at(size_t index) const {
    if (type != Type::Array || index >= array.size()) {
        return nullptr;
    }
    return &array[index];
}

bool parse(const std::string& text, Value& out, std::string& error) {
    Parser parser(text);
    out = Value();
    if (!parser.parse_value(out, 0)) {
        error = parser.error;
        return false;
    }
    parser.skip_space();
    if (parser.pos != text.size()) {
        error = "trailing characters at byte " + std::to_string(parser.pos);
        return false;
    }
    error.clear();
    return true;
}

std::string dump(const Value& value) {
    std::string out;
    dump_value(value, out);
    return out;
}

std::string quote(const std::string& text) {
    std::string out;
    dump_string(text, out);
    return out;
}

}  // namespace json
}  // namespace rkrobot
