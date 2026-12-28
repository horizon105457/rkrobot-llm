#ifndef RKROBOT_LLM_ENGINE_HPP
#define RKROBOT_LLM_ENGINE_HPP

#include <mutex>
#include <string>
#include <vector>

namespace rkrobot {

struct Usage {
    int prompt_tokens = 0;
    int completion_tokens = 0;
};

class Engine {
public:
    Engine() = default;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    bool init(const std::string& model_path, int context_length, int max_new_tokens, float temperature, float top_p,
              int top_k, float repeat_penalty, const std::vector<unsigned>& cpu_cores, std::string& error);
    void shutdown();
    bool ready() const { return handle_ != nullptr; }

    // Runs one synchronous generation. The engine accepts one caller at a time;
    // the service invokes it from its single connection worker.
    bool generate(const std::string& prompt, std::string& text,
                  Usage& usage, std::string& error);

private:
    void* handle_ = nullptr;
    std::string model_path_;
    std::mutex mutex_;
};

}  // namespace rkrobot

#endif
