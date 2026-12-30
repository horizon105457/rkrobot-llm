#include "chat.hpp"
#include "config.hpp"
#include "engine.hpp"
#include "http.hpp"
#include "json.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

std::string model_platform() {
    std::ifstream dt("/sys/firmware/devicetree/base/compatible", std::ios::binary);
    std::string id, target;
    while (std::getline(dt, id, '\0')) {
        std::string candidate;
        if (id == "rockchip,rk3576")
            candidate = "rk3576";
        else if (id == "rockchip,rk3588s" || id == "rockchip,rk3588")
            candidate = "rk3588";
        else
            continue;
        if (!target.empty() && target != candidate)
            return {};
        target = candidate;
    }
    return target;
}

volatile std::sig_atomic_t g_stop = 0;

void handle_signal(int) {
    g_stop = 1;
}

std::string error_body(const std::string& message, const std::string& type) {
    return "{\"error\":{\"message\":" + rkrobot::json::quote(message) + ",\"type\":" + rkrobot::json::quote(type) +
           "}}";
}

std::string health_body(const rkrobot::Config& config, const rkrobot::Manifest& manifest) {
    rkrobot::json::Value root;
    root.type = rkrobot::json::Value::Type::Object;
    root.object["status"].type = rkrobot::json::Value::Type::String;
    root.object["status"].string = "ok";
    root.object["model"].type = rkrobot::json::Value::Type::String;
    root.object["model"].string = manifest.model;
    root.object["platform"].type = rkrobot::json::Value::Type::String;
    root.object["platform"].string = manifest.platform;
    root.object["npu_cores"].type = rkrobot::json::Value::Type::Number;
    root.object["npu_cores"].is_integer = true;
    root.object["npu_cores"].integer = manifest.npu_cores;
    root.object["context_length"].type = rkrobot::json::Value::Type::Number;
    root.object["context_length"].is_integer = true;
    root.object["context_length"].integer = config.context_length;
    root.object["ready"].type = rkrobot::json::Value::Type::Bool;
    root.object["ready"].boolean = true;
    return rkrobot::json::dump(root);
}

std::string models_body(const rkrobot::Manifest& manifest) {
    return "{\"object\":\"list\",\"data\":[{\"id\":" + rkrobot::json::quote(manifest.model) +
           ",\"object\":\"model\",\"created\":0,\"owned_by\":\"rkrobot\"}]}";
}

