/**
 * @file test_whisper.cpp
 * @brief Whisper 语音识别模块测试
 */

#include "communication/whisper/whisper_wrapper.hpp"
#include "message/print.hpp"
#include <iostream>

void test_available() {
    print(MES::_inf, "\n----- 测试可用性检查 -----");
    bool available = whisper::whisper_wrapper::is_available();
    print(MES::_inf, "Whisper 可用: {}", available ? "是" : "否");

    if (available) {
        print(MES::_inf, "运行时路径: {}", whisper::whisper_wrapper::runtime_path());
        print(MES::_inf, "模型目录: {}", whisper::whisper_wrapper::models_dir());
        print(MES::_inf, "临时目录: {}", whisper::whisper_wrapper::temp_dir());
    }
}

void test_list_models() {
    print(MES::_inf, "\n----- 测试模型列表 -----");
    auto models = whisper::whisper_wrapper::list_models();

    for (const auto& m : models) {
        print(MES::_inf, "模型: {} | 已下载: {} | 路径: {}",
            m.name, m.exists_local ? "是" : "否", m.path);
    }
}

void test_transcribe() {
    print(MES::_inf, "\n----- 测试转录 -----");

    if (!whisper::whisper_wrapper::is_available()) {
        print(MES::_war, "Whisper 不可用，跳过转录测试");
        return;
    }

    whisper::whisper_wrapper wrapper;
    whisper::whisper_options opts;
    opts.model = "base";
    opts.language = "";
    opts.task = "transcribe";
    opts.enable_segments = true;

    print(MES::_inf, "注意：需要准备音频文件进行测试");
    print(MES::_inf, "示例用法:");
    print(MES::_inf, "  auto result = wrapper.transcribe(\"audio.wav\", opts);");
    print(MES::_inf, "  if (result.success) {{");
    print(MES::_inf, "      print(MES::_inf, \"转录结果: {}\", result.full_text);");
    print(MES::_inf, "  }}");
}

void test_model_management() {
    print(MES::_inf, "\n----- 测试模型管理 -----");

    if (!whisper::whisper_wrapper::is_available()) {
        print(MES::_war, "Whisper 不可用，跳过模型管理测试");
        return;
    }

    print(MES::_inf, "检查 base 模型: {}", whisper::whisper_wrapper::is_model_downloaded("base") ? "已下载" : "未下载");
    print(MES::_inf, "检查 tiny 模型: {}", whisper::whisper_wrapper::is_model_downloaded("tiny") ? "已下载" : "未下载");

    print(MES::_inf, "模型管理示例:");
    if (auto r = whisper::whisper_wrapper::download_model("base"); !r.ok()) {
        print(MES::_err, "下载 base 模型失败: {}", r.error_string());
    }
    print(MES::_inf, "  std::string path = whisper::whisper_wrapper::model_path(\"base\");");
}

int main() {
    MES::get_console().set_console_utf8();

    print(MES::_inf, "========== Whisper 模块测试 ==========");

    test_available();
    test_list_models();
    test_transcribe();
    test_model_management();

    print(MES::_inf, "\n========== 测试完成 ==========");
    return 0;
}
