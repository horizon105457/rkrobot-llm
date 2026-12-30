#include "config.hpp"

#include "json.hpp"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <array>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <memory>
#include <openssl/evp.h>
#include <sstream>
#include <sys/stat.h>

namespace rkrobot {
namespace {

std::string trim(const std::string& text) {
    size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return {};
    }
    size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

bool read_file(const std::string& path, std::string& out, std::string& error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        error = "cannot open " + path;
        return false;
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    out = buffer.str();
    return true;
}

bool verify_sha256(const std::string& path, const std::string& expected, std::string& error) {
    if (expected.size() != 64 || expected.find_first_not_of("0123456789abcdef") != std::string::npos) {
        error = "invalid artifact sha256: " + path;
        return false;
    }
    std::ifstream stream(path, std::ios::binary);
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    if (!stream || !context || EVP_DigestInit_ex(context.get(), EVP_sha256(), nullptr) != 1) {
        error = "cannot initialise artifact digest: " + path;
        return false;
    }
    std::array<char, 65536> buffer;
    while (stream.read(buffer.data(), buffer.size()) || stream.gcount() > 0) {
        if (EVP_DigestUpdate(context.get(), buffer.data(), static_cast<size_t>(stream.gcount())) != 1) {
            error = "cannot hash artifact: " + path;
            return false;
        }
    }
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int length = 0;
    if (stream.bad() || !stream.eof() || EVP_DigestFinal_ex(context.get(), digest, &length) != 1) {
        error = "cannot finish artifact digest: " + path;
        return false;
    }
    std::ostringstream actual;
    actual << std::hex << std::setfill('0');
    for (unsigned int i = 0; i < length; ++i) actual << std::setw(2) << static_cast<unsigned int>(digest[i]);
    if (actual.str() != expected) {
        error = "model artifact sha256 mismatch: " + path;
        return false;
    }
    return true;
}

bool parse_int(const std::string& text, long& out) {
    errno = 0;
    char* end = nullptr;
    long value = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || !end || *end != '\0') {
        return false;
    }
    out = value;
    return true;
}

bool parse_float(const std::string& text, float& out) {
    errno = 0;
    char* end = nullptr;
    float value = std::strtof(text.c_str(), &end);
    if (errno != 0 || end == text.c_str() || !end || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    out = value;
    return true;
}

}  // namespace

bool load_config(const std::string& path, Config& config, std::string& error) {
    std::ifstream stream(path);
    if (!stream) {
        error = "cannot open config " + path;
        return false;
    }
    std::string line;
    int line_number = 0;
    while (std::getline(stream, line)) {
        ++line_number;
        size_t comment = line.find('#');
        if (comment != std::string::npos) {
            line = line.substr(0, comment);
        }
        line = trim(line);
        if (line.empty()) {
            continue;
        }
        size_t colon = line.find(':');
        if (colon == std::string::npos) {
            error = "config line " + std::to_string(line_number) + " has no ':'";
            return false;
        }
        std::string key = trim(line.substr(0, colon));
        std::string value = trim(line.substr(colon + 1));
        long integer = 0;
        if (key == "cpu_cores") {
            json::Value cores;
            if (!json::parse(value, cores, error) || !cores.is_array() ||
                cores.array.empty() || cores.array.size() > 8) {
                error = "cpu_cores must be an inline list of 1-8 distinct CPU indices";
                return false;
            }
            std::vector<unsigned> selected;
            uint32_t mask = 0;
            for (const auto& core : cores.array) {
                if (!core.is_number() || !core.is_integer || core.integer < 0 || core.integer > 31 ||
                    (mask & (uint32_t{1} << core.integer))) {
                    error = "cpu_cores requires distinct integer indices in 0-31";
                    return false;
                }
                mask |= uint32_t{1} << core.integer;
                selected.push_back(static_cast<unsigned>(core.integer));
            }
            config.cpu_cores = std::move(selected);
        } else if (key == "socket") {
            config.socket = value;
        } else if (key == "model_dir") {
            config.model_dir = value;
        } else if (key == "context_length") {
            if (!parse_int(value, integer) || integer < 128 || integer > 65536) {
                error = "context_length out of range";
                return false;
            }
            config.context_length = static_cast<int>(integer);
        } else if (key == "max_new_tokens") {
            if (!parse_int(value, integer) || integer < 1 || integer > 4096) {
                error = "max_new_tokens out of range";
                return false;
            }
            config.max_new_tokens = static_cast<int>(integer);
        } else if (key == "max_concurrency") {
            if (!parse_int(value, integer) || integer != 1) {
                error = "max_concurrency must be 1 in this build";
                return false;
            }
            config.max_concurrency = static_cast<int>(integer);
        } else if (key == "request_timeout_s") {
            if (!parse_int(value, integer) || integer < 1 || integer > 3600) {
                error = "request_timeout_s out of range";
                return false;
            }
            config.request_timeout_s = static_cast<int>(integer);
        } else if (key == "top_k") {
            if (!parse_int(value, integer) || integer < 1 || integer > INT32_MAX) {
                error = "top_k must be a positive int32";
                return false;
            }
            config.top_k = static_cast<int>(integer);
        } else if (key == "repeat_penalty") {
            if (!parse_float(value, config.repeat_penalty) || config.repeat_penalty <= 0.0f) {
                error = "repeat_penalty must be finite and positive";
                return false;
            }
        } else if (key == "temperature") {
            if (!parse_float(value, config.temperature) || config.temperature < 0.0f || config.temperature > 2.0f) {
                error = "temperature out of range";
                return false;
            }
        } else if (key == "top_p") {
            if (!parse_float(value, config.top_p) || config.top_p <= 0.0f || config.top_p > 1.0f) {
                error = "top_p out of range";
                return false;
            }
        } else {
            error = "unknown config key: " + key;
            return false;
        }
    }
    if (config.max_new_tokens >= config.context_length || config.model_dir.empty() ||
        config.model_dir.front() != '/') {
        error = "require absolute model_dir and max_new_tokens < context_length";
        return false;
    }
    if (config.socket.empty() || config.socket.front() != '/') {
        error = "socket must be an absolute path";
        return false;
    }
    return true;
}

bool verify_model_dir(const std::string& dir, const std::string& target,
                      Manifest& manifest, std::string& error) {
    std::string text;
    if (!read_file(dir + "/manifest.json", text, error)) {
        return false;
    }
    json::Value root;
    std::string parse_error;
    if (!json::parse(text, root, parse_error)) {
        error = "manifest is not valid JSON: " + parse_error;
        return false;
    }
    const json::Value* model = root.find("model");
    const json::Value* platform = root.find("platform");
    const json::Value* cores = root.find("npu_cores");
    if (!model || !model->is_string() || !platform || !platform->is_string() || !cores || !cores->is_number()) {
        error = "manifest is missing model/platform/npu_cores";
        return false;
    }
    const int limit = target == "rk3576" ? 2 : target == "rk3588" ? 3 : 0;
    if (model->string.empty() || platform->string != target || !cores->is_integer ||
        cores->integer < 1 || cores->integer > limit) {
        error = "unsupported platform or NPU core count for this device";
        return false;
    }
    manifest = {};
    manifest.model = model->string;
    manifest.platform = platform->string;
    manifest.npu_cores = static_cast<int>(cores->integer);
    if (const json::Value* dtype = root.find("dtype")) {
        manifest.dtype = dtype->is_string() ? dtype->string : "";
    }
    if (const json::Value* runtime = root.find("runtime")) {
        manifest.runtime = runtime->is_string() ? runtime->string : "";
    }

    if (manifest.runtime != "1.2.3" || manifest.dtype.empty()) {
        error = "expected a declared dtype and RKLLM runtime 1.2.3";
        return false;
    }
    const json::Value* artifacts = root.find("artifacts");
    if (!artifacts || !artifacts->is_object() || !artifacts->find("model.rkllm")) {
        error = "manifest is missing artifacts";
        return false;
    }
    for (const auto& entry : artifacts->object) {
        if (entry.first != "model.rkllm") {
            error = "unknown model artifact: " + entry.first;
            return false;
        }
        const json::Value* bytes = entry.second.find("bytes");
        const json::Value* hash = entry.second.find("sha256");
        if (!bytes || !bytes->is_number() || !bytes->is_integer || bytes->integer <= 0 ||
            !hash || !hash->is_string()) {
            error = "manifest artifact has no size: " + entry.first;
            return false;
        }
        std::string path = dir + "/" + entry.first;
        struct stat info {};
        if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode)) {
            error = "missing model artifact " + entry.first;
            return false;
        }
        if (static_cast<long long>(info.st_size) != bytes->integer) {
            error = "model artifact size mismatch: " + entry.first;
            return false;
        }
        if (!verify_sha256(path, hash->string, error)) return false;
    }
    return true;
}

}  // namespace rkrobot
