/// @file test_lingshu_tui_settings.cpp
/// @brief T6 设置页与模型库页纯逻辑测试（debug::test 框架）
///
/// 覆盖 T6 验收面：
/// - 参数编辑校验复用路径：settings_validate_edit / settings_apply_edit 与
///   --set 同源（键面判定 -> validate_config_value 形态 -> gguf 固定内参越界）
/// - 越界拦截：伪造最小 GGUF 元数据走完整 apply 链路拦 context_length / gpu_layers
/// - 取值口径：模型侧优先（含 0）、config.json 兜底带降级告警、内置默认
/// - 参数行来源与 11 键面顺序
/// - llama releases 解析（--search llama 数据静态展示）
/// - 模型库扫描纯逻辑（一层 / 两层口径）与 Model Information 详情键值
/// - 加载载荷错误判定（SSE 错误口径）与 running_models 运行状态查询
/// - 回读状态行拼装与详情栏回读失败可区分（library_status_line / library_running_display）
/// - 非参数分区滚动可视高与 max_scroll 不越界（settings_lines_visible_height / settings_max_scroll）
///
/// C10：本 TU 不包含 JSON 头（JSON 细节封装在被测实现内）。
/// 测试目录用 temp_directory_path 下的独立目录，不污染 exe 目录与仓库树。

#include <debug/test.hpp>

#include <UI/Terminal/canvas.h>
#include <UI/Terminal/terminal_ui.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "commands/model_inventory.h"
#include "commands/runtime_params.h"
#include "config/lingshu_config.h"
#include "config/model_config.h"
#include "config/path_text.h"
#include "ui/lingshu_tui_pages.h"
#include "ui/tui_page_library.h"
#include "ui/tui_page_settings.h"

namespace fs = std::filesystem;

namespace {

// 清空并重建独立临时目录（每次用例从干净状态开始）
fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / fs::path(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// 直接写文本文件（构造 config.json）
void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

// 追加 little-endian 定长整数（GGUF 为小端布局）
template <typename T>
void put_le(std::string& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xFF));
    }
}

// 追加 GGUF 字符串（uint64 长度 + 字节）
void put_gguf_string(std::string& out, const std::string& text) {
    put_le<std::uint64_t>(out, text.size());
    out += text;
}

// 追加一个元数据 KV（键 + uint32 类型 + 值）
void put_kv_uint32(std::string& out, const std::string& key, std::uint32_t value) {
    put_gguf_string(out, key);
    put_le<std::uint32_t>(out, 4);  // GGUF UINT32 类型枚举
    put_le<std::uint32_t>(out, value);
}

void put_kv_string(std::string& out, const std::string& key, const std::string& value) {
    put_gguf_string(out, key);
    put_le<std::uint32_t>(out, 8);  // GGUF STRING 类型枚举
    put_gguf_string(out, value);
}

// 伪造最小可解析 GGUF：头 24 字节 + 3 个元数据 KV（架构 / ctx 上限 / 总层数）
// 供 inspect_model_fixed_params_in_dir 走真实解析路径，钉住 gguf 越界拦截
void write_minimal_gguf(const fs::path& path, const std::string& arch,
                        std::uint32_t context_length, std::uint32_t block_count) {
    std::string bytes;
    put_le<std::uint32_t>(bytes, 0x46554747);  // GGUF 魔数
    put_le<std::uint32_t>(bytes, 3);           // 版本
    put_le<std::uint64_t>(bytes, 0);           // 张量数
    put_le<std::uint64_t>(bytes, 3);           // 元数据 KV 数
    put_kv_string(bytes, "general.architecture", arch);
    put_kv_uint32(bytes, arch + ".context_length", context_length);
    put_kv_uint32(bytes, arch + ".block_count", block_count);
    write_text(path, bytes);
}

// 断言错误文本包含关键短语（人读原因可变，钉住口径关键词）
void expect_error_contains(const std::string& error, const std::string& needle) {
    DEBUG_EXPECT_TRUE(error.find(needle) != std::string::npos);
}

} // namespace

// 11 键面顺序：9 运行参数 + 2 预算，全部在 is_model_param_key 键面内
DEBUG_TEST(lingshu_tui_settings, param_key_order_is_eleven_key_face) {
    const std::vector<std::string>& order = lingshu::settings_param_key_order();
    DEBUG_EXPECT_EQ(order.size(), static_cast<std::size_t>(11));
    DEBUG_EXPECT_EQ(order.front(), std::string("context_length"));
    DEBUG_EXPECT_EQ(order[1], std::string("gpu_layers"));
    DEBUG_EXPECT_TRUE(std::find(order.begin(), order.end(),
                                "kv_cache_budget_bytes") != order.end());
    DEBUG_EXPECT_TRUE(std::find(order.begin(), order.end(),
                                "context_budget_tokens") != order.end());
    for (const std::string& key : order) {
        DEBUG_EXPECT_TRUE(lingshu::is_model_param_key(key));
    }
    DEBUG_EXPECT_TRUE(std::find(order.begin(), order.end(), "port") == order.end());
}

// 取值口径：模型侧优先（含 0），config.json 兜底带降级告警，再回内置默认
DEBUG_TEST(lingshu_tui_settings, resolve_value_model_priority_and_config_fallback) {
    std::map<std::string, std::string> model_params = {
        {"context_length", "4096"},
        {"mlock", "0"},
        {"kv_cache_budget_bytes", "0"},
    };
    lingshu::SettingsParamSource source = lingshu::SettingsParamSource::builtin;
    std::string note;

    // 模型侧优先：即使 0 也直接展示，不被 config 历史值覆盖
    std::string value = lingshu::settings_resolve_param_value(
        "mlock", true, model_params, true, "1", source, note);
    DEBUG_EXPECT_EQ(value, std::string("0"));
    DEBUG_EXPECT_TRUE(source == lingshu::SettingsParamSource::model);
    DEBUG_EXPECT_TRUE(note.empty());

    // 预算键 0 同样是模型侧有效值
    value = lingshu::settings_resolve_param_value(
        "kv_cache_budget_bytes", true, model_params, true, "4096", source, note);
    DEBUG_EXPECT_EQ(value, std::string("0"));
    DEBUG_EXPECT_TRUE(source == lingshu::SettingsParamSource::model);

    // params.json 未落盘 + config.json 有历史值：兜底并出降级告警
    value = lingshu::settings_resolve_param_value(
        "context_length", false, model_params, true, "8192", source, note);
    DEBUG_EXPECT_EQ(value, std::string("8192"));
    DEBUG_EXPECT_TRUE(source == lingshu::SettingsParamSource::config);
    DEBUG_EXPECT_TRUE(note.find("降级") != std::string::npos);

    // 两侧都没有：内置默认
    value = lingshu::settings_resolve_param_value(
        "context_length", false, model_params, false, "", source, note);
    DEBUG_EXPECT_EQ(value, std::string("4096"));
    DEBUG_EXPECT_TRUE(source == lingshu::SettingsParamSource::builtin);
    DEBUG_EXPECT_TRUE(note.empty());
}

