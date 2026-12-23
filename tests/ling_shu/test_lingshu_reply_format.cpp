/// @file test_lingshu_reply_format.cpp
/// @brief 灵枢前端人读排版单元测试（debug::test 框架，T9 展示层）
///
/// 覆盖 T9 质量门的排版测试项（模板固定、无业务判断）：
/// - list：表头 + 逐行列表（模型名、类型/来源列）；空列表显示占位
/// - show：字段对齐块；缺字段显示占位不崩
/// - set / install / llama：键值对齐
/// - search：魔搭分支与 GitHub 分支两套表头（按后端 source 字段展示映射）
/// - 容错：非法 JSON、缺字段、结构变化一律占位不崩
///
/// C10：本 TU 只包含 parser/json/json_value.h，不与 json_parser.h 混包含。

#include <debug/test.hpp>

#include <string>
#include <utility>
#include <vector>

#include "parser/json/json_value.h"
#include "roles/reply_format.h"

namespace {

// 子串包含（用例内简化断言写法）
bool out_contains(const std::string& text, const std::string& needle) {
    return text.find(needle) != std::string::npos;
}

} // namespace

// json_value_display：字符串 / 数字 / 布尔 / null / 数组 / 对象的展示口径
DEBUG_TEST(lingshu_reply_format, json_value_display) {
    using lingshu::json_value_display;
    using parser::json::json_value;

    DEBUG_EXPECT_EQ(json_value_display(json_value(std::string("abc"))), std::string("abc"));
    DEBUG_EXPECT_EQ(json_value_display(json_value(std::string(""))), std::string("-"));
    DEBUG_EXPECT_EQ(json_value_display(json_value(42.0)), std::string("42"));
    DEBUG_EXPECT_EQ(json_value_display(json_value(true)), std::string("true"));
    DEBUG_EXPECT_EQ(json_value_display(json_value()), std::string("-"));
    DEBUG_EXPECT_EQ(json_value_display(json_value(json_value::array_type{})), std::string("-"));
    DEBUG_EXPECT_EQ(json_value_display(json_value(json_value::array_type{json_value(1.0),
                                                                   json_value(std::string("a"))})),
                    std::string("1, a"));
}

// format_key_value_lines：键左对齐到公共宽度，冒号 + 值
DEBUG_TEST(lingshu_reply_format, key_value_lines_alignment) {
    const std::vector<std::pair<std::string, std::string>> kvs = {
        {"long_key_name", "v1"},
        {"k2", "v2"},
    };
    const std::string out = lingshu::format_key_value_lines(kvs);
    // 两行的冒号位置对齐（long_key_name 是最长键，宽度由它决定）
    DEBUG_EXPECT_TRUE(out.find("long_key_name  : v1\n") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("k2             : v2\n") != std::string::npos);
}

// list 模板：表头 + 逐行 + 类型列；空列表占位
DEBUG_TEST(lingshu_reply_format, list_template) {
    const std::string out = lingshu::format_command_data(
        "list",
        "{\"models\":[\"lmstudio-community/Qwen2.5-0.5B-Instruct-GGUF\",\"old_install\"],"
        "\"kinds\":[\"two_level\",\"one_level\"],\"models_dir\":\"E:/models\"}");
    DEBUG_EXPECT_TRUE(out.find("已安装模型") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("模型名") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("lmstudio-community/Qwen2.5-0.5B-Instruct-GGUF") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("发布者/模型") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("old_install") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("单层目录") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("E:/models") != std::string::npos);

    const std::string empty = lingshu::format_command_data(
        "list", "{\"models\":[],\"kinds\":[],\"models_dir\":\"E:/models\"}");
    DEBUG_EXPECT_TRUE(empty.find("（无）") != std::string::npos);
}

