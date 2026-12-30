#include "chat.hpp"
#include "json.hpp"
#include "config.hpp"
#include "http.hpp"
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <string>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {

bool test_response_failure_log() {
    int sockets[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0) return false;
    FILE* capture = tmpfile();
    if (!capture) { close(sockets[0]); close(sockets[1]); return false; }
    int saved = dup(STDERR_FILENO);
    if (saved < 0 || dup2(fileno(capture), STDERR_FILENO) < 0) return false;
    close(sockets[1]);
    rkrobot::write_response(sockets[0], 200, "PRIVATE_RESPONSE_SENTINEL");
    close(sockets[0]);
    fflush(stderr);
    dup2(saved, STDERR_FILENO);
    close(saved);
    rewind(capture);
    char buffer[1024]{};
    const auto count = fread(buffer, 1, sizeof(buffer), capture);
    fclose(capture);
    const std::string log(buffer, count);
    return log.find("response_send_failed") != std::string::npos &&
           log.find("PRIVATE_RESPONSE_SENTINEL") == std::string::npos;
}

bool test_startup_config() {
    char pattern[] = "/tmp/rkrobot-llm-config-XXXXXX";
    const char* directory = mkdtemp(pattern);
    if (!directory) return false;
    const auto path = std::filesystem::path(directory) / "config.yaml";
    auto load = [&](const std::string& text, rkrobot::Config& config) {
        { std::ofstream output(path); output << text; }
        std::string error;
        return rkrobot::load_config(path.string(), config, error);
    };
    bool ok = true;
    for (const char* invalid : {"temperature: nan\n", "temperature:\n", "top_p: nan\n", "top_p: inf\n", "top_p: 0\n", "max_new_tokens: 0\n", "top_k: 0\n", "top_k: 2147483648\n", "repeat_penalty: nan\n", "repeat_penalty: 0\n", "socket: relative.sock\n"}) {
        rkrobot::Config config;
        if (load(invalid, config)) { std::fprintf(stderr, "accepted invalid startup config: %s", invalid); ok = false; }
    }
    rkrobot::Config configured;
    if (!load("cpu_cores: [4, 5]\n", configured)) {
        std::fprintf(stderr, "explicit CPU list rejected\n"); ok = false;
    }
    ok = configured.cpu_cores == std::vector<unsigned>({4, 5}) && ok;
    for (const char* invalid : {"[]", "[4,4]", "[-1]", "[32]", "[4.5]", "[true]", "4", "[0,1,2,3,4,5,6,7,8]"}) {
        rkrobot::Config config;
        if (load(std::string("cpu_cores: ") + invalid + "\n", config)) ok = false;
    }
    if (!load("top_k: 40\nrepeat_penalty: 1.1\n", configured)) {
        std::fprintf(stderr, "startup sampler configuration rejected\n"); ok = false;
    }
    ok = configured.top_k == 40 && configured.repeat_penalty == 1.1f && ok;
    rkrobot::Config shipped;
    std::string error;
    if (!rkrobot::load_config("config.yaml", shipped, error)) return false;
    ok = load("context_length: 8192\nmax_new_tokens: 128\ntemperature: 0.7\ntop_p: 0.8\n", configured) && ok;
    ok = configured.context_length == 8192 && configured.max_new_tokens == 128 && configured.temperature == 0.7f && configured.top_p == 0.8f && ok;
    rkrobot::json::Value request;
    ok = rkrobot::json::parse("{\"max_tokens\":128,\"temperature\":0.7,\"top_p\":0.8}", request, error) && ok;
    ok = rkrobot::validate_generation_options(request, configured, error) && ok;
    ok = !rkrobot::validate_generation_options(request, rkrobot::Config{}, error) && ok;
    std::filesystem::remove_all(directory);
    return ok;
}

bool test_model_integrity() {
    char pattern[] = "/tmp/rkrobot-llm-integrity-XXXXXX";
    const char* directory = mkdtemp(pattern);
    if (!directory) return false;
    struct Fixture {
        std::filesystem::path path;
        ~Fixture() { std::filesystem::remove_all(path); }
    } fixture{directory};
    auto write = [&](const char* name, const std::string& data) {
        std::ofstream(fixture.path / name, std::ios::binary) << data;
    };
    const std::string entry = "{\"bytes\":3,\"sha256\":\"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad\"}";
    const std::string prefix = "{\"model\":\"fixture\",\"platform\":\"rk3588\",\"npu_cores\":1,\"dtype\":\"w8a8\",\"runtime\":\"1.2.3\",\"artifacts\":";
    const std::string valid = prefix + "{\"model.rkllm\":" + entry + "}}";
    write("model.rkllm", "abc");
    write("manifest.json", valid);
    rkrobot::Manifest manifest;
    std::string error;
    if (!rkrobot::verify_model_dir(directory, "rk3588", manifest, error)) return false;
    if (rkrobot::verify_model_dir(directory, "rk3576", manifest, error)) return false;
    std::string dual = valid;
    dual.replace(dual.find("rk3588"), 6, "rk3576");
    const std::string field = "\"npu_cores\":";
    const auto pos = dual.find(field) + field.size();
    dual[pos] = '2';
    write("manifest.json", dual);
    if (!rkrobot::verify_model_dir(directory, "rk3576", manifest, error)) return false;
    dual[pos] = '3';
    write("manifest.json", dual);
    if (rkrobot::verify_model_dir(directory, "rk3576", manifest, error)) return false;
    write("manifest.json", valid);
    // Same size: the old stat-only implementation incorrectly accepted this.
    write("model.rkllm", "abd");
    if (rkrobot::verify_model_dir(directory, "rk3588", manifest, error) || error.find("sha256 mismatch") == std::string::npos) return false;
    write("model.rkllm", "abc");
    for (const std::string& invalid : {prefix + "{}}",
            std::string(valid).replace(valid.find("rk3588"), 6, "rk3568"),
            std::string(valid).replace(valid.find("1.2.3"), 5, "1.0.0"),
            prefix + "{\"model.rkllm\":{\"bytes\":3},\"vision.rknn\":" + entry + "}}"}) {
        write("manifest.json", invalid);
        if (rkrobot::verify_model_dir(directory, "rk3588", manifest, error)) return false;
    }
    return true;
}

rkrobot::json::Value text_message(const std::string& role, const std::string& content) {
    rkrobot::json::Value message;
    message.type = rkrobot::json::Value::Type::Object;
    message.object["role"].type = rkrobot::json::Value::Type::String;
    message.object["role"].string = role;
    message.object["content"].type = rkrobot::json::Value::Type::String;
    message.object["content"].string = content;
    return message;
}

bool expect_failure(const char* label, const rkrobot::json::Value& messages) {
    std::string prompt;
    std::string error;
    if (rkrobot::build_prompt(messages, prompt, error)) {
        std::fprintf(stderr, "expected failure: %s\n", label);
        return false;
    }
    return true;
}

}  // namespace

int main() {
    if (!test_response_failure_log()) {
        std::fprintf(stderr, "response failure logging contract failed\n");
        return 1;
    }
    if (!test_startup_config()) return 1;
    if (!test_model_integrity()) {
        std::fprintf(stderr, "model integrity contract failed\n");
        return 1;
    }
    for (const auto& sample : {std::pair<const char*, bool>{"{}", true},
            {"{\"max_tokens\":256,\"temperature\":0.2,\"top_p\":0.9}", true},
            {"{\"max_tokens\":8}", false}, {"{\"max_tokens\":256.1}", false},
            {"{\"max_tokens\":\"256\"}", false}, {"{\"temperature\":null}", false},
            {"{\"temperature\":0.7}", false}, {"{\"top_p\":0.5}", false}}) {
        rkrobot::json::Value request;
        std::string error;
        if (!rkrobot::json::parse(sample.first, request, error) ||
            rkrobot::validate_generation_options(request, rkrobot::Config{}, error) != sample.second) {
            std::fprintf(stderr, "generation options contract failed\n");
            return 1;
        }
    }
    std::string prompt;
    std::string error;
    rkrobot::json::Value messages;
    messages.type = rkrobot::json::Value::Type::Array;
    messages.array.push_back(text_message("system", "Be brief."));
    messages.array.push_back(text_message("user", "Hello"));
    if (!rkrobot::build_prompt(messages, prompt, error)) {
        std::fprintf(stderr, "build_prompt failed: %s\n", error.c_str());
        return 1;
    }
    const std::string prefix = "<|im_start|>system\nBe brief.<|im_end|>\n<|im_start|>user\nHello<|im_end|>\n";
    if (prompt.compare(0, prefix.size(), prefix) != 0 ||
        prompt.find("<|im_start|>assistant\n") == std::string::npos) {
        std::fprintf(stderr, "unexpected prompt: %s\n", prompt.c_str());
        return 1;
    }

    rkrobot::json::Value image_message = text_message("user", "");
    image_message.object["content"].type = rkrobot::json::Value::Type::Array;
    rkrobot::json::Value part;
    part.type = rkrobot::json::Value::Type::Object;
    part.object["type"].type = rkrobot::json::Value::Type::String;
    part.object["type"].string = "image_url";
    part.object["image_url"].type = rkrobot::json::Value::Type::Object;
    image_message.object["content"].array.push_back(part);
    if (!expect_failure("image_url", image_message)) {
        return 1;
    }

    rkrobot::json::Value many;
    many.type = rkrobot::json::Value::Type::Array;
    for (int i = 0; i < 33; ++i) {
        many.array.push_back(text_message("user", std::to_string(i)));
    }
    if (!expect_failure("too many messages", many)) {
        return 1;
    }

    rkrobot::json::Value parsed;
    std::string parse_error;
    if (!rkrobot::json::parse("{\"messages\":[{\"role\":\"user\",\"content\":\"hi\"}]}", parsed, parse_error)) {
        std::fprintf(stderr, "json parse failed: %s\n", parse_error.c_str());
        return 1;
    }
    if (!parsed.is_object() || !parsed.find("messages") || !parsed.find("messages")->is_array()) {
        std::fprintf(stderr, "unexpected JSON shape\n");
        return 1;
    }

    std::printf("llm-service contract ok\n");
    return 0;
}