// 校验复用路径：形态（validate_config_value）+ gguf 固定内参越界（validate_runtime_params）
DEBUG_TEST(lingshu_tui_settings, validate_edit_form_and_gguf_overflow) {
    lingshu::ModelFixedParams fixed;
    fixed.model = "m";
    fixed.source = "gguf";
    fixed.max_context_length = 8192;
    fixed.total_layers = 32;
    std::string error;

    // 合法值通过且 error 清空
    DEBUG_EXPECT_TRUE(lingshu::settings_validate_edit("context_length", "8192", fixed, error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(lingshu::settings_validate_edit("gpu_layers", "-1", fixed, error));

    // gguf 越界拦截：ctx 超训练上限 / 层数超总层数（与 --set 同一 error 口径）
    DEBUG_EXPECT_FALSE(
        lingshu::settings_validate_edit("context_length", "16384", fixed, error));
    expect_error_contains(error, "超过模型训练上限");
    DEBUG_EXPECT_FALSE(lingshu::settings_validate_edit("gpu_layers", "64", fixed, error));
    expect_error_contains(error, "超过模型总层数");

    // 形态非法交给 config 层
    DEBUG_EXPECT_FALSE(lingshu::settings_validate_edit("context_length", "abc", fixed, error));
    DEBUG_EXPECT_FALSE(lingshu::settings_validate_edit("kv_cache_type", "", fixed, error));

    // 键面外的键直接拒绝
    DEBUG_EXPECT_FALSE(lingshu::settings_validate_edit("port", "8765", fixed, error));
    expect_error_contains(error, "键面");

    // 缺 gguf 上限（fixed 全 0）时对应校验跳过，不阻塞写入
    lingshu::ModelFixedParams none;
    none.model = "m";
    none.source = "not_found";
    DEBUG_EXPECT_TRUE(
        lingshu::settings_validate_edit("context_length", "16384", none, error));
    DEBUG_EXPECT_TRUE(error.empty());
}

// 编辑落盘复用 --set 链路：键面 / 形态 / 缺 model= 拒绝，成功写 params.json 且默认打底
DEBUG_TEST(lingshu_tui_settings, apply_edit_reuses_set_validation_chain) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_apply");
    std::string error;

    // 缺 model=（空模型名）：与 --set 同口径拒绝
    DEBUG_EXPECT_FALSE(lingshu::settings_apply_edit(dir, "", "thread_count", "8", error));
    expect_error_contains(error, "model=");

    // 键面外键与形态非法值：拒绝且不落盘
    DEBUG_EXPECT_FALSE(lingshu::settings_apply_edit(dir, "m1", "port", "9999", error));
    DEBUG_EXPECT_FALSE(lingshu::settings_apply_edit(dir, "m1", "thread_count", "abc", error));
    DEBUG_EXPECT_FALSE(
        fs::exists(lingshu::model_params_file(dir, "m1")));

    // 合法写入：自动建目录 + 默认打底合并 + 键面完整
    DEBUG_EXPECT_TRUE(lingshu::settings_apply_edit(dir, "m1", "thread_count", "8", error));
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_TRUE(fs::exists(lingshu::model_params_file(dir, "m1")));
    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(params.at("thread_count"), std::string("8"));
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("4096"));

    // 二次写入不丢既有键
    DEBUG_EXPECT_TRUE(lingshu::settings_apply_edit(dir, "m1", "mlock", "1", error));
    const std::map<std::string, std::string> again =
        lingshu::load_model_params(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(again.at("thread_count"), std::string("8"));
    DEBUG_EXPECT_EQ(again.at("mlock"), std::string("1"));
}

// gguf 固定内参越界拦截走完整 apply 链路（真实解析伪造 GGUF 元数据）
DEBUG_TEST(lingshu_tui_settings, apply_edit_gguf_overflow_end_to_end) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_gguf");
    const fs::path models_dir = dir / fs::path("models");
    fs::create_directories(models_dir / fs::path("ovf_model"));
    write_minimal_gguf(models_dir / fs::path("ovf_model") / fs::path("fake.gguf"),
                       "test", 8192, 32);
    // config.json 指向该 models_dir（resolve_model_dir 与 --set 同口径）
    write_text(dir / fs::path("config.json"),
               "{\"models_dir\":\"" +
                   models_dir.generic_string() + "\",\"port\":8765}");

    std::string error;
    // ctx 超 gguf 训练上限：拒绝且不落盘
    DEBUG_EXPECT_FALSE(
        lingshu::settings_apply_edit(dir, "ovf_model", "context_length", "16384", error));
    expect_error_contains(error, "超过模型训练上限");
    // 层数超 gguf 总层数：拒绝
    DEBUG_EXPECT_FALSE(lingshu::settings_apply_edit(dir, "ovf_model", "gpu_layers", "64",
                                                    error));
    expect_error_contains(error, "超过模型总层数");
    DEBUG_EXPECT_FALSE(fs::exists(lingshu::model_params_file(dir, "ovf_model")));

    // 上限内合法值：写入成功
    DEBUG_EXPECT_TRUE(
        lingshu::settings_apply_edit(dir, "ovf_model", "context_length", "8192", error));
    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "ovf_model", warnings);
    DEBUG_EXPECT_EQ(params.at("context_length"), std::string("8192"));
}

