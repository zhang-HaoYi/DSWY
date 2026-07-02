#include "communication/whisper/detail/whisper_config.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include <cstdlib>

namespace whisper::detail {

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

    const char* env = std::getenv("WHISPER_RUNTIME_PATH");
    if (env && std::string(env).find("whisper_worker") != std::string::npos) {
        print(MES::_log, "whisper: worker path resolved to {}", env);
        return std::string(env);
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
