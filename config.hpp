#ifndef RKROBOT_LLM_CONFIG_HPP
#define RKROBOT_LLM_CONFIG_HPP

#include <cstddef>
#include <string>
#include <vector>

namespace rkrobot {

struct Config {
    std::vector<unsigned> cpu_cores; // Empty keeps the vendor defaults.
    std::string socket = "/run/rkrobot/llm/llm.sock";
    std::string model_dir = "/usr/share/roboforge/models/llm";
    int context_length = 4096;
    int max_new_tokens = 256;
    int request_timeout_s = 120;
    int max_concurrency = 1;
    float temperature = 0.2f;
    float top_p = 0.9f;
    int top_k = 1;
    float repeat_penalty = 1.0f;
    std::size_t max_body_bytes = 16u * 1024u * 1024u;
};

struct Manifest {
    std::string model;
    std::string platform;
    std::string dtype;
    std::string runtime;
    int npu_cores = 0;
};

bool load_config(const std::string& path, Config& config, std::string& error);
bool verify_model_dir(const std::string& dir, const std::string& target,
                      Manifest& manifest, std::string& error);

}  // namespace rkrobot

#endif
