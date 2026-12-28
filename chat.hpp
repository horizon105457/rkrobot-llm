#ifndef RKROBOT_LLM_CHAT_HPP
#define RKROBOT_LLM_CHAT_HPP

#include "json.hpp"
#include "config.hpp"

#include <string>

namespace rkrobot {

// Renders the OpenAI-style messages array into the Qwen3 chat template.
// Text-only for this build: image parts are rejected explicitly instead of
// being silently dropped.
bool build_prompt(const json::Value& messages, std::string& prompt, std::string& error);
// RKLLM 1.2.3 fixes these at model initialisation. Never accept and ignore
// an override that the loaded engine cannot apply.
bool validate_generation_options(const json::Value& request, const Config& config, std::string& error);

}  // namespace rkrobot

#endif
