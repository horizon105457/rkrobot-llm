#include "engine.hpp"

#include <rkllm.h>
#include <chrono>
#include <cstdio>

namespace rkrobot {
namespace {

struct RunState {
    std::string text;
    int tokens = 0;
    bool finished = false;
    bool failed = false;
};

int result_callback(RKLLMResult* result, void* userdata, LLMCallState state) {
    auto* run = static_cast<RunState*>(userdata);
    switch (state) {
        case RKLLM_RUN_NORMAL:
            if (result != nullptr && result->text != nullptr) {
                run->text += result->text;
                ++run->tokens;
            }
            break;
        case RKLLM_RUN_FINISH:
            run->finished = true;
            break;
        case RKLLM_RUN_ERROR:
            run->failed = true;
            break;
        default:
            break;
    }
    return 0;
}

}  // namespace

Engine::~Engine() {
    shutdown();
}

bool Engine::init(const std::string& model_path, int context_length, int max_new_tokens, float temperature, float top_p,
                  int top_k, float repeat_penalty, const std::vector<unsigned>& cpu_cores, std::string& error) {
    if (handle_ != nullptr) {
        error = "engine already initialised";
        return false;
    }
    model_path_ = model_path;
    RKLLMParam param = rkllm_createDefaultParam();
    param.model_path = model_path_.c_str();
    param.max_context_len = context_length;
    param.max_new_tokens = max_new_tokens;
    param.top_k = top_k;
    param.top_p = top_p;
    param.temperature = temperature;
    param.repeat_penalty = repeat_penalty;
    param.skip_special_token = true;
    param.is_async = false;
    param.extend_param.base_domain_id = 1;
    if (!cpu_cores.empty()) {
        param.extend_param.enabled_cpus_num = static_cast<int8_t>(cpu_cores.size());
        param.extend_param.enabled_cpus_mask = 0;
        for (unsigned core : cpu_cores) param.extend_param.enabled_cpus_mask |= uint32_t{1} << core;
    }

    LLMHandle handle = nullptr;
    int status = rkllm_init(&handle, &param, result_callback);
    if (status != 0 || handle == nullptr) {
        error = "rkllm_init failed with status " + std::to_string(status);
        return false;
    }
    handle_ = handle;
    return true;
}

void Engine::shutdown() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle_ != nullptr) {
        rkllm_destroy(handle_);
        handle_ = nullptr;
    }
}

bool Engine::generate(const std::string& prompt, std::string& text,
                      Usage& usage, std::string& error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (handle_ == nullptr) {
        error = "engine is not ready";
        return false;
    }
    // Each request supplies its complete history. Runtime 1.2.3 can reuse KV
    // state despite keep_history=0; discard it before accepting this prompt.
    const int clear_status = rkllm_clear_kv_cache(handle_, 0, nullptr, nullptr);
    if (clear_status != 0) {
        error = "rkllm_clear_kv_cache failed with status " + std::to_string(clear_status);
        std::fprintf(stderr, "inference_clear_failed rc=%d\n", clear_status);
        return false;
    }
    RunState run;
    RKLLMInput input {};
    input.role = "user";
    input.enable_thinking = false;
    input.input_type = RKLLM_INPUT_PROMPT;
    input.prompt_input = prompt.c_str();

    RKLLMInferParam infer {};
    infer.mode = RKLLM_INFER_GENERATE;
    infer.keep_history = 0;

    const auto start = std::chrono::steady_clock::now();
    std::fprintf(stderr, "inference_start\n");
    int status = rkllm_run(handle_, &input, &infer, &run);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "inference_end rc=%d elapsed_ms=%lld finished=%d failed=%d\n",
                 status, static_cast<long long>(elapsed), run.finished, run.failed);
    if (status != 0) {
        error = "rkllm_run failed with status " + std::to_string(status);
        return false;
    }
    if (run.failed) {
        error = "rkllm reported an inference error";
        return false;
    }
    if (!run.finished) {
        error = "inference ended without a finish state";
        return false;
    }
    usage.completion_tokens = run.tokens;
    text = run.text;
    return true;
}

}  // namespace rkrobot
