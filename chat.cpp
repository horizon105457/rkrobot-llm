#include "chat.hpp"

namespace rkrobot {
bool validate_generation_options(const json::Value& request, const Config& config, std::string& error) {
    if (const auto* value = request.find("max_tokens")) {
        if (!value->is_number() || !value->is_integer || value->integer != config.max_new_tokens) {
            error = "this runtime fixes max_tokens at " + std::to_string(config.max_new_tokens);
            return false;
        }
    }
    for (const char* name : {"temperature", "top_p"}) {
        if (const auto* value = request.find(name)) {
            const float configured = std::string(name) == "temperature" ? config.temperature : config.top_p;
            if (!value->is_number() || static_cast<float>(value->number) != configured) {
                error = std::string("this runtime fixes ") + name + " at model initialisation";
                return false;
            }
        }
    }
    return true;
}

namespace {

constexpr std::size_t kMaxMessages = 32;
constexpr std::size_t kMaxPromptBytes = 64u * 1024u;

bool text_content(const json::Value& content, std::string& out, std::string& error) {
    if (content.is_string()) {
        out = content.string;
        return true;
    }
    if (!content.is_array()) {
        error = "message content must be a string or an array";
        return false;
    }
    for (const auto& part : content.array) {
        if (!part.is_object()) {
            error = "message content part must be an object";
            return false;
        }
        const json::Value* type = part.find("type");
        if (!type || !type->is_string()) {
            error = "message content part is missing type";
            return false;
        }
        if (type->string == "text") {
            const json::Value* text = part.find("text");
            if (!text || !text->is_string()) {
                error = "text content part is missing text";
                return false;
            }
            out += text->string;
        } else if (type->string == "image_url") {
            error = "image input is not enabled in this build";
            return false;
        } else {
            error = "unsupported message content type: " + type->string;
            return false;
        }
    }
    return true;
}

}  // namespace

bool build_prompt(const json::Value& messages, std::string& prompt, std::string& error) {
    if (!messages.is_array()) {
        error = "messages must be an array";
        return false;
    }
    if (messages.array.empty() || messages.array.size() > kMaxMessages) {
        error = "messages must contain 1 to 32 entries";
        return false;
    }
    prompt.clear();
    for (const auto& message : messages.array) {
        if (!message.is_object()) {
            error = "each message must be an object";
            return false;
        }
        const json::Value* role = message.find("role");
        const json::Value* content = message.find("content");
        if (!role || !role->is_string() || !content) {
            error = "each message needs a role and content";
            return false;
        }
        if (role->string != "system" && role->string != "user" && role->string != "assistant") {
            error = "unsupported message role: " + role->string;
            return false;
        }
        std::string text;
        if (!text_content(*content, text, error)) {
            return false;
        }
        prompt += "<|im_start|>" + role->string + "\n" + text + "<|im_end|>\n";
        if (prompt.size() > kMaxPromptBytes) {
            error = "prompt exceeds 64 KiB";
            return false;
        }
    }
    prompt += "<|im_start|>assistant\n";
    return true;
}

}  // namespace rkrobot
