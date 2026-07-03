#include "communication/whisper/whisper_wrapper.hpp"
#include "communication/whisper/detail/whisper_config.hpp"
#include "communication/whisper/detail/whisper_worker.hpp"
#include "file/path.hpp"
#include "message/print.hpp"
#include "thread/pool.hpp"
#include <sstream>
#include <random>
#include <chrono>
#include <fstream>

namespace whisper {

struct whisper_wrapper::impl {};

whisper_wrapper::whisper_wrapper() : pimpl_(std::make_unique<impl>()) {}
whisper_wrapper::~whisper_wrapper() = default;

whisper_result whisper_wrapper::transcribe(
    const std::string& audio_path,
    const whisper_options& opts) {

    whisper_result result;
    print(MES::_log, "whisper: transcribe start, audio={}, model={}", audio_path, opts.model);

    std::string worker = detail::whisper_config::resolve_worker();
    if (worker.empty()) {
        print(MES::_err, "whisper: runtime not found");
        result.error_msg = "whisper runtime not found";
        return result;
    }

    std::string out_dir = detail::whisper_config::temp_dir();
    if (auto r = file::mkdir(file::sf::path(out_dir), true); !r.ok()) {
        print(MES::_err, "whisper: failed to create temp dir {}: {}", out_dir, r.error_string());
    }

    auto now = std::chrono::system_clock::now();
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();
    std::mt19937 gen(static_cast<unsigned>(ms));
    std::uniform_int_distribution<> dis(1000, 9999);
    std::string sub_dir = "whisper_" + std::to_string(ms) + "_" + std::to_string(dis(gen));
    std::string full_out_dir = out_dir + "/" + sub_dir;
    if (auto r = file::mkdir(file::sf::path(full_out_dir), true); !r.ok()) {
        print(MES::_err, "whisper: failed to create output dir {}: {}", full_out_dir, r.error_string());
        result.error_msg = "failed to create output dir: " + r.error_string();
        return result;
    }
    print(MES::_log, "whisper: created temp dir {}", full_out_dir);

    std::vector<std::string> args;
    args.push_back(audio_path);
    args.push_back("--model");
    args.push_back(opts.model);
    args.push_back("--task");
    args.push_back(opts.task);
    if (!opts.language.empty()) {
        args.push_back("--language");
        args.push_back(opts.language);
    }
    args.push_back("--output_format");
    args.push_back(opts.output_format);
    args.push_back("--output_dir");
    args.push_back(full_out_dir);
    args.push_back("--verbose");
    args.push_back(opts.verbose ? "True" : "False");
    if (opts.temperature > 0.0f) {
        args.push_back("--temperature");
        args.push_back(std::to_string(opts.temperature));
    }

    auto start_time = std::chrono::steady_clock::now();
    auto worker_result = detail::whisper_worker::exec(worker, args, 300);
    auto end_time = std::chrono::steady_clock::now();
    result.processing_time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        end_time - start_time).count();

    if (!worker_result.success) {
        print(MES::_err, "whisper: exec failed: {}", worker_result.error);
        result.error_msg = worker_result.error;
        return result;
    }

    print(MES::_inf, "whisper: transcribe done in {}ms", static_cast<int64_t>(result.processing_time_ms));

    file::dir_entry json_entry;
    bool found_json = false;
    auto entries = file::dir(file::sf::path(full_out_dir));
    uintmax_t max_size = 0;
    for (const auto& e : entries) {
        if (!e.is_directory && e.path.extension() == ".json") {
            if (e.size > max_size) {
                max_size = e.size;
                json_entry = e;
                found_json = true;
            }
        }
    }

    if (!found_json) {
        print(MES::_err, "whisper: no output JSON found in {}", full_out_dir);
        result.error_msg = "no output JSON found";
        return result;
    }

    print(MES::_log, "whisper: parsing output: {}", json_entry.path.string());

    std::ifstream ifs(json_entry.path);
    std::string json_content((std::istreambuf_iterator<char>(ifs)),
                             std::istreambuf_iterator<char>());
    result.raw_json = json_content;
    result.output_path = json_entry.path.string();