// show 模板：字段对齐块；缺字段占位不崩
DEBUG_TEST(lingshu_reply_format, show_template_and_missing_fields) {
    const std::string out = lingshu::format_command_data(
        "show",
        "{\"name\":\"Qwen/Qwen2.5-0.5B-Instruct\",\"repo_id\":\"Qwen/Qwen2.5-0.5B-Instruct\","
        "\"exists\":true,\"path\":\"E:/models/Qwen/Qwen2.5-0.5B-Instruct\","
        "\"files\":[\"Q8_0.gguf\"],"
        "\"remote\":{\"chinese_name\":\"千问2.5\",\"license\":\"apache-2.0\","
        "\"downloads\":15418679,\"storage_size\":999604128,\"description\":\"简介\"}}");
    DEBUG_EXPECT_TRUE(out.find("模型详情") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("已安装") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("Q8_0.gguf") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("千问2.5") != std::string::npos);
    DEBUG_EXPECT_TRUE(out.find("15418679") != std::string::npos);

    // T1/T4 两段参数：该模型 params.json 现值 + 模型固定内参（两段标题与字段齐备）
    const std::string full = lingshu::format_command_data(
        "show",
        "{\"model_runtime_params\":{\"context_length\":4096,\"gpu_layers\":-1,"
        "\"thread_count\":4,\"n_batch\":512,\"mlock\":0,\"offload_kv_to_gpu\":1,"
        "\"flash_attn\":0,\"kv_cache_type\":\"f16\",\"cil_max_history\":8},"
        "\"model_fixed_params\":{\"model\":\"Qwen/Qwen2.5-0.5B-Instruct\","
        "\"gguf\":\"Q8_0.gguf\",\"source\":\"gguf\",\"max_context_length\":32768,"
        "\"total_layers\":24,\"note\":\"\"}}");
    DEBUG_EXPECT_TRUE(out_contains(full, "模型运行参数："));
    DEBUG_EXPECT_TRUE(out_contains(full, "模型固定内参："));
    DEBUG_EXPECT_TRUE(out_contains(full, "context_length"));
    DEBUG_EXPECT_TRUE(out_contains(full, "32768"));
    DEBUG_EXPECT_TRUE(out_contains(full, "offload_kv_to_gpu"));
    DEBUG_EXPECT_TRUE(out_contains(full, "f16"));
    DEBUG_EXPECT_TRUE(out_contains(full, "cil_max_history"));

    // 缺字段/结构变化：一律占位，不崩（容错口径）
    const std::string sparse = lingshu::format_command_data("show", "{}");
    DEBUG_EXPECT_TRUE(sparse.find("-") != std::string::npos);
    DEBUG_EXPECT_TRUE(sparse.find("模型详情") != std::string::npos);
    DEBUG_EXPECT_TRUE(out_contains(sparse, "模型运行参数："));
    DEBUG_EXPECT_TRUE(out_contains(sparse, "模型固定内参："));
    DEBUG_EXPECT_TRUE(out_contains(sparse, "（无）"));
}

// set / install / llama 模板：键值对齐块
DEBUG_TEST(lingshu_reply_format, set_install_llama_templates) {
    const std::string set_out = lingshu::format_command_data(
        "set", "{\"written\":[\"models_dir=E:/models\"],\"config\":\"C:/x/config.json\"}");
    DEBUG_EXPECT_TRUE(out_contains(set_out, "配置写入完成"));
    DEBUG_EXPECT_TRUE(out_contains(set_out, "models_dir=E:/models"));

    const std::string install_out = lingshu::format_command_data(
        "install",
        "{\"name\":\"Qwen/Qwen2.5-0.5B-Instruct\",\"install_dir\":\"E:/models/Qwen/Qwen2.5-0.5B-Instruct\","
        "\"files_done\":3,\"bytes_total\":12345}");
    DEBUG_EXPECT_TRUE(out_contains(install_out, "安装完成"));
    DEBUG_EXPECT_TRUE(out_contains(install_out, "E:/models/Qwen/Qwen2.5-0.5B-Instruct"));
    DEBUG_EXPECT_TRUE(out_contains(install_out, "12345"));

    const std::string llama_out = lingshu::format_command_data(
        "llama",
        "{\"installed\":true,\"version\":\"b12952\",\"version_source\":\"git_describe\","
        "\"built\":false,\"note\":\"构建说明\"}");
    DEBUG_EXPECT_TRUE(out_contains(llama_out, "llama.cpp 状态"));
    DEBUG_EXPECT_TRUE(out_contains(llama_out, "b12952"));
    DEBUG_EXPECT_TRUE(out_contains(llama_out, "未构建"));
}

// search 模板：魔搭分支与 GitHub 分支按 source 字段展示映射（两套表头）
DEBUG_TEST(lingshu_reply_format, search_branch_templates) {
    const std::string models_out = lingshu::format_command_data(
        "search",
        "{\"query\":\"qwen\",\"total_count\":1,\"models\":[{\"id\":\"Qwen/Qwen2.5-0.5B-Instruct\","
        "\"downloads\":15418679,\"license\":\"apache-2.0\"}]}");
    DEBUG_EXPECT_TRUE(out_contains(models_out, "魔搭搜索结果"));
    DEBUG_EXPECT_TRUE(out_contains(models_out, "Qwen/Qwen2.5-0.5B-Instruct"));

    const std::string releases_out = lingshu::format_command_data(
        "search",
        "{\"source\":\"github\",\"repo\":\"ggml-org/llama.cpp\",\"releases\":["
        "{\"tag_name\":\"b12952\",\"prerelease\":false,\"assets\":[{\"name\":\"x\"}]}]}");
    DEBUG_EXPECT_TRUE(out_contains(releases_out, "GitHub releases"));
    DEBUG_EXPECT_TRUE(out_contains(releases_out, "b12952"));
}