int chat_completion(const rkrobot::Config& config, const rkrobot::Manifest& manifest, rkrobot::Engine& engine,
                    const std::string& body, std::string& response) {
    rkrobot::json::Value root;
    std::string parse_error;
    if (!rkrobot::json::parse(body, root, parse_error)) {
        response = error_body("invalid JSON: " + parse_error, "invalid_request_error");
        return 400;
    }
    if (!root.is_object()) {
        response = error_body("request body must be an object", "invalid_request_error");
        return 400;
    }
    if (const auto* model = root.find("model")) {
        if (!model->is_string() || model->string != manifest.model) {
            response = error_body("model does not match loaded model", "invalid_request_error");
            return 400;
        }
    }
    if (const rkrobot::json::Value* stream = root.find("stream")) {
        if (stream->type != rkrobot::json::Value::Type::Bool || stream->boolean) {
            response = error_body("streaming is not enabled in this build", "invalid_request_error");
            return 400;
        }
    }
    const rkrobot::json::Value* messages = root.find("messages");
    if (!messages) {
        response = error_body("messages is required", "invalid_request_error");
        return 400;
    }
    std::string prompt;
    std::string prompt_error;
    if (!rkrobot::build_prompt(*messages, prompt, prompt_error)) {
        response = error_body(prompt_error, "invalid_request_error");
        return 400;
    }

    std::string options_error;
    if (!rkrobot::validate_generation_options(root, config, options_error)) {
        response = error_body(options_error, "invalid_request_error");
        return 400;
    }

    rkrobot::Usage usage;
    std::string text;
    std::string generation_error;
    if (!engine.generate(prompt, text, usage, generation_error)) {
        response = error_body(generation_error, "server_error");
        return 503;
    }

    std::time_t now = std::time(nullptr);
    char id[64];
    std::snprintf(id, sizeof(id), "chatcmpl-%ld-%d", static_cast<long>(now), static_cast<int>(getpid()));
    rkrobot::json::Value out;
    out.type = rkrobot::json::Value::Type::Object;
    out.object["id"].type = rkrobot::json::Value::Type::String;
    out.object["id"].string = id;
    out.object["object"].type = rkrobot::json::Value::Type::String;
    out.object["object"].string = "chat.completion";
    out.object["created"].type = rkrobot::json::Value::Type::Number;
    out.object["created"].is_integer = true;
    out.object["created"].integer = static_cast<long long>(now);
    out.object["model"].type = rkrobot::json::Value::Type::String;
    out.object["model"].string = manifest.model;

    rkrobot::json::Value message;
    message.type = rkrobot::json::Value::Type::Object;
    message.object["role"].type = rkrobot::json::Value::Type::String;
    message.object["role"].string = "assistant";
    message.object["content"].type = rkrobot::json::Value::Type::String;
    message.object["content"].string = text;

    rkrobot::json::Value choice;
    choice.type = rkrobot::json::Value::Type::Object;
    choice.object["index"].type = rkrobot::json::Value::Type::Number;
    choice.object["index"].is_integer = true;
    choice.object["message"] = message;
    choice.object["finish_reason"].type = rkrobot::json::Value::Type::String;
    choice.object["finish_reason"].string = "stop";

    rkrobot::json::Value choices;
    choices.type = rkrobot::json::Value::Type::Array;
    choices.array.push_back(choice);
    out.object["choices"] = choices;

    rkrobot::json::Value usage_value;
    usage_value.type = rkrobot::json::Value::Type::Object;
    usage_value.object["prompt_tokens"].type = rkrobot::json::Value::Type::Number;
    usage_value.object["prompt_tokens"].is_integer = true;
    usage_value.object["prompt_tokens"].integer = usage.prompt_tokens;
    usage_value.object["completion_tokens"].type = rkrobot::json::Value::Type::Number;
    usage_value.object["completion_tokens"].is_integer = true;
    usage_value.object["completion_tokens"].integer = usage.completion_tokens;
    usage_value.object["total_tokens"].type = rkrobot::json::Value::Type::Number;
    usage_value.object["total_tokens"].is_integer = true;
    usage_value.object["total_tokens"].integer = usage.prompt_tokens + usage.completion_tokens;
    out.object["usage"] = usage_value;

    response = rkrobot::json::dump(out);
    return 200;
}

int serve_connection(int fd, const rkrobot::Config& config, const rkrobot::Manifest& manifest, rkrobot::Engine& engine) {
    struct timeval timeout {};
    timeout.tv_sec = config.request_timeout_s;
    timeout.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

    rkrobot::Request request;
    std::string read_error;
    if (!rkrobot::read_request(fd, config.max_body_bytes, request, read_error)) {
        int status = read_error == "request body too large" ? 413 : 400;
        rkrobot::write_response(fd, status, error_body(read_error, "invalid_request_error"));
        return status;
    }

    if (request.method == "GET" && request.path == "/health") {
        rkrobot::write_response(fd, 200, health_body(config, manifest));
        return 200;
    }
    if (request.method == "GET" && request.path == "/v1/models") {
        rkrobot::write_response(fd, 200, models_body(manifest));
        return 200;
    }
    if (request.path == "/v1/chat/completions") {
        if (request.method != "POST") {
            rkrobot::write_response(fd, 405, error_body("use POST", "invalid_request_error"));
            return 405;
        }
        std::string response;
        int status = chat_completion(config, manifest, engine, request.body, response);
        rkrobot::write_response(fd, status, response);
        return status;
    }
    rkrobot::write_response(fd, 404, error_body("unknown endpoint", "invalid_request_error"));
    return 404;
}

