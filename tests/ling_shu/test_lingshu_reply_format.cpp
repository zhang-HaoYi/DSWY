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

    // T4 两段默认参数：全局现值 + 模型固定内参（两段标题与字段齐备）
    const std::string full = lingshu::format_command_data(
        "show",
        "{\"global_runtime_params\":{\"context_length\":4096,\"gpu_layers\":-1,"
        "\"thread_count\":4,\"n_batch\":512,\"mlock\":0,\"offload_kv_to_gpu\":1,"
        "\"flash_attn\":0,\"kv_cache_type\":\"f16\",\"cil_max_history\":8},"
        "\"model_fixed_params\":{\"model\":\"Qwen/Qwen2.5-0.5B-Instruct\","
        "\"gguf\":\"Q8_0.gguf\",\"source\":\"gguf\",\"max_context_length\":32768,"
        "\"total_layers\":24,\"note\":\"\"}}");
    DEBUG_EXPECT_TRUE(out_contains(full, "全局运行参数："));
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
    DEBUG_EXPECT_TRUE(out_contains(sparse, "全局运行参数："));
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

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
