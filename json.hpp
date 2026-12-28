// Minimal JSON value used by the on-device LLM service. The service accepts
// untrusted request bodies, so parsing is bounded and rejects trailing input.
#ifndef RKROBOT_LLM_JSON_HPP
#define RKROBOT_LLM_JSON_HPP

#include <map>
#include <string>
#include <vector>

namespace rkrobot {
namespace json {

struct Value {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    bool is_integer = false;
    long long integer = 0;
    double number = 0.0;
    std::string string;
    std::vector<Value> array;
    std::map<std::string, Value> object;

    bool null() const { return type == Type::Null; }
    bool is_object() const { return type == Type::Object; }
    bool is_array() const { return type == Type::Array; }
    bool is_string() const { return type == Type::String; }
    bool is_number() const { return type == Type::Number; }

    const Value* find(const std::string& key) const;
    const Value* at(size_t index) const;
};

bool parse(const std::string& text, Value& out, std::string& error);
std::string dump(const Value& value);
std::string quote(const std::string& text);

}  // namespace json
}  // namespace rkrobot

#endif
