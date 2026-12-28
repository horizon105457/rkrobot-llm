#include "config.hpp"
#include "json.hpp"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using Value = rkrobot::json::Value;
using rkrobot::json::quote;
struct Descriptor {
    int fd;
    ~Descriptor() { if (fd >= 0) close(fd); }
};
struct Result { int status; Value body; };
struct CloseFile { void operator()(FILE* file) const { std::fclose(file); } };

void wait_io(int fd, short events, Clock::time_point deadline) {
    while (true) {
        auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (left <= 0) throw std::runtime_error("client timeout; server inference is not cancelled");
        pollfd item{fd, events, 0};
        int result = poll(&item, 1, static_cast<int>(left));
        if (result > 0) return;
        if (result < 0 && errno == EINTR) continue;
        if (result == 0) throw std::runtime_error("client timeout; server inference is not cancelled");
        throw std::runtime_error("socket poll failed");
    }
}
void record(FILE* file, const std::string& line) {
    if (file && (std::fprintf(file, "%s\n", line.c_str()) < 0 || std::fflush(file) != 0))
        throw std::runtime_error("cannot write result record");
}
Result exchange(const std::string& socket_path, int timeout, const std::string& path,
                const std::string& body, FILE* output) {
    const auto start = Clock::now();
    int status = 0;
    try {
        if (socket_path.size() >= sizeof(sockaddr_un::sun_path)) throw std::runtime_error("socket path too long");
        Descriptor connection{socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0)};
        if (connection.fd < 0) throw std::runtime_error("cannot create socket");
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        std::strncpy(address.sun_path, socket_path.c_str(), sizeof(address.sun_path) - 1);
        const auto deadline = start + std::chrono::seconds(timeout);
        if (connect(connection.fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
            if (errno != EINPROGRESS) throw std::runtime_error("connect failed: " + std::string(std::strerror(errno)));
            wait_io(connection.fd, POLLOUT, deadline);
            int error = 0; socklen_t size = sizeof(error);
            if (getsockopt(connection.fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0 || error)
                throw std::runtime_error("connect failed");
        }
        std::string request = (body.empty() ? "GET " : "POST ") + path + " HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        size_t sent = 0;
        while (sent < request.size()) {
            wait_io(connection.fd, POLLOUT, deadline);
            ssize_t count = send(connection.fd, request.data() + sent, request.size() - sent, MSG_NOSIGNAL);
            if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (count <= 0) throw std::runtime_error("request send failed");
            sent += static_cast<size_t>(count);
        }
        std::string response;
        char buffer[8192];
        while (true) {
            wait_io(connection.fd, POLLIN, deadline);
            ssize_t count = recv(connection.fd, buffer, sizeof(buffer), 0);
            if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
            if (count < 0) throw std::runtime_error("response read failed");
            if (!count) break;
            response.append(buffer, static_cast<size_t>(count));
            if (response.size() > 17u * 1024u * 1024u) throw std::runtime_error("response too large");
        }
        const auto split = response.find("\r\n\r\n");
        std::istringstream header(response.substr(0, split));
        std::string protocol;
        if (split == std::string::npos || !(header >> protocol >> status) || protocol != "HTTP/1.1")
            throw std::runtime_error("invalid HTTP response");
        // The existing service always sends Content-Length and closes after one response.
        const auto field = response.find("\r\nContent-Length: ");
        if (field == std::string::npos || field > split) throw std::runtime_error("missing response length");
        size_t used = 0;
        const auto length = std::stoull(response.substr(field + 18), &used);
        if (response.substr(field + 18 + used, 2) != "\r\n" || length != response.size() - split - 4)
            throw std::runtime_error("truncated or invalid response length");
        Value parsed; std::string error;
        if (!rkrobot::json::parse(response.substr(split + 4), parsed, error)) throw std::runtime_error("invalid response JSON");
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
        record(output, "{\"event\":\"http\",\"path\":" + quote(path) + ",\"status\":" + std::to_string(status) + ",\"elapsed_ms\":" + std::to_string(elapsed) + "}");
        std::fprintf(stderr, "HTTP %d elapsed_ms=%lld\n", status, static_cast<long long>(elapsed));
        return {status, parsed};
    } catch (...) {
        record(output, "{\"event\":\"transport_error\",\"path\":" + quote(path) + ",\"status\":" + std::to_string(status) + "}");
        throw;
    }
}
Value message(const std::string& role, const std::string& content) {
    Value value; value.type = Value::Type::Object;
    value.object["role"].type = Value::Type::String; value.object["role"].string = role;
    value.object["content"].type = Value::Type::String; value.object["content"].string = content;
    return value;
}
void chat(const std::string& prompt, std::vector<Value>& history, const std::string& socket,
          int timeout, FILE* output) {
    if (prompt.empty() || history.size() + 1 > 32) throw std::runtime_error("empty input or history full; use :reset");
    Value request; request.type = Value::Type::Object;
    auto& messages = request.object["messages"]; messages.type = Value::Type::Array;
    messages.array = history; messages.array.push_back(message("user", prompt));
    request.object["stream"].type = Value::Type::Bool; request.object["stream"].boolean = false;
    const auto result = exchange(socket, timeout, "/v1/chat/completions", rkrobot::json::dump(request), output);
    if (result.status != 200) { std::cerr << rkrobot::json::dump(result.body) << '\n'; throw std::runtime_error("chat rejected"); }
    auto choices = result.body.find("choices");
    auto first = choices ? choices->at(0) : nullptr;
    auto reply = first ? first->find("message") : nullptr;
    auto content = reply ? reply->find("content") : nullptr;
    if (!content || !content->is_string() || content->string.empty()) throw std::runtime_error("missing assistant text");
    std::cout << content->string << std::endl;
    history = messages.array; history.push_back(message("assistant", content->string));
}
}

int demo_main(int argc, char** argv) {
    try {
        std::string config_path = "/etc/rkrobot-llm/config.yaml", socket_override, record_path;
        int timeout = 180, index = 1;
        for (; index < argc && std::string(argv[index]).rfind("--", 0) == 0; ++index) {
            const std::string key = argv[index];
            if (key == "--help") {
                std::cout << "rkrobot-llm-demo [--config FILE] [--socket PATH] [--timeout SECONDS] [--record NEW.jsonl] status|chat TEXT|interactive\n"
                             "interactive: :reset clears local history; :quit exits. No tools, streaming or server cancellation.\n";
                return 0;
            }
            if (key == "--version") { std::cout << "rkrobot-llm-demo protocol-v1\n"; return 0; }
            if (++index >= argc) throw std::runtime_error("missing option value");
            if (key == "--config") config_path = argv[index];
            else if (key == "--socket") socket_override = argv[index];
            else if (key == "--record") record_path = argv[index];
            else if (key == "--timeout") {
                size_t used = 0; std::string value = argv[index]; timeout = std::stoi(value, &used);
                if (used != value.size() || timeout < 1 || timeout > 3600) throw std::runtime_error("timeout must be 1-3600 seconds");
            } else throw std::runtime_error("unknown option");
        }
        if (index >= argc) throw std::runtime_error("choose status, chat TEXT or interactive; see --help");
        const std::string command = argv[index++];
        if ((command == "chat" && index + 1 != argc) || (command != "chat" && index != argc) ||
            (command != "chat" && command != "status" && command != "interactive")) throw std::runtime_error("invalid command arguments");
        rkrobot::Config config; std::string error;
        if (!rkrobot::load_config(config_path, config, error)) throw std::runtime_error("config: " + error);
        if (!socket_override.empty()) config.socket = socket_override;
        std::unique_ptr<FILE, CloseFile> output;
        if (!record_path.empty()) {
            int fd = open(record_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd < 0) throw std::runtime_error("cannot create new result file (existing files are not overwritten)");
            output.reset(fdopen(fd, "w"));
            if (!output) { close(fd); throw std::runtime_error("cannot open result stream"); }
        }
        utsname system{}; uname(&system);
        record(output.get(), "{\"event\":\"session\",\"client\":\"protocol-v1\",\"kernel\":" + quote(system.release) + ",\"config\":" + quote(config_path) + ",\"socket\":" + quote(config.socket) + "}");
        if (command == "status") {
            auto health = exchange(config.socket, timeout, "/health", "", output.get());
            std::cout << rkrobot::json::dump(health.body) << '\n';
            auto ready = health.body.find("ready");
            if (health.status != 200 || !ready || ready->type != Value::Type::Bool || !ready->boolean) throw std::runtime_error("service is not ready");
            auto models = exchange(config.socket, timeout, "/v1/models", "", output.get());
            std::cout << rkrobot::json::dump(models.body) << '\n';
            auto data = models.body.find("data");
            if (models.status != 200 || !data || !data->is_array() || data->array.empty()) throw std::runtime_error("no model listed");
            auto id = data->array[0].find("id");
            if (!id || !id->is_string() || id->string.empty()) throw std::runtime_error("invalid model identity");
            record(output.get(), "{\"event\":\"model\",\"id\":" + quote(id->string) + "}");
        } else {
            std::vector<Value> history;
            if (command == "chat") chat(argv[index], history, config.socket, timeout, output.get());
            else {
                std::string line;
                while (std::getline(std::cin, line)) {
                    if (line == ":quit") break;
                    if (line == ":reset") { history.clear(); continue; }
                    if (!line.empty()) chat(line, history, config.socket, timeout, output.get());
                }
            }
        }
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "demo error: %s\n", error.what());
        return 1;
    }
}
