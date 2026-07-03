#include "communication/whisper/detail/whisper_worker.hpp"
#include "message/print.hpp"
#include <cstdio>
#include <array>
#include <thread>
#include <chrono>

namespace whisper::detail {

worker_result whisper_worker::exec(
    const std::string& worker_path,
    const std::vector<std::string>& args,
    int timeout_sec,
    OutputCallback output_cb) {

    std::string command = "\"" + worker_path + "\"";
    for (const auto& arg : args) {
        command += " \"" + arg + "\"";
    }

    print(MES::_log, "whisper: executing: {}", command);
    return exec_command(command, timeout_sec, output_cb);
}

worker_result whisper_worker::exec_command(
    const std::string& command,
    int timeout_sec,
    OutputCallback output_cb) {

    worker_result result;

#if defined(_WIN32) || defined(_WIN64)
    FILE* pipe = _popen(command.c_str(), "r");
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif

    if (!pipe) {
        result.success = false;
        result.error = "popen() failed";
        print(MES::_err, "whisper: popen() failed");
        return result;
    }

    std::array<char, 4096> buffer;
    std::string output;

    auto start_time = std::chrono::steady_clock::now();

    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output += buffer.data();
        if (output_cb) {
            output_cb(std::string(buffer.data()));
        }

        auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now() - start_time).count();
        if (elapsed > timeout_sec) {
            print(MES::_war, "whisper: timeout after {}s", timeout_sec);
#if defined(_WIN32) || defined(_WIN64)
            _pclose(pipe);
#else
            pclose(pipe);
#endif
            result.success = false;
            result.error = "timeout after " + std::to_string(timeout_sec) + "s";
            return result;
        }
    }

#if defined(_WIN32) || defined(_WIN64)
    result.exit_code = _pclose(pipe);
#else
    result.exit_code = pclose(pipe);
#endif

    result.output = output;
    result.success = (result.exit_code == 0);

    if (!result.success) {
        result.error = "process exited with code " + std::to_string(result.exit_code);
    }

    return result;
}

} // namespace whisper::detail
