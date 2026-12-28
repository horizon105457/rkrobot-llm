#include "engine.hpp"
#include <rkllm.h>
#include <cassert>
#include <cstdio>

// Link the real Engine against a stateful runtime double: no NPU or model needed.
static LLMResultCallback callback;
static bool stale = true;
static int clear_status = 0;
static int runs = 0;
static int handle_storage;
static int init_status = 0;
static int seen_cpu_count = 0;
static uint32_t seen_cpu_mask = 0;

RKLLMParam rkllm_createDefaultParam() {
    RKLLMParam param{};
    param.extend_param.enabled_cpus_num = 4;
    param.extend_param.enabled_cpus_mask = 0xf0;
    return param;
}
int rkllm_init(LLMHandle* handle, RKLLMParam* param, LLMResultCallback cb) {
    seen_cpu_count = param->extend_param.enabled_cpus_num;
    seen_cpu_mask = param->extend_param.enabled_cpus_mask;
    if (init_status) return init_status;
    *handle = &handle_storage;
    callback = cb;
    return 0;
}
int rkllm_destroy(LLMHandle) { return 0; }
int rkllm_clear_kv_cache(LLMHandle, int keep_system, int* start, int* end) {
    assert(keep_system == 0 && start == nullptr && end == nullptr);
    if (!clear_status) stale = false;
    return clear_status;
}
int rkllm_run(LLMHandle, RKLLMInput*, RKLLMInferParam* infer, void* data) {
    assert(infer->keep_history == 0);
    ++runs;
    RKLLMResult result {};
    result.text = stale ? "previous request" : "current request";
    callback(&result, data, RKLLM_RUN_NORMAL);
    callback(&result, data, RKLLM_RUN_FINISH);
    stale = true;
    return 0;
}

int main() {
    rkrobot::Engine engine;
    std::string error, text;
    rkrobot::Usage usage;
    assert(engine.init("unused", 4096, 256, .2f, .9f, 1, 1.f, {}, error));
    assert(seen_cpu_count == 4 && seen_cpu_mask == 0xf0);
    for (int i = 0; i < 2; ++i) {
        assert(engine.generate("request", text, usage, error));
        assert(text == "current request");
    }
    clear_status = -7;
    const int before = runs;
    assert(!engine.generate("must not run", text, usage, error));
    assert(runs == before);
    assert(error.find("-7") != std::string::npos);
    clear_status = 0;
    assert(engine.generate("recovery", text, usage, error));
    assert(text == "current request");
    engine.shutdown();
    assert(engine.init("unused", 4096, 256, .2f, .9f, 1, 1.f, {4, 5}, error));
    assert(seen_cpu_count == 2 && seen_cpu_mask == 0x30);
    engine.shutdown();
    init_status = -8;
    assert(!engine.init("unused", 4096, 256, .2f, .9f, 1, 1.f, {4, 5}, error));
    assert(error.find("-8") != std::string::npos);
    std::puts("engine isolation and clear-error recovery passed");
}