// 参数行来源：无文件全内置默认；config 历史值兜底带告警；模型侧落盘后优先
DEBUG_TEST(lingshu_tui_settings, param_rows_source_priority) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_rows");
    std::vector<std::string> warnings;

    // 无 config.json 无 params.json：11 行全内置默认
    std::vector<lingshu::SettingsParamRow> rows =
        lingshu::settings_param_rows(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(rows.size(), static_cast<std::size_t>(11));
    for (const lingshu::SettingsParamRow& row : rows) {
        DEBUG_EXPECT_TRUE(row.source_ == lingshu::SettingsParamSource::builtin);
        DEBUG_EXPECT_TRUE(row.note_.empty());
    }
    DEBUG_EXPECT_EQ(rows.front().value_, std::string("4096"));

    // config.json 有历史值：未落盘时兜底展示并带降级告警（port 不在 11 键面）
    write_text(dir / fs::path("config.json"),
               "{\"context_length\":8192,\"port\":9999}");
    rows = lingshu::settings_param_rows(dir, "m1", warnings);
    const lingshu::SettingsParamRow* ctx_row = nullptr;
    for (const lingshu::SettingsParamRow& row : rows) {
        if (row.key_ == "context_length") {
            ctx_row = &row;
        }
    }
    DEBUG_EXPECT_TRUE(ctx_row != nullptr);
    DEBUG_EXPECT_EQ(ctx_row->value_, std::string("8192"));
    DEBUG_EXPECT_TRUE(ctx_row->source_ == lingshu::SettingsParamSource::config);
    DEBUG_EXPECT_TRUE(ctx_row->note_.find("降级") != std::string::npos);

    // 模型侧 params.json 落盘后：含 0 的模型值优先于 config 历史值
    std::string error;
    DEBUG_EXPECT_TRUE(
        lingshu::settings_apply_edit(dir, "m1", "context_length", "2048", error));
    rows = lingshu::settings_param_rows(dir, "m1", warnings);
    for (const lingshu::SettingsParamRow& row : rows) {
        if (row.key_ == "context_length") {
            DEBUG_EXPECT_EQ(row.value_, std::string("2048"));
            DEBUG_EXPECT_TRUE(row.source_ == lingshu::SettingsParamSource::model);
            DEBUG_EXPECT_TRUE(row.note_.empty());
        }
        if (row.key_ == "mlock") {
            DEBUG_EXPECT_EQ(row.value_, std::string("0"));
            DEBUG_EXPECT_TRUE(row.source_ == lingshu::SettingsParamSource::model);
        }
    }
}

// llama releases 解析（--search llama 的 data JSON -> 展示行，缺字段占位）
DEBUG_TEST(lingshu_tui_settings, llama_releases_parse) {
    const std::string data =
        "{\"source\":\"github\",\"repo\":\"ggml-org/llama.cpp\","
        "\"rate_remaining\":42,"
        "\"releases\":["
        "{\"tag_name\":\"b4831\",\"prerelease\":false,"
        "\"published_at\":\"2026-12-20T00:00:00Z\","
        "\"assets\":[{\"name\":\"a.zip\",\"size\":1}]} ,"
        "{\"tag_name\":\"b4832\",\"prerelease\":true}]}";
    std::vector<lingshu::LlamaReleaseRow> rows =
        lingshu::settings_parse_llama_releases(data);
    DEBUG_EXPECT_EQ(rows.size(), static_cast<std::size_t>(2));
    DEBUG_EXPECT_EQ(rows[0].tag_name_, std::string("b4831"));
    DEBUG_EXPECT_EQ(rows[0].published_at_, std::string("2026-12-20T00:00:00Z"));
    DEBUG_EXPECT_FALSE(rows[0].prerelease_);
    DEBUG_EXPECT_EQ(rows[0].asset_count_, static_cast<long long>(1));
    DEBUG_EXPECT_EQ(rows[1].tag_name_, std::string("b4832"));
    DEBUG_EXPECT_EQ(rows[1].published_at_, std::string("-"));
    DEBUG_EXPECT_TRUE(rows[1].prerelease_);
    DEBUG_EXPECT_EQ(rows[1].asset_count_, static_cast<long long>(0));

    // 非法 JSON 与结构不符：空表不抛
    DEBUG_EXPECT_TRUE(lingshu::settings_parse_llama_releases("not json").empty());
    DEBUG_EXPECT_TRUE(
        lingshu::settings_parse_llama_releases("{\"releases\":3}").empty());
}

// 模型库扫描纯逻辑：一层 / 两层口径与缺目录空表
DEBUG_TEST(lingshu_tui_settings, library_scan_two_level) {
    const fs::path root = make_test_dir("lingshu_tui_library_scan");
    fs::create_directories(root / fs::path("one_model"));
    write_text(root / fs::path("one_model") / fs::path("model.gguf"), "x");
    fs::create_directories(root / fs::path("owner") / fs::path("two_model"));
    write_text(root / fs::path("owner") / fs::path("two_model") / fs::path("two.gguf"),
               "y");

    std::vector<lingshu::InstalledModel> models =
        lingshu::library_scan_rows(root.generic_string());
    DEBUG_EXPECT_EQ(models.size(), static_cast<std::size_t>(2));
    bool found_one = false;
    bool found_two = false;
    for (const lingshu::InstalledModel& model : models) {
        if (model.name == "one_model") {
            found_one = true;
            DEBUG_EXPECT_FALSE(model.two_level);
        }
        if (model.name == "owner/two_model") {
            found_two = true;
            DEBUG_EXPECT_TRUE(model.two_level);
        }
    }
    DEBUG_EXPECT_TRUE(found_one);
    DEBUG_EXPECT_TRUE(found_two);

    // 目录不存在：空表不算错
    DEBUG_EXPECT_TRUE(
        lingshu::library_scan_rows((root / fs::path("missing")).generic_string()).empty());
}