// 容错：非法 JSON / 非对象 data / 未知命令 —— 一律不崩（占位或原样回显）
DEBUG_TEST(lingshu_reply_format, fault_tolerance) {
    const std::string bad_json = lingshu::format_command_data("list", "{truncated");
    DEBUG_EXPECT_TRUE(out_contains(bad_json, "原始 JSON"));

    const std::string array_data = lingshu::format_command_data("list", "[1,2]");
    DEBUG_EXPECT_TRUE(out_contains(array_data, "原始 JSON"));

    // 未知命令回退通用键值块
    const std::string unknown = lingshu::format_command_data("future_cmd", "{\"a\":1}");
    DEBUG_EXPECT_TRUE(out_contains(unknown, "a"));
}

// T5：任务进度展示（llama 编译与下载、模型下载共用 download 字段；缺字段占位）
DEBUG_TEST(lingshu_reply_format, task_progress_llama_download_and_build) {
    const std::string task =
        R"({"task_id":"task-1","kind":"install","target":"llama","state":"running",)"
        R"("download":{"phase":"clone","files_total":10,"files_done":3,)"
        R"("bytes_received":512000,"bytes_total":1024000,"percent":-1,)"
        R"("current_file":"ggml.c"},)"
        R"("build":{"phase":"build","step":12,"step_total":100,"percent":12,)"
        R"("last_line":"[12/100] Building","gpu_stack":"cuda"}})";
    const std::string out = lingshu::format_task_progress(task);
    DEBUG_EXPECT_TRUE(out_contains(out, "任务进度"));
    DEBUG_EXPECT_TRUE(out_contains(out, "task-1"));
    DEBUG_EXPECT_TRUE(out_contains(out, "llama"));
    DEBUG_EXPECT_TRUE(out_contains(out, "进行中"));
    DEBUG_EXPECT_TRUE(out_contains(out, "克隆仓库"));
    DEBUG_EXPECT_TRUE(out_contains(out, "50%"));
    DEBUG_EXPECT_TRUE(out_contains(out, "3/10"));
    DEBUG_EXPECT_TRUE(out_contains(out, "500.00 KB"));
    DEBUG_EXPECT_TRUE(out_contains(out, "ggml.c"));
    DEBUG_EXPECT_TRUE(out_contains(out, "编译"));
    DEBUG_EXPECT_TRUE(out_contains(out, "12/100"));
    DEBUG_EXPECT_TRUE(out_contains(out, "[12/100] Building"));
}

DEBUG_TEST(lingshu_reply_format, task_progress_model_download_shared_shape) {
    // 同一 download 字段结构，只是 target 与 phase 不同：模型下载无 build 字段
    const std::string task =
        R"({"task_id":"task-2","kind":"install","target":"Qwen/Qwen2.5","state":"running",)"
        R"("download":{"phase":"fetch","files_total":4,"files_done":2,)"
        R"("bytes_received":512000,"bytes_total":1048576,"percent":42,)"
        R"("current_file":"Q8_0.gguf"}})";
    const std::string out = lingshu::format_task_progress(task);
    DEBUG_EXPECT_TRUE(out_contains(out, "下载模型文件"));
    DEBUG_EXPECT_TRUE(out_contains(out, "42%"));
    DEBUG_EXPECT_TRUE(out_contains(out, "2/4"));
    DEBUG_EXPECT_TRUE(out_contains(out, "Q8_0.gguf"));
    DEBUG_EXPECT_FALSE(out_contains(out, "编译步数"));
}

DEBUG_TEST(lingshu_reply_format, task_progress_missing_fields_and_bad_json) {
    const std::string sparse = lingshu::format_task_progress("{}");
    DEBUG_EXPECT_TRUE(out_contains(sparse, "任务进度"));
    DEBUG_EXPECT_TRUE(out_contains(sparse, "-"));
    DEBUG_EXPECT_FALSE(out_contains(sparse, "编译步数"));

    const std::string bad = lingshu::format_task_progress("{truncated");
    DEBUG_EXPECT_TRUE(out_contains(bad, "任务进度"));
    DEBUG_EXPECT_TRUE(out_contains(bad, "-"));

    const std::string partial =
        lingshu::format_task_progress(R"({"task_id":"t","state":"failed","error":"下载失败"})");
    DEBUG_EXPECT_TRUE(out_contains(partial, "失败"));
    DEBUG_EXPECT_TRUE(out_contains(partial, "-"));
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
