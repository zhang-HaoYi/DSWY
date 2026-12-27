#include "communication/whisper/detail/whisper_config.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include "debug/env.hpp"
#include <cstdlib>

namespace whisper::detail {

namespace {

/// Whisper 运行时覆盖键：规范名 DSWY_WHISPER_RUNTIME_PATH（env_on 自动回退 MYLIB_ 同名键），
/// 无前缀历史键 WHISPER_RUNTIME_PATH 作为显式兼容回退保留
constexpr const char* kWhisperRuntimePathEnvVar = "DSWY_WHISPER_RUNTIME_PATH";
constexpr const char* kWhisperRuntimePathLegacyEnvVar = "WHISPER_RUNTIME_PATH";

/// 读取运行时路径覆盖值（未设置返回空串）
std::string read_runtime_path_env() {
    std::string value;
    if (dswy::debug::env_on(kWhisperRuntimePathEnvVar, value)) {
        return value;
    }
    const char* legacy = std::getenv(kWhisperRuntimePathLegacyEnvVar);
    return (legacy == nullptr) ? std::string() : std::string(legacy);
}

} // namespace

std::string whisper_config::s_exe_dir_cache;

std::string whisper_config::exe_dir() {
    if (s_exe_dir_cache.empty()) {
        auto path = file::get_executable_path();
        s_exe_dir_cache = path.parent_path().string();
    }
    return s_exe_dir_cache;
}

std::string whisper_config::worker_path() {
    return resolve_worker();
}

std::string whisper_config::models_dir() {
    return exe_dir() + "/res/models/whisper";
}

std::string whisper_config::temp_dir() {
    return exe_dir() + "/res/tmp";
}

std::string whisper_config::resolve_worker() {
    std::string local_path = exe_dir() + "/res/bin/whisper-runtime/whisper_worker.exe";
    if (file::sf::exists(local_path)) {
        print(MES::_log, "whisper: worker path resolved to {}", local_path);
        return local_path;
    }

    auto search_result = file::where("whisper_worker.exe", exe_dir() + "/res", file::where_options("whisper_worker.exe"));
    if (search_result.ok() && !search_result.value().empty()) {
        auto found = search_result.value()[0].string();
        print(MES::_log, "whisper: worker path resolved to {}", found);
        return found;
    }

    const std::string env = read_runtime_path_env();
    if (!env.empty() && env.find("whisper_worker") != std::string::npos) {
        print(MES::_log, "whisper: worker path resolved to {}", env);
        return env;
    }

    print(MES::_log, "whisper: worker not found");
    return "";
}

std::string whisper_config::resolve_model(const std::string& name) {
    std::string path = models_dir() + "/" + name + ".pt";
    if (file::sf::exists(path)) {
        return path;
    }
    return "";
}

bool whisper_config::is_available() {
    return !resolve_worker().empty();
}

std::string whisper_config::version() {
    return "1.0.0";
}

} // namespace whisper::detail