// Model Information 详情键值（含固定内参降级与运行状态口径）
DEBUG_TEST(lingshu_tui_settings, library_detail_fields) {
    lingshu::InstalledModel model;
    model.name = "owner/two_model";
    model.dir_utf8 = "C:/models/owner/two_model";
    model.two_level = true;

    lingshu::ModelFixedParams fixed;
    fixed.model = model.name;
    fixed.gguf = "two.gguf";
    fixed.source = "gguf";
    fixed.max_context_length = 4096;
    fixed.total_layers = 32;

    const std::vector<std::pair<std::string, std::string>> fields =
        lingshu::library_detail_fields(model, fixed, true, "running :8081");
    auto find_field = [&](const std::string& key) -> std::string {
        for (const auto& field : fields) {
            if (field.first == key) {
                return field.second;
            }
        }
        return std::string();
    };
    DEBUG_EXPECT_EQ(find_field("模型"), std::string("owner/two_model"));
    DEBUG_EXPECT_TRUE(find_field("形态").find("两层") != std::string::npos);
    DEBUG_EXPECT_EQ(find_field("ctx 训练上限"), std::string("4096"));
    DEBUG_EXPECT_EQ(find_field("模型总层数"), std::string("32"));
    DEBUG_EXPECT_EQ(find_field("params.json"), std::string("已落盘"));
    DEBUG_EXPECT_EQ(find_field("运行状态"), std::string("running :8081"));

    // 固定内参缺失：占位 + 校验跳过说明；未落盘与未加载同理
    lingshu::ModelFixedParams none;
    none.source = "not_found";
    none.note = "未找到 gguf 文件，ctx 与层数上限校验跳过";
    const auto none_fields =
        lingshu::library_detail_fields(model, none, false, "");
    auto find_none = [&](const std::string& key) -> std::string {
        for (const auto& field : none_fields) {
            if (field.first == key) {
                return field.second;
            }
        }
        return std::string();
    };
    DEBUG_EXPECT_EQ(find_none("ctx 训练上限"), std::string("-（校验跳过）"));
    DEBUG_EXPECT_EQ(find_none("params.json"), std::string("未落盘（显示内置默认）"));
    DEBUG_EXPECT_EQ(find_none("运行状态"), std::string("未加载"));
}

// 加载载荷错误判定（与 run_chat classify_sse_payload 同口径）与运行状态查询
DEBUG_TEST(lingshu_tui_settings, library_sse_error_and_running_state) {
    // 空载荷与结束标记：非错误
    DEBUG_EXPECT_TRUE(lingshu::library_sse_error_text("").empty());
    DEBUG_EXPECT_TRUE(lingshu::library_sse_error_text("[DONE]").empty());
    // 后端错误 JSON 字符串与 error 对象：错误文本
    DEBUG_EXPECT_EQ(lingshu::library_sse_error_text("\"资源闸门拒绝\""),
                    std::string("资源闸门拒绝"));
    DEBUG_EXPECT_EQ(
        lingshu::library_sse_error_text("{\"error\":\"boom\"}"),
        std::string("boom"));
    // 正常增量对象、无害对象与数组：非错误
    DEBUG_EXPECT_TRUE(
        lingshu::library_sse_error_text("{\"choices\":[{\"delta\":{}}]}").empty());
    DEBUG_EXPECT_TRUE(lingshu::library_sse_error_text("{\"usage\":{}}").empty());
    DEBUG_EXPECT_TRUE(lingshu::library_sse_error_text("[1,2]").empty());
    // 裸文本（非 JSON）：按错误处理
    DEBUG_EXPECT_EQ(lingshu::library_sse_error_text("invalid_request"),
                    std::string("invalid_request"));

    // running_models 状态查询：命中给状态与端口，未命中空串
    std::vector<lingshu::live_model_view> running;
    lingshu::live_model_view view;
    view.model = "owner/two_model";
    view.state = "running";
    view.port = 8081;
    running.push_back(view);
    DEBUG_EXPECT_EQ(lingshu::library_running_state(running, "owner/two_model"),
                    std::string("running :8081"));
    DEBUG_EXPECT_TRUE(lingshu::library_running_state(running, "other").empty());
}

// 回读状态接入状态行与详情栏：回读中 / 回读成功 / 回读失败可见，失败与未加载可区分
DEBUG_TEST(lingshu_tui_settings, library_readback_status_visible) {
    const std::string idle = "未回读（按 U 刷新）";
    const std::string hint = "已请求回读运行状态";

    // 回读未开始：基础提示原样展示，空提示交回调用方键位提示
    DEBUG_EXPECT_EQ(lingshu::library_status_line("", idle, false), std::string(""));
    DEBUG_EXPECT_EQ(lingshu::library_status_line("扫描完成：2 个模型", idle, false),
                    std::string("扫描完成：2 个模型"));

    // 回读中：请求提示与回读中同显（请求时提示 -> 完成时被结果覆盖）
    const std::string inflight = lingshu::library_status_line(hint, "回读中...", true);
    DEBUG_EXPECT_TRUE(inflight.find(hint) != std::string::npos);
    DEBUG_EXPECT_TRUE(inflight.find("回读中") != std::string::npos);
    DEBUG_EXPECT_EQ(lingshu::library_status_line("", "回读中...", true),
                    std::string("回读中..."));

    // 回读失败终态覆盖请求提示（状态可见，带后端错误原文）
    DEBUG_EXPECT_EQ(lingshu::library_status_line(hint, "回读失败: 401 未授权", false),
                    std::string("回读失败: 401 未授权"));
    // 回读成功终态同理
    DEBUG_EXPECT_EQ(lingshu::library_status_line(hint, "回读成功: 运行中模型 1 个", false),
                    std::string("回读成功: 运行中模型 1 个"));
    // 陈旧回读终态不遮蔽更晚写入的动作提示
    DEBUG_EXPECT_EQ(lingshu::library_status_line("扫描完成：2 个模型", "回读失败: x", false),
                    std::string("扫描完成：2 个模型"));

    // 详情栏：回读失败给失败文本（不回落 未加载）；快照命中 / 未命中口径不变
    std::vector<lingshu::live_model_view> running;
    lingshu::live_model_view view;
    view.model = "m1";
    view.state = "running";
    view.port = 8081;
    running.push_back(view);
    DEBUG_EXPECT_EQ(lingshu::library_running_display("回读失败: 401 未授权", {}, "m1"),
                    std::string("回读失败: 401 未授权"));
    DEBUG_EXPECT_EQ(lingshu::library_running_display(idle, {}, "m1"), std::string(""));
    DEBUG_EXPECT_EQ(
        lingshu::library_running_display("回读成功: 运行中模型 1 个", running, "m1"),
        std::string("running :8081"));

    // 失败文本经详情键值展示，与「未加载」可区分
    lingshu::InstalledModel model;
    model.name = "m1";
    lingshu::ModelFixedParams none;
    none.source = "not_found";
    const auto fields =
        lingshu::library_detail_fields(model, none, false, "回读失败: 401 未授权");
    bool seen = false;
    for (const auto& field : fields) {
        if (field.first == "运行状态") {
            seen = true;
            DEBUG_EXPECT_EQ(field.second, std::string("回读失败: 401 未授权"));
            DEBUG_EXPECT_TRUE(field.second != std::string("未加载"));
        }
    }
    DEBUG_EXPECT_TRUE(seen);
}

