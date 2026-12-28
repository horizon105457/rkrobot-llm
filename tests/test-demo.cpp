// Offline fixture: HTTP over a temporary Unix socket, no model or NPU.
#include "http.hpp"
#include "json.hpp"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <unistd.h>
#include <poll.h>
#include <thread>
#include <chrono>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <vector>
#include <cstdio>
int demo_main(int, char**);

int main() {
    char pattern[] = "/tmp/llm-demo-test-XXXXXX";
    const char* directory = mkdtemp(pattern);
    if (!directory) return 1;
    std::filesystem::path root(directory);
    const std::string path = (root / "api.sock").string();
    const std::string config = (root / "custom.yml").string();
    const std::string record = (root / "result.jsonl").string();
    std::ofstream(config) << "socket: " << path << "\ntemperature: 0.7\n";
    int server = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address{}; address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) || listen(server, 4)) return 1;
    std::vector<rkrobot::Request> requests;
    bool server_ok = true;
    auto call = [&](std::vector<std::string> arguments) {
        arguments.insert(arguments.begin(), {"rkrobot-llm-demo", "--config", config});
        std::vector<char*> argv;
        for (auto& value : arguments) argv.push_back(value.data());
        return demo_main(static_cast<int>(argv.size()), argv.data());
    };
    auto serve = [&](std::vector<std::pair<int, std::string>> replies, int delay_ms = 0) {
        return std::thread([&, replies, delay_ms] {
            for (const auto& reply : replies) {
                pollfd pending{server, POLLIN, 0};
                if (poll(&pending, 1, 3000) <= 0) { server_ok = false; return; }
                int fd = accept(server, nullptr, nullptr);
                timeval timeout{3, 0}; setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
                rkrobot::Request request; std::string error;
                if (!rkrobot::read_request(fd, 65536, request, error)) server_ok = false;
                requests.push_back(request);
                std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
                rkrobot::write_response(fd, reply.first, reply.second);
                close(fd);
            }
        });
    };
    bool ok = true;
    auto status = serve({{200, "{\"ready\":true}"}, {200, "{\"data\":[{\"id\":\"fixture\"}]}"}});
    ok = call({"--record", record, "status"}) == 0 && ok;
    status.join();
    struct stat info{};
    ok = stat(record.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600 && ok;
    const std::string answer = "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"PRIVATE_ANSWER\"}}]}";
    auto chat = serve({{200, answer}, {200, answer}});
    // Feed two lines and exit to the interactive client; history stays in memory.
    int input[2]; pipe(input);
    const char* lines = "PRIVATE_QUESTION\nsecond\n:quit\n";
    write(input[1], lines, std::strlen(lines)); close(input[1]);
    int saved = dup(STDIN_FILENO); dup2(input[0], STDIN_FILENO); close(input[0]);
    const std::string history_record = (root / "history.jsonl").string();
    ok = call({"--record", history_record, "interactive"}) == 0 && ok;
    dup2(saved, STDIN_FILENO); close(saved);
    chat.join();
    if (requests.size() == 4) {
        rkrobot::json::Value body; std::string error;
        ok = rkrobot::json::parse(requests[3].body, body, error) && ok;
        auto messages = body.find("messages");
        ok = messages && messages->is_array() && messages->array.size() == 3 && ok;
        if (messages && messages->array.size() == 3) {
            auto content = messages->array[1].find("content");
            ok = content && content->string == "PRIVATE_ANSWER" && ok;
        }
    } else ok = false;
    std::ifstream in(history_record); std::string log((std::istreambuf_iterator<char>(in)), {});
    ok = log.find("PRIVATE_") == std::string::npos && ok;
    auto failure = serve({{400, "{\"error\":{\"message\":\"fixture\"}}"}});
    ok = call({"chat", "hello"}) != 0 && ok; failure.join();
    auto invalid = serve({{200, "not-json"}});
    ok = call({"chat", "hello"}) != 0 && ok; invalid.join();
    auto delayed = serve({{200, answer}}, 1200);
    ok = call({"--timeout", "1", "chat", "hello"}) != 0 && ok; delayed.join();
    ok = call({"--record", record, "status"}) != 0 && ok;
    std::ofstream(config) << "temperature: nan\n";
    ok = call({"status"}) != 0 && ok;
    close(server); std::filesystem::remove_all(root);
    if (!ok || !server_ok) { std::fprintf(stderr, "demo offline contract failed\n"); return 1; }
    std::puts("demo offline contract ok (synthetic server, no NPU)");
    return 0;
}