bool make_socket(const std::string& path, std::string& error) {
    size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash > 0) {
        std::string dir = path.substr(0, slash);
        if (mkdir(dir.c_str(), 0750) != 0 && errno != EEXIST) {
            error = "cannot create " + dir + ": " + std::strerror(errno);
            return false;
        }
    }
    struct stat info {};
    if (lstat(path.c_str(), &info) == 0) {
        if (!S_ISSOCK(info.st_mode)) {
            error = path + " exists and is not a socket";
            return false;
        }
        unlink(path.c_str());
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string config_path = "/etc/rkrobot-llm/config.yaml";
    std::string model_dir;
    bool check_only = false;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--check") {
            check_only = true;
        } else if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
        } else if (arg == "--model-dir" && i + 1 < argc) {
            model_dir = argv[++i];
        } else {
            std::fprintf(stderr, "usage: rkrobot-llm [--check] [--config PATH] [--model-dir PATH]\n");
            return 2;
        }
    }

    rkrobot::Config config;
    std::string error;
    if (!rkrobot::load_config(config_path, config, error)) {
        std::fprintf(stderr, "config error: %s\n", error.c_str());
        return 1;
    }
    if (!model_dir.empty()) {
        config.model_dir = model_dir;
    }

    rkrobot::Manifest manifest;
    if (!rkrobot::verify_model_dir(config.model_dir, model_platform(), manifest, error)) {
        std::fprintf(stderr, "model error: %s\n", error.c_str());
        return 1;
    }

    if (check_only) {
        std::printf("Verified %s (%s, %d cores)\n", manifest.model.c_str(),
                    manifest.platform.c_str(), manifest.npu_cores);
        return 0;
    }
    rkrobot::Engine engine;
    if (!engine.init(config.model_dir + "/model.rkllm", config.context_length, config.max_new_tokens,
                     config.temperature, config.top_p, config.top_k, config.repeat_penalty, config.cpu_cores, error)) {
        std::fprintf(stderr, "engine error: %s\n", error.c_str());
        return 1;
    }

    if (!make_socket(config.socket, error)) {
        std::fprintf(stderr, "socket error: %s\n", error.c_str());
        return 1;
    }

    int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (server < 0) {
        std::fprintf(stderr, "socket() failed: %s\n", std::strerror(errno));
        return 1;
    }
    struct sockaddr_un address {};
    address.sun_family = AF_UNIX;
    if (config.socket.size() >= sizeof(address.sun_path)) {
        std::fprintf(stderr, "socket path is too long\n");
        return 1;
    }
    std::strncpy(address.sun_path, config.socket.c_str(), sizeof(address.sun_path) - 1);
    if (bind(server, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) != 0) {
        std::fprintf(stderr, "bind(%s) failed: %s\n", config.socket.c_str(), std::strerror(errno));
        return 1;
    }
    chmod(config.socket.c_str(), 0660);
    if (listen(server, 8) != 0) {
        std::fprintf(stderr, "listen() failed: %s\n", std::strerror(errno));
        return 1;
    }

    struct sigaction action {};
    action.sa_handler = handle_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGTERM, &action, nullptr);
    sigaction(SIGINT, &action, nullptr);
    std::signal(SIGPIPE, SIG_IGN);

    std::fprintf(stderr, "rkrobot-llm ready: model=%s platform=%s cores=%d socket=%s\n", manifest.model.c_str(),
                 manifest.platform.c_str(), manifest.npu_cores, config.socket.c_str());

    unsigned long long request_sequence = 0;
    while (!g_stop) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server, &read_set);
        struct timeval wait {};
        wait.tv_sec = 1;
        int selected = select(server + 1, &read_set, nullptr, nullptr, &wait);
        if (selected < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (selected == 0) {
            continue;
        }
        int client = accept(server, nullptr, nullptr);
        if (client < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        const auto request_start = std::chrono::steady_clock::now();
        const auto request_id = ++request_sequence;
        std::fprintf(stderr, "request_start pid=%d id=%llu\n", static_cast<int>(getpid()), request_id);
        const int status = serve_connection(client, config, manifest, engine);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - request_start).count();
        std::fprintf(stderr, "request_end pid=%d id=%llu status=%d elapsed_ms=%lld\n",
                     static_cast<int>(getpid()), request_id, status, static_cast<long long>(elapsed));
        close(client);
    }

    close(server);
    unlink(config.socket.c_str());
    engine.shutdown();
    return 0;
}