// 非参数分区滚动：可视高 = bounds.height - 4，max_scroll 不越界（底部无空行）
DEBUG_TEST(lingshu_tui_settings, lines_section_scroll_bounds) {
    const int visible = lingshu::settings_lines_visible_height(20);
    DEBUG_EXPECT_EQ(visible, 16);  // 修复前口径为 bounds.height - 6 = 14（多扣 2 行）
    DEBUG_EXPECT_EQ(lingshu::settings_lines_visible_height(1), 1);  // 退化高度不为负

    // 长列表滚到底：scroll + 可视高恰好等于行数，底部不留空行
    DEBUG_EXPECT_EQ(lingshu::settings_max_scroll(30, visible), 14);
    DEBUG_EXPECT_TRUE(lingshu::settings_max_scroll(30, visible) + visible <= 30);
    // 不足一屏：不滚动
    DEBUG_EXPECT_EQ(lingshu::settings_max_scroll(10, visible), 0);
    // 可视高退化为 0 时按 1 行钳制，不为负
    DEBUG_EXPECT_EQ(lingshu::settings_max_scroll(30, 0), 29);
    // 修复前 -6 口径（可视 14）会多滚 2 行、底部留 2 空行——钉住差异
    DEBUG_EXPECT_TRUE(lingshu::settings_max_scroll(30, 20 - 6) + visible > 30);
}

// 页面接缝冒烟：静态自注册的 draw / on_key 可达，键位路由口径与手册一致
DEBUG_TEST(lingshu_tui_settings, page_draw_and_key_smoke) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_smoke");
    ui::terminal::canvas cvs(60, 20);
    lingshu::TuiContext ctx;
    ctx.exe_dir_ = lingshu::to_utf8(dir);
    ctx.port_ = 8765;
    const ui::terminal::rect bounds{0, 0, 60, 20};

    // 设置页：注册表里是 T6 的真实实现（自注册），绘制与键位都可直接调用
    const lingshu::TuiPageDef* settings = lingshu::tui_get_page(lingshu::TuiPageId::settings);
    DEBUG_ASSERT_TRUE(settings != nullptr && settings->draw_ && settings->on_key_ &&
                      settings->focusable_);
    settings->draw_(cvs, ctx, bounds, true);
    DEBUG_EXPECT_TRUE(settings->on_key_(0x0101, ctx, bounds, true));  // 设置导航下移 -> Appearance
    DEBUG_EXPECT_TRUE(settings->on_key_(0x0105, ctx, bounds, true));  // Home 回 General
    DEBUG_EXPECT_TRUE(settings->on_key_(9, ctx, bounds, true));       // Tab：设置导航 -> 模型区
    DEBUG_EXPECT_TRUE(settings->on_key_(0x0101, ctx, bounds, true));  // 下键：模型区 -> 列表
    DEBUG_EXPECT_TRUE(settings->on_key_(0x0101, ctx, bounds, true));  // 下键：分组标题 -> 首个参数
    DEBUG_EXPECT_TRUE(settings->on_key_(13, ctx, bounds, true));      // Enter 进入值编辑
    DEBUG_EXPECT_TRUE(settings->on_key_(27, ctx, bounds, true));      // Esc 取消编辑
    DEBUG_EXPECT_FALSE(settings->on_key_(27, ctx, bounds, true));     // Esc 交全局回导航
    DEBUG_EXPECT_FALSE(settings->on_key_('3', ctx, bounds, true));    // 数字键交全局切页
    DEBUG_EXPECT_FALSE(settings->on_key_(0x0204, ctx, bounds, true)); // Ctrl+D 下载覆盖层不消费
    settings->draw_(cvs, ctx, bounds, true);

    // 模型库页：注册表里是 T6 的真实实现，扫描与详情随绘制执行
    const lingshu::TuiPageDef* library = lingshu::tui_get_page(lingshu::TuiPageId::library);
    DEBUG_ASSERT_TRUE(library != nullptr && library->draw_ && library->on_key_ &&
                      library->focusable_);
    library->draw_(cvs, ctx, bounds, true);
    DEBUG_EXPECT_TRUE(library->on_key_(0x0101, ctx, bounds, true));   // 下键选择
    DEBUG_EXPECT_TRUE(library->on_key_('r', ctx, bounds, true));      // R 重扫
    DEBUG_EXPECT_FALSE(library->on_key_(27, ctx, bounds, true));      // Esc 交全局
    DEBUG_EXPECT_FALSE(library->on_key_(0x0204, ctx, bounds, true));  // Ctrl+D 不消费
    library->draw_(cvs, ctx, bounds, true);
}

// 画布指定区域文本拼接（用于断言分组标题与字段是否可见）
std::string canvas_region_text(const ui::terminal::canvas& cvs, int x, int y, int w, int h) {
    std::string text;
    for (int row = y; row < y + h; ++row) {
        for (int col = x; col < x + w; ++col) {
            const char32_t ch = cvs.get_cell(col, row).character;
            if (ch >= 0x20 && ch < 0x7F) {
                text.push_back(static_cast<char>(ch));
            } else if (ch > 0x7F) {
                text += ui::terminal::text_utils::encode_utf8(ch);
            }
        }
        text.push_back('\n');
    }
    return text;
}