    std::string::size_type text_pos = json_content.find("\"text\"");
    if (text_pos != std::string::npos) {
        auto colon_pos = json_content.find(':', text_pos);
        auto start_quote = json_content.find('"', colon_pos + 1);
        auto end_quote = json_content.find('"', start_quote + 1);
        if (start_quote != std::string::npos && end_quote != std::string::npos) {
            result.full_text = json_content.substr(start_quote + 1, end_quote - start_quote - 1);
        }
    }

    std::string::size_type lang_pos = json_content.find("\"language\"");
    if (lang_pos != std::string::npos) {
        auto colon_pos = json_content.find(':', lang_pos);
        auto start_quote = json_content.find('"', colon_pos + 1);
        auto end_quote = json_content.find('"', start_quote + 1);
        if (start_quote != std::string::npos && end_quote != std::string::npos) {
            result.language = json_content.substr(start_quote + 1, end_quote - start_quote - 1);
        }
    }

    result.success = true;
    print(MES::_log, "whisper: returning result, segments={}", result.segments.size());

    return result;
}

thread::task_token<whisper_result> whisper_wrapper::transcribe_async(
    const std::string& audio_path,
    const whisper_options& opts) {

    return thread::thread_pool::get_instance().submit(
        [this, audio_path, opts]() -> whisper_result {
            return this->transcribe(audio_path, opts);
        });
}

std::vector<model_entry> whisper_wrapper::list_models() {
    std::vector<model_entry> models;
    std::vector<std::string> known_models = {"tiny", "base", "small", "medium", "large", "turbo"};

    std::string models_dir = detail::whisper_config::models_dir();
    print(MES::_log, "whisper: scanning models dir {}", models_dir);

    for (const auto& name : known_models) {
        model_entry entry;
        entry.name = name;
        entry.path = models_dir + "/" + name + ".pt";
        entry.exists_local = file::sf::exists(file::sf::path(entry.path));
        models.push_back(entry);
    }

    int downloaded = 0;
    for (const auto& m : models) {
        if (m.exists_local) downloaded++;
    }
    print(MES::_log, "whisper: found {} models, {} downloaded", models.size(), downloaded);

    return models;
}

whisper_result_t<void> whisper_wrapper::download_model(const std::string& model_name) {
    if (is_model_downloaded(model_name)) {
        print(MES::_inf, "whisper: model '{}' already exists", model_name);
        return whisper_result_t<void>::success();
    }

    std::string worker = detail::whisper_config::resolve_worker();
    if (worker.empty()) {
        print(MES::_err, "whisper: runtime not found, cannot download model");
        return whisper_result_t<void>::failure(comm::communication_error::whisper_not_available,
            "Whisper 运行时不存在，无法下载模型");
    }

    print(MES::_inf, "whisper: downloading model '{}', this may take a while...", model_name);

    std::vector<std::string> args;
    args.push_back("--download-model");
    args.push_back(model_name);
    args.push_back("--model-dir");
    args.push_back(detail::whisper_config::models_dir());

    auto result = detail::whisper_worker::exec(worker, args, 600,
        [](const std::string& line) {
            print(MES::_log, "whisper: download: {}", line);
        });

    if (result.success) {
        std::string path = detail::whisper_config::resolve_model(model_name);
        print(MES::_inf, "whisper: model '{}' downloaded to {}", model_name, path);
        return whisper_result_t<void>::success();
    } else {
        print(MES::_err, "whisper: failed to download model '{}': {}", model_name, result.error);
        return whisper_result_t<void>::failure(comm::communication_error::download_failed,
            "模型下载失败: " + result.error);
    }
}

bool whisper_wrapper::is_model_downloaded(const std::string& model_name) {
    return !detail::whisper_config::resolve_model(model_name).empty();
}

std::string whisper_wrapper::model_path(const std::string& model_name) {
    return detail::whisper_config::resolve_model(model_name);
}

bool whisper_wrapper::is_available() {
    return detail::whisper_config::is_available();
}

std::string whisper_wrapper::runtime_path() {
    return detail::whisper_config::worker_path();
}

std::string whisper_wrapper::temp_dir() {
    return detail::whisper_config::temp_dir();
}

std::string whisper_wrapper::models_dir() {
    return detail::whisper_config::models_dir();
}

} // namespace whisper