// LM Studio 分组表覆盖 11 键且无重复，默认全展开，中文标签与参考图一致
DEBUG_TEST(lingshu_tui_settings, lmstudio_param_groups_cover_eleven_keys) {
    const std::vector<lingshu::SettingsParamGroupDef>& groups =
        lingshu::settings_param_groups();
    DEBUG_EXPECT_EQ(groups.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(groups[0].title_, std::string("Context and Offload"));
    DEBUG_EXPECT_EQ(groups[1].title_, std::string("Advanced"));
    DEBUG_EXPECT_TRUE(groups[2].title_.find("Guardrails") != std::string::npos);
    std::vector<std::string> flattened;
    for (const lingshu::SettingsParamGroupDef& group : groups) {
        for (const std::string& key : group.keys_) {
            flattened.push_back(key);
        }
    }
    DEBUG_EXPECT_EQ(flattened.size(), lingshu::settings_param_key_order().size());
    for (const std::string& key : lingshu::settings_param_key_order()) {
        DEBUG_EXPECT_EQ(std::count(flattened.begin(), flattened.end(), key), 1);
    }
    const std::vector<bool> collapsed = lingshu::settings_default_collapsed();
    DEBUG_EXPECT_EQ(collapsed.size(), groups.size());
    for (bool folded : collapsed) {
        DEBUG_EXPECT_FALSE(folded);
    }
    DEBUG_EXPECT_EQ(lingshu::settings_param_label("thread_count"),
                    std::string("CPU 线程池大小"));
    DEBUG_EXPECT_EQ(lingshu::settings_param_label("n_batch"),
                    std::string("评估批处理大小"));
    DEBUG_EXPECT_EQ(lingshu::settings_param_label("mlock"),
                    std::string("保持模型在内存中"));
}

// 展示行：分组标题 / 左标签右值 / ON-OFF / 来源标记 / 折叠态与滚动高度协同
DEBUG_TEST(lingshu_tui_settings, grouped_display_lines_fold_and_toggle) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_display");
    std::vector<std::string> warnings;
    std::vector<lingshu::SettingsParamRow> rows =
        lingshu::settings_param_rows(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(rows.size(), static_cast<std::size_t>(11));
    for (lingshu::SettingsParamRow& row : rows) {
        if (row.key_ == "context_length") {
            row.source_ = lingshu::SettingsParamSource::config;
            row.value_ = "8192";
            row.note_ = "兜底告警";
        }
        if (row.key_ == "mlock") {
            row.value_ = "1";
        }
        if (row.key_ == "flash_attn") {
            row.value_ = "0";
        }
    }
    const std::vector<bool> collapsed = lingshu::settings_default_collapsed();
    const std::vector<lingshu::SettingsDisplayLine> lines =
        lingshu::settings_display_lines(rows, collapsed);
    DEBUG_EXPECT_EQ(lines.size(), static_cast<std::size_t>(15));  // 3 标题 + 11 参数 + 1 只读提示
    int headers = 0;
    int params = 0;
    int notes = 0;
    for (const lingshu::SettingsDisplayLine& line : lines) {
        if (line.kind_ == lingshu::SettingsDisplayKind::group_header) {
            ++headers;
            DEBUG_EXPECT_TRUE(line.expanded_);
        } else if (line.kind_ == lingshu::SettingsDisplayKind::param) {
            ++params;
            DEBUG_EXPECT_TRUE(line.expanded_);
            DEBUG_EXPECT_TRUE(line.label_.find('(') != std::string::npos);
            if (line.label_.find("(mlock)") != std::string::npos) {
                DEBUG_EXPECT_EQ(line.value_, std::string("ON"));
            }
            if (line.label_.find("(flash_attn)") != std::string::npos) {
                DEBUG_EXPECT_EQ(line.value_, std::string("OFF"));
            }
            if (line.label_.find("(context_length)") != std::string::npos) {
                DEBUG_EXPECT_EQ(line.value_, std::string("8192"));
                DEBUG_EXPECT_EQ(line.note_, std::string("[config兜底]"));
            }
        } else {
            ++notes;
            DEBUG_EXPECT_TRUE(line.label_.find("只读") != std::string::npos);
            DEBUG_EXPECT_TRUE(line.label_.find("未接入") != std::string::npos);
        }
    }
    DEBUG_EXPECT_EQ(headers, 3);
    DEBUG_EXPECT_EQ(params, 11);
    DEBUG_EXPECT_EQ(notes, 1);

    // 折叠 Advanced（5 键）：展示行减少 5 行，标题 expanded_=false，字段隐藏
    std::vector<bool> folded = collapsed;
    folded[1] = true;
    const std::vector<lingshu::SettingsDisplayLine> folded_lines =
        lingshu::settings_display_lines(rows, folded);
    DEBUG_EXPECT_EQ(folded_lines.size(), lines.size() - 5);
    bool advanced_title = false;
    bool mlock_visible = false;
    for (const lingshu::SettingsDisplayLine& line : folded_lines) {
        if (line.kind_ == lingshu::SettingsDisplayKind::group_header && line.group_ == 1) {
            advanced_title = true;
            DEBUG_EXPECT_FALSE(line.expanded_);
        }
        if (line.label_.find("(mlock)") != std::string::npos) {
            mlock_visible = true;
        }
    }
    DEBUG_EXPECT_TRUE(advanced_title);
    DEBUG_EXPECT_FALSE(mlock_visible);

    // 滚动高度与折叠行数协同：同一口径 settings_max_scroll
    DEBUG_EXPECT_EQ(lingshu::settings_param_visible_height(20), 16);
    DEBUG_EXPECT_EQ(lingshu::settings_param_max_scroll(static_cast<int>(lines.size()), 20), 0);
    DEBUG_EXPECT_EQ(lingshu::settings_param_max_scroll(30, 20), 14);
    DEBUG_EXPECT_TRUE(lingshu::settings_param_max_scroll(
                          static_cast<int>(folded_lines.size()), 8) <
                      lingshu::settings_param_max_scroll(static_cast<int>(lines.size()), 8));
}

// llama 与全局卡片展示行：Runtime / Engines & Frameworks 与 General / Hardware / Guardrails
DEBUG_TEST(lingshu_tui_settings, lmstudio_llama_and_global_cards) {
    std::vector<lingshu::LlamaReleaseRow> releases;
    lingshu::LlamaReleaseRow first;
    first.tag_name_ = "b4831";
    first.published_at_ = "2026-12-20T00:00:00Z";
    first.asset_count_ = 3;
    releases.push_back(first);
    lingshu::LlamaReleaseRow second;
    second.tag_name_ = "b4832";
    second.published_at_ = "-";
    second.prerelease_ = true;
    releases.push_back(second);

    std::vector<std::string> llama_lines =
        lingshu::settings_llama_card_lines(releases, "已加载 2 条版本");
    const std::string llama_text = [&] {
        std::string joined;
        for (const std::string& line : llama_lines) {
            joined += line + "\n";
        }
        return joined;
    }();
    DEBUG_EXPECT_TRUE(llama_text.find("Runtime") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("Engines & Frameworks") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("b4831") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("2026-12-20T00:00:00Z") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("附件 3") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("预发布") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("Ctrl+D") != std::string::npos);
    DEBUG_EXPECT_TRUE(llama_text.find("已加载 2 条版本") != std::string::npos);
    const std::vector<std::string> empty_llama =
        lingshu::settings_llama_card_lines({}, "未加载");
    DEBUG_EXPECT_TRUE(empty_llama.back().find("Ctrl+D") != std::string::npos);

    lingshu::LingshuConfig cfg;
    cfg.port = 8765;
    cfg.models_dir = "C:/models";
    cfg.llama_backend = "vk";
    cfg.jit = true;
    cfg.model_ttl = 60;
    cfg.cache_ttl = 120;
    cfg.v1_auth = true;
    cfg.kv_cache_budget_bytes = 3221225472ULL;
    cfg.context_budget_tokens = 8192;
    cfg.external_memory_control = false;
    cfg.warnings.push_back("测试告警");
    const std::vector<std::string> global_lines = lingshu::settings_global_card_lines(cfg);
    std::string global_text;
    for (const std::string& line : global_lines) {
        global_text += line + "\n";
    }
    DEBUG_EXPECT_TRUE(global_text.find("General") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("Hardware") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("Guardrails") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("(port): 8765") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("(models_dir): C:/models") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("(llama_backend): vk") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("jit: ON") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("model_ttl: 60") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("cache_ttl: 120") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("v1_auth: ON") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("external_memory_control: OFF") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("3221225472") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("context_budget_tokens(全局兜底): 8192") !=
                      std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("测试告警") != std::string::npos);
    DEBUG_EXPECT_TRUE(global_text.find("只读") != std::string::npos);
}

// 分组交互：Enter 与鼠标点击折展分组、字段 Enter 进编辑、空格开关生效且校验链不变
DEBUG_TEST(lingshu_tui_settings, grouped_fold_key_mouse_and_edit) {
    const fs::path dir = make_test_dir("lingshu_tui_settings_grouped_interaction");
    ui::terminal::canvas cvs(100, 24);
    lingshu::TuiContext ctx;
    ctx.exe_dir_ = lingshu::to_utf8(dir);
    ctx.port_ = 8765;
    // 与生产一致：draw 收内容区内区，mouse / key 收含边框的内容区矩形
    const ui::terminal::rect bounds{0, 0, 100, 24};
    const ui::terminal::rect inner{1, 1, 98, 22};
    const lingshu::TuiSettingsLayout layout = lingshu::tui_settings_layout(inner);
    const ui::terminal::rect content_inner{layout.content_.x + 1, layout.content_.y + 1,
                                           layout.content_.width - 2,
                                           layout.content_.height - 2};
    auto body_text = [&cvs, &content_inner]() {
        return canvas_region_text(cvs, content_inner.x, content_inner.y + 2,
                                  content_inner.width, content_inner.height - 4);
    };
    const lingshu::TuiPageDef* page =
        lingshu::tui_get_page(lingshu::TuiPageId::settings);
    DEBUG_ASSERT_TRUE(page != nullptr && page->draw_ && page->on_key_ && page->on_mouse_);

    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("Context and Offload") != std::string::npos);
    DEBUG_EXPECT_TRUE(body_text().find("context_length") != std::string::npos);

    // 鼠标单击设置界面导航项（General），再单击内容区分组标题折叠/展开
    ui::terminal::terminal_mouse_event mouse;
    mouse.type = ui::terminal::terminal_mouse_event::kind::press;
    mouse.button = 1;
    mouse.x = layout.nav_.x + 3;
    mouse.y = layout.nav_.y + 1;
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    mouse.x = content_inner.x + 4;
    mouse.y = content_inner.y + 2;
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("context_length") == std::string::npos);
    DEBUG_EXPECT_TRUE(body_text().find("Advanced") != std::string::npos);
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("context_length") != std::string::npos);

    // Enter 在分组标题上折叠，再单击展开；move 悬浮与滚轮保持可用
    DEBUG_EXPECT_TRUE(page->on_key_(13, ctx, bounds, true));
    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("context_length") == std::string::npos);
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    mouse.type = ui::terminal::terminal_mouse_event::kind::move;
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    mouse.type = ui::terminal::terminal_mouse_event::kind::wheel;
    mouse.wheel_delta = -120;
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    mouse.wheel_delta = 120;
    DEBUG_EXPECT_TRUE(page->on_mouse_(mouse, ctx, bounds, true));
    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("context_length") != std::string::npos);

    // 输入模型名 m1 并确认（model= 口径）
    DEBUG_EXPECT_TRUE(page->on_key_(9, ctx, bounds, true));  // Tab 到模型区
    DEBUG_EXPECT_TRUE(page->on_key_('m', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_('1', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_(13, ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_(9, ctx, bounds, true));  // Tab 回列表区
    DEBUG_EXPECT_TRUE(page->on_key_(0x0105, ctx, bounds, true));  // Home 回分组标题

    // 走到 Advanced / mlock（索引 8）：空格切 0/1 并写 params.json
    for (int i = 0; i < 8; ++i) {
        DEBUG_EXPECT_TRUE(page->on_key_(0x0101, ctx, bounds, true));
    }
    DEBUG_EXPECT_TRUE(page->on_key_(' ', ctx, bounds, true));
    page->draw_(cvs, ctx, inner, true);
    DEBUG_EXPECT_TRUE(body_text().find("ON") != std::string::npos);
    std::vector<std::string> warnings;
    const std::map<std::string, std::string> params =
        lingshu::load_model_params(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(params.at("mlock"), std::string("1"));

    // Enter 进入字段编辑：非法值拒绝且留在编辑态，Esc 取消后数字键与 Ctrl+D 交全局
    DEBUG_EXPECT_TRUE(page->on_key_(13, ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_('a', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_('b', ctx, bounds, true));
    DEBUG_EXPECT_TRUE(page->on_key_(13, ctx, bounds, true));
    const std::map<std::string, std::string> after_bad =
        lingshu::load_model_params(dir, "m1", warnings);
    DEBUG_EXPECT_EQ(after_bad.at("mlock"), std::string("1"));
    DEBUG_EXPECT_TRUE(page->on_key_(27, ctx, bounds, true));  // 取消编辑
    DEBUG_EXPECT_FALSE(page->on_key_(27, ctx, bounds, true)); // 交全局回导航
    DEBUG_EXPECT_FALSE(page->on_key_('3', ctx, bounds, true));
    DEBUG_EXPECT_FALSE(page->on_key_(0x0204, ctx, bounds, true));
}

// ===== 设置界面导航与具体内容（设置1-3 构型） =====
DEBUG_TEST(lingshu_tui_settings, settings_nav_and_layout) {
    const auto& items = lingshu::settings_nav_items();
    DEBUG_EXPECT_EQ(items.size(), static_cast<std::size_t>(10));
    DEBUG_EXPECT_EQ(lingshu::settings_nav_selectable_count(), 9);
    DEBUG_EXPECT_EQ(items[0].label_, std::string("General"));
    DEBUG_EXPECT_EQ(items[7].label_, std::string("System"));
    DEBUG_EXPECT_TRUE(items[7].header_);
    DEBUG_EXPECT_EQ(items[8].label_, std::string("Runtime"));
    DEBUG_EXPECT_EQ(items[9].label_, std::string("Hardware"));
    DEBUG_EXPECT_EQ(lingshu::settings_nav_title(0), std::string("General"));
    DEBUG_EXPECT_EQ(lingshu::settings_nav_title(7), std::string("Runtime"));
    DEBUG_EXPECT_EQ(lingshu::settings_nav_title(8), std::string("Hardware"));
    DEBUG_EXPECT_FALSE(lingshu::settings_info_section_lines(1).empty());

    const auto layout = lingshu::tui_settings_layout({1, 1, 98, 22});
    DEBUG_EXPECT_TRUE(layout.nav_.width >= 10);
    DEBUG_EXPECT_EQ(layout.content_.x, layout.nav_.x + layout.nav_.width + 1);
    DEBUG_EXPECT_EQ(layout.nav_.width + 1 + layout.content_.width, 98);
    DEBUG_EXPECT_EQ(layout.nav_.height, 22);
    DEBUG_EXPECT_EQ(layout.content_.height, 22);
}

// ===== 单模型详情对齐三张单模型设置图片 =====
DEBUG_TEST(lingshu_tui_settings, library_detail_tabs_and_fields) {
    const std::vector<std::string> tabs = lingshu::library_detail_tabs();
    DEBUG_EXPECT_EQ(tabs.size(), static_cast<std::size_t>(3));
    DEBUG_EXPECT_EQ(tabs[0], std::string("Info"));
    DEBUG_EXPECT_EQ(tabs[1], std::string("Load"));
    DEBUG_EXPECT_EQ(tabs[2], std::string("Inference"));

    lingshu::InstalledModel model;
    model.name = "bartowski/MiMo-V2.6-Distill-Qwen-9B";
    model.dir_utf8 = "C:/models/bartowski/MiMo-V2.6-Distill-Qwen-9B";
    lingshu::ModelFixedParams fixed;
    fixed.gguf = "MiMo-V2.6-Distill-Qwen-9B-IQ2_M.gguf";
    fixed.max_context_length = 4096;
    const auto fields = lingshu::library_detail_fields(model, fixed, true, "");
    auto find_field = [&fields](const std::string& key) -> std::string {
        for (const auto& f : fields) {
            if (f.first == key) return f.second;
        }
        return std::string();
    };
    DEBUG_EXPECT_EQ(find_field("Model"), model.name);
    DEBUG_EXPECT_EQ(find_field("File"), fixed.gguf);
    DEBUG_EXPECT_EQ(find_field("Format"), std::string("GGUF"));
    DEBUG_EXPECT_EQ(find_field("Quantization"), std::string("IQ2_M"));
    DEBUG_EXPECT_EQ(find_field("Domain"), std::string("4k"));
    DEBUG_EXPECT_FALSE(find_field("Arch").empty());

    const std::map<std::string, std::string> params = {
        {"context_length", "4096"}, {"gpu_layers", "32"}, {"thread_count", "1"},
        {"n_batch", "1024"}, {"offload_kv_to_gpu", "1"}, {"kv_cache_type", "f16"},
        {"mlock", "0"}};
    const auto load_fields = lingshu::library_load_tab_fields(params);
    auto find_load = [&load_fields](const std::string& key) -> std::string {
        for (const auto& f : load_fields) {
            if (f.first == key) return f.second;
        }
        return std::string();
    };
    DEBUG_EXPECT_EQ(find_load("CPU 线程池大小"), std::string("1"));
    DEBUG_EXPECT_EQ(find_load("评估批处理大小"), std::string("1024"));
    DEBUG_EXPECT_EQ(find_load("将 KV 缓存卸载到 GPU 内存"), std::string("ON"));
    DEBUG_EXPECT_EQ(find_load("保持模型在内存中"), std::string("OFF"));
    DEBUG_EXPECT_EQ(find_load("种子"), std::string("随机种子"));

    const auto infer_fields = lingshu::library_inference_tab_fields();
    bool has_top_k = false;
    for (const auto& f : infer_fields) {
        if (f.first == "Top K 采样" && f.second.find("40") != std::string::npos) {
            has_top_k = true;
        }
    }
    DEBUG_EXPECT_TRUE(has_top_k);
}

// ===== 模型库双击三选一弹窗 =====
DEBUG_TEST(lingshu_tui_settings, model_action_popup) {
    using lingshu::TuiModelActionChoice;
    using lingshu::TuiKeyResult;
    lingshu::tui_model_action_close();
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_take_confirm() == TuiModelActionChoice::none);
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_handle_key('1') == TuiKeyResult::ignored);

    lingshu::tui_model_action_open("owner/demo");
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_popup().open_);
    DEBUG_EXPECT_EQ(lingshu::tui_model_action_popup().model_, std::string("owner/demo"));
    ui::terminal::canvas cvs(80, 24);
    lingshu::tui_model_action_draw(cvs, 80, 24);
    DEBUG_EXPECT_TRUE(cvs.get_cell(0, 0).background == ui::terminal::colors::opencode::bg);

    // 选项 1：加载
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_handle_key('1') == TuiKeyResult::consumed);
    DEBUG_EXPECT_FALSE(lingshu::tui_model_action_popup().open_);
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_take_confirm() == TuiModelActionChoice::load);

    // 选项 2：应用于对话（方向键 + Enter）
    lingshu::tui_model_action_open("owner/demo");
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_handle_key(0x0101) == TuiKeyResult::consumed);
    DEBUG_EXPECT_EQ(lingshu::tui_model_action_popup().selected_, 1);
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_handle_key(13) == TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_take_confirm() ==
                      TuiModelActionChoice::apply_to_chat);

    // 选项 3：返回
    lingshu::tui_model_action_open("owner/demo");
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_handle_key('3') == TuiKeyResult::consumed);
    DEBUG_EXPECT_TRUE(lingshu::tui_model_action_take_confirm() == TuiModelActionChoice::back);
    lingshu::tui_model_action_close();
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}