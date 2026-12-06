/// @file test_lingshu_run.cpp
/// @brief --run 启动计划与纯函数件单元测试（debug::test 框架，T7）
///
/// 覆盖方案 §6 T7 质量门里可离线钉住的部分（**不拉 llama-server、不读 stdin**，
/// 集成/端到端留给质量轮与 T8 手工验收）：
/// - build_server_extra_args：8 键齐全时的 argv 内容与顺序、mlock 0/1、
///   非法值跳过且不产生半截参数
/// - pick_llama_port：8765 必被拒、显式合法端口原样返回、未给时 8081.. 且可 bind
/// - classify_user_line：exit/EXIT/ quit / /bye 退出、空与纯空白忽略、其余 prompt
/// - extract_stream_delta：choices delta 形态的 content/reasoning_content/finish_reason、
///   [DONE] 与非法 JSON/空串/非对象不抛
/// - 模型定位口径与 scan_installed_models 一致（两层 发布者/模型 结构）
/// - 闸门退出码映射 0/1/2/3 + 不存在的模型目录 -> input_valid=false -> 退 2
/// - RunRegistry 与 --run 的登记契约（token/PID 双通道命中 + token 删除后不再命中）
/// - CLI：--run 互斥组与操作数校验、--port 同现规则、8765 拒绝

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "cli/cli_options.h"
#include "cli/cli_parser.h"
#include "commands/model_inventory.h"
#include "commands/model_resolve.h"
#include "commands/run_plan.h"
#include "roles/cleanup_guard.h"
#include "config/path_text.h"
#include "registry/run_registry.h"
#include "resource/resource_gate.h"

namespace fs = std::filesystem;

namespace {

fs::path make_test_dir(const std::string& name) {
    const fs::path dir = fs::temp_directory_path() / fs::path(name);
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

/// 8 个运行参数键齐全（与 runtime_param_defaults 同口径）
std::map<std::string, std::string> full_params() {
    return {
        {"context_length", "8192"}, {"gpu_layers", "16"},   {"thread_count", "6"},
        {"n_batch", "256"},         {"mlock", "1"},         {"offload_kv_to_gpu", "0"},
        {"flash_attn", "1"},        {"kv_cache_type", "q8_0"},
    };
}

/// 在 argv 里找 flag 的值（找不到返回空串）
std::string arg_value(const std::vector<std::string>& argv, const std::string& flag) {
    for (std::size_t i = 0; i + 1 < argv.size(); ++i) {
        if (argv[i] == flag) return argv[i + 1];
    }
    return std::string();
}

/// argv 里是否含某开关
bool has_flag(const std::vector<std::string>& argv, const std::string& flag) {
    for (const std::string& item : argv) {
        if (item == flag) return true;
    }
    return false;
}

/// 写一个极小 gguf 占位文件（本用例只关心文件名与存在性，不解析元数据）
void write_placeholder_gguf(const fs::path& path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.put('G');
    out.put('G');
    out.put('U');
    out.put('F');
}

}  // namespace

// ---------------------------------------------------------------- argv 映射

// 8 键齐全：开关名与取值正确，顺序稳定（ctx -> gpu -> threads -> batch -> mlock
// -> kv offload -> flash attn -> cache type）
DEBUG_TEST(lingshu_run, build_extra_args_full_order) {
    const std::vector<std::string> argv =
        lingshu::build_server_extra_args(full_params());

    DEBUG_EXPECT_EQ(arg_value(argv, "--ctx-size"), std::string("8192"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--n-gpu-layers"), std::string("16"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--threads"), std::string("6"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--batch-size"), std::string("256"));
    DEBUG_EXPECT_TRUE(has_flag(argv, "--mlock"));
    DEBUG_EXPECT_TRUE(has_flag(argv, "--no-kv-offload"));
    DEBUG_EXPECT_TRUE(has_flag(argv, "--flash-attn"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--cache-type-k"), std::string("q8_0"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--cache-type-v"), std::string("q8_0"));

    // 顺序稳定：按位置逐项断言（不做集合比较）
    const std::vector<std::string> expected = {
        "--ctx-size", "8192",       "--n-gpu-layers", "16",
        "--threads",  "6",          "--batch-size",   "256",
        "--mlock",    "--no-kv-offload", "--flash-attn",
        "--cache-type-k", "q8_0",   "--cache-type-v", "q8_0",
    };
    DEBUG_EXPECT_EQ(argv.size(), expected.size());
    for (std::size_t i = 0; i < expected.size() && i < argv.size(); ++i) {
        DEBUG_EXPECT_STREQ(argv[i].c_str(), expected[i].c_str());
    }
}

// mlock=1 加标志、mlock=0 不加；flash_attn 同构；offload_kv_to_gpu=1 不加关闭开关
DEBUG_TEST(lingshu_run, build_extra_args_boolean_flags) {
    std::map<std::string, std::string> params = full_params();
    params["mlock"] = "0";
    params["flash_attn"] = "0";
    params["offload_kv_to_gpu"] = "1";

    const std::vector<std::string> argv = lingshu::build_server_extra_args(params);
    DEBUG_EXPECT_FALSE(has_flag(argv, "--mlock"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--flash-attn"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--no-kv-offload"));
    // 其余键不受影响
    DEBUG_EXPECT_EQ(arg_value(argv, "--ctx-size"), std::string("8192"));
    DEBUG_EXPECT_EQ(arg_value(argv, "--cache-type-k"), std::string("q8_0"));
}

// gpu_layers=-1（全部卸载）映射为远超层数的整数；0 原样
DEBUG_TEST(lingshu_run, build_extra_args_gpu_layers_extremes) {
    std::map<std::string, std::string> params = full_params();
    params["gpu_layers"] = "-1";
    const std::vector<std::string> all_gpu = lingshu::build_server_extra_args(params);
    DEBUG_EXPECT_EQ(arg_value(all_gpu, "--n-gpu-layers"), std::string("999"));

    params["gpu_layers"] = "0";
    const std::vector<std::string> none_gpu = lingshu::build_server_extra_args(params);
    DEBUG_EXPECT_EQ(arg_value(none_gpu, "--n-gpu-layers"), std::string("0"));
}

// 非法值（空串/非数字/越界/cache type 不在白名单）逐个跳过，且不产生半截参数
DEBUG_TEST(lingshu_run, build_extra_args_skips_invalid) {
    std::map<std::string, std::string> params = full_params();
    params["context_length"] = "abc";     // 非数字
    params["gpu_layers"] = "";            // 空串
    params["thread_count"] = "0";         // 越界（下限 1）
    params["n_batch"] = "999999999";      // 越界（上限 65536）
    params["kv_cache_type"] = "weird";    // 不在白名单

    const std::vector<std::string> argv = lingshu::build_server_extra_args(params);
    DEBUG_EXPECT_FALSE(has_flag(argv, "--ctx-size"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--n-gpu-layers"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--threads"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--batch-size"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--cache-type-k"));
    DEBUG_EXPECT_FALSE(has_flag(argv, "--cache-type-v"));
    // 开关与取值必须成对出现：任何以 -- 开头的数值开关后面都不该是另一个开关
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (argv[i] == "--ctx-size" || argv[i] == "--n-gpu-layers" ||
            argv[i] == "--threads" || argv[i] == "--batch-size" ||
            argv[i] == "--cache-type-k" || argv[i] == "--cache-type-v") {
            DEBUG_EXPECT_TRUE(i + 1 < argv.size());
            if (i + 1 < argv.size()) {
                DEBUG_EXPECT_TRUE(argv[i + 1].rfind("--", 0) != 0);
            }
        }
    }
    // 布尔键仍生效（与数值键互不影响）
    DEBUG_EXPECT_TRUE(has_flag(argv, "--mlock"));
    DEBUG_EXPECT_TRUE(has_flag(argv, "--flash-attn"));
}

// ---------------------------------------------------------------- 端口选择

// 显式 8765 必须被拒绝（返回 0，由上层报错），绝不占用/探测保留端口
DEBUG_TEST(lingshu_run, pick_port_rejects_reserved_8765) {
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(8765), 0);
    // 保留端口连 bind 探测都不允许
    DEBUG_EXPECT_FALSE(lingshu::is_port_bindable(8765));
}

// 显式合法端口原样返回（不做 bind 试探，避免抢占用户即将使用的端口）
DEBUG_TEST(lingshu_run, pick_port_explicit_passthrough) {
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(34567), 34567);
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(1), 1);
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(65535), 65535);
    // 越界一律 0
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(-1), 0);
    DEBUG_EXPECT_EQ(lingshu::pick_llama_port(70000), 0);
}

// 未给端口：从 8081 起选，跳过 8765，且返回值确实可 bind
DEBUG_TEST(lingshu_run, pick_port_auto_from_8081) {
    const int port = lingshu::pick_llama_port(0);
    DEBUG_EXPECT_TRUE(port != 0);
    DEBUG_EXPECT_TRUE(port >= lingshu::kFirstAutoLlamaPort);
    DEBUG_EXPECT_TRUE(port <= 65535);
    DEBUG_EXPECT_TRUE(port != lingshu::kReservedLlamaPort);
    // 用它 bind 一次验证可绑，然后立即释放（pick_llama_port 本身不长期占端口）
    DEBUG_EXPECT_TRUE(lingshu::is_port_bindable(port));
}

// ---------------------------------------------------------------- 输入分类

DEBUG_TEST(lingshu_run, classify_user_line) {
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("exit") == lingshu::UserLineKind::quit);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("EXIT") == lingshu::UserLineKind::quit);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line(" quit ") == lingshu::UserLineKind::quit);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("/bye") == lingshu::UserLineKind::quit);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("Quit\r") == lingshu::UserLineKind::quit);

    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("") == lingshu::UserLineKind::ignore);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("   ") == lingshu::UserLineKind::ignore);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("\t \r") == lingshu::UserLineKind::ignore);

    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("你好") == lingshu::UserLineKind::prompt);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("exit now") ==
                      lingshu::UserLineKind::prompt);
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("exiting") == lingshu::UserLineKind::prompt);
    // 中文内容不得被误判（UTF-8 字节不参与 ASCII 小写化）
    DEBUG_EXPECT_TRUE(lingshu::classify_user_line("退出") == lingshu::UserLineKind::prompt);
}

// ---------------------------------------------------------------- SSE 增量

DEBUG_TEST(lingshu_run, extract_delta_normal) {
    // /v1/chat/completions 的 data 形态：choices[0].delta
    const lingshu::StreamDelta delta = lingshu::extract_stream_delta(
        "{\"choices\":[{\"delta\":{\"content\":\"你\"},\"finish_reason\":null}]}");
    DEBUG_EXPECT_STREQ(delta.content.c_str(), "你");
    DEBUG_EXPECT_FALSE(delta.stop);
    DEBUG_EXPECT_TRUE(delta.reasoning_content.empty());

    // reasoning_content 与 content 分开取，避免思考文字混进正文
    const lingshu::StreamDelta reasoning =
        lingshu::extract_stream_delta(
            "{\"choices\":[{\"delta\":{\"reasoning_content\":\"让我想想\"},"
            "\"finish_reason\":null}]}");
    DEBUG_EXPECT_TRUE(reasoning.content.empty());
    DEBUG_EXPECT_STREQ(reasoning.reasoning_content.c_str(), "让我想想");
    DEBUG_EXPECT_FALSE(reasoning.stop);

    // finish_reason 非空 -> stop=true（content 可为空，常见于 thinking 后的收尾事件）
    const lingshu::StreamDelta stop = lingshu::extract_stream_delta(
        "{\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}");
    DEBUG_EXPECT_TRUE(stop.content.empty());
    DEBUG_EXPECT_TRUE(stop.stop);

    // finish_reason="length" 同样判结束
    const lingshu::StreamDelta length_stop = lingshu::extract_stream_delta(
        "{\"choices\":[{\"delta\":{\"content\":\"\"},\"finish_reason\":\"length\"}]}");
    DEBUG_EXPECT_TRUE(length_stop.stop);

    // 只带 content 的形态（无 finish_reason）也兼容
    const lingshu::StreamDelta only_content = lingshu::extract_stream_delta(
        "{\"choices\":[{\"delta\":{\"content\":\"abc\"}}]}");
    DEBUG_EXPECT_STREQ(only_content.content.c_str(), "abc");
    DEBUG_EXPECT_FALSE(only_content.stop);
}

// 非法 JSON / 空串 / 非对象 / [DONE] 一律空增量且不抛异常
DEBUG_TEST(lingshu_run, extract_delta_invalid_no_throw) {
    const std::vector<std::string> bad = {
        "", "   ", "[DONE]", "not json", "{", "{\"choices\":[{\"delta\":",
        "[]", "\"str\"", "42", "{\"choices\":{}}",
        "{\"choices\":[]}", "{\"choices\":[42]}",
        "{\"choices\":[{\"delta\":42}]}",
    };
    for (const std::string& text : bad) {
        // 不用 DEBUG_EXPECT_NO_THROW：该宏内部是无捕获 lambda，无法引用循环变量，
        // 这里就地 try/catch 并继续断言结果，效果等价（解析失败不得抛）。
        lingshu::StreamDelta delta;
        bool threw = false;
        try {
            delta = lingshu::extract_stream_delta(text);
        } catch (...) {
            threw = true;
        }
        DEBUG_EXPECT_FALSE(threw);
        DEBUG_EXPECT_TRUE(delta.content.empty());
        DEBUG_EXPECT_TRUE(delta.reasoning_content.empty());
        DEBUG_EXPECT_FALSE(delta.stop);
    }
}

// ---------------------------------------------------------------- 模型定位口径

// 两层结构 发布者/模型/x.gguf：resolve_run_model_dir 与 scan_installed_models 同一目录
DEBUG_TEST(lingshu_run, model_dir_matches_inventory) {
    const fs::path root = make_test_dir("lingshu_run_inventory");
    const fs::path model_dir = root / "Qwen" / "Qwen2.5-0.5B";
    std::error_code ec;
    fs::create_directories(model_dir, ec);
    write_placeholder_gguf(model_dir / "qwen2.5-0.5b-q4_k_m.gguf");

    std::vector<lingshu::InstalledModel> models;
    DEBUG_EXPECT_TRUE(lingshu::scan_installed_models(lingshu::to_utf8(root), models));
    DEBUG_EXPECT_EQ(models.size(), 1u);
    if (!models.empty()) {
        DEBUG_EXPECT_STREQ(models.front().name.c_str(), "Qwen/Qwen2.5-0.5B");
        DEBUG_EXPECT_TRUE(models.front().two_level);
    }

    // 复合名命中（与清单目录**同一目录**：比语义等价而不是字面串，
    // 因为复合名路径用 "/" 拼接、清单路径用原生分隔符）
    const fs::path by_composite =
        lingshu::resolve_run_model_dir("Qwen/Qwen2.5-0.5B", lingshu::to_utf8(root));
    DEBUG_EXPECT_FALSE(by_composite.empty());
    std::error_code eq_ec;
    DEBUG_EXPECT_TRUE(fs::equivalent(by_composite, model_dir, eq_ec));
    DEBUG_EXPECT_FALSE(static_cast<bool>(eq_ec));

    // 裸名经清单兜底命中同一目录
    const fs::path by_bare =
        lingshu::resolve_run_model_dir("Qwen2.5-0.5B", lingshu::to_utf8(root));
    DEBUG_EXPECT_STREQ(lingshu::to_utf8(by_bare).c_str(), lingshu::to_utf8(model_dir).c_str());

    // 权重文件定位（优先非 mmproj）
    write_placeholder_gguf(model_dir / "mmproj-model-f16.gguf");
    const std::string gguf = lingshu::find_weight_gguf(model_dir);
    DEBUG_EXPECT_FALSE(gguf.empty());
    const std::string gguf_name = lingshu::to_utf8(lingshu::path_from_utf8(gguf).filename());
    DEBUG_EXPECT_TRUE(gguf_name.rfind("mmproj", 0) != 0);
}

// ---------------------------------------------------------------- 模型定位口径唯一实现

// 口径归一的四种输入形态：复合名（两层）、裸名、含 "/" 但不存在的名、完全不存在名。
// resolve_model_dir 是 --run（run_plan 转发壳）、/api/resource/query（resource_api）、
// --show（command_router）三处共用的唯一实现，这里同时钉住「转发壳 == 唯一实现」。
DEBUG_TEST(lingshu_run, model_resolve_unified_four_forms) {
    const fs::path root = make_test_dir("lingshu_model_resolve_unified");
    const fs::path model_dir = root / "Qwen" / "Qwen2.5-0.5B";
    {
        std::error_code ec;
        fs::create_directories(model_dir, ec);
    }
    write_placeholder_gguf(model_dir / "qwen2.5-0.5b-q4_k_m.gguf");
    const std::string root_utf8 = lingshu::to_utf8(root);

    // 形态 1：两层复合名 → 命中真实目录（唯一实现与 --run 转发壳等价）
    const fs::path composite = lingshu::resolve_model_dir(root_utf8, "Qwen/Qwen2.5-0.5B");
    std::error_code eq_ec;
    DEBUG_EXPECT_TRUE(fs::equivalent(composite, model_dir, eq_ec));
    DEBUG_EXPECT_FALSE(static_cast<bool>(eq_ec));
    const fs::path composite_via_run =
        lingshu::resolve_run_model_dir("Qwen/Qwen2.5-0.5B", root_utf8);
    DEBUG_EXPECT_STREQ(lingshu::to_utf8(composite_via_run).c_str(),
                       lingshu::to_utf8(composite).c_str());

    // 形态 2：裸名 → 清单兜底按裸末段命中同一目录
    const fs::path bare = lingshu::resolve_model_dir(root_utf8, "Qwen2.5-0.5B");
    DEBUG_EXPECT_TRUE(fs::equivalent(bare, model_dir, eq_ec));
    DEBUG_EXPECT_FALSE(static_cast<bool>(eq_ec));
    DEBUG_EXPECT_STREQ(lingshu::to_utf8(lingshu::resolve_run_model_dir("Qwen2.5-0.5B", root_utf8))
                           .c_str(),
                       lingshu::to_utf8(bare).c_str());

    // 形态 3：含 "/" 但不存在 → 返回构造出的候选路径（**非空**，且该路径不存在）
    const fs::path ghost = lingshu::resolve_model_dir(root_utf8, "NoOrg/NoModel");
    DEBUG_EXPECT_FALSE(ghost.empty());
    DEBUG_EXPECT_FALSE(fs::exists(ghost, eq_ec) && !eq_ec);
    DEBUG_EXPECT_STREQ(lingshu::to_utf8(lingshu::resolve_run_model_dir("NoOrg/NoModel", root_utf8))
                           .c_str(),
                       lingshu::to_utf8(ghost).c_str());

    // 形态 4：裸名且不存在 → 无 "/" 走清单兜底未命中，仍返回 direct 候选（非空、不存在）
    const fs::path bare_ghost = lingshu::resolve_model_dir(root_utf8, "NoModelAtAll");
    DEBUG_EXPECT_FALSE(bare_ghost.empty());
    DEBUG_EXPECT_FALSE(fs::exists(bare_ghost, eq_ec) && !eq_ec);

    // 边界：畸形名（"." / ".." 由 model_dir_name 归一为空）绝不退化成 models_dir 根目录，
    // 否则 resource_api 的 handle_query 会把「空模型名」当成合法模型目录放行。
    DEBUG_EXPECT_TRUE(lingshu::resolve_model_dir(root_utf8, ".").empty());
    DEBUG_EXPECT_TRUE(lingshu::resolve_model_dir(root_utf8, "..").empty());
    DEBUG_EXPECT_TRUE(lingshu::resolve_model_dir(root_utf8, "").empty());
    // 空 models_dir 同样返回空（不构造相对路径）
    DEBUG_EXPECT_TRUE(lingshu::resolve_model_dir("", "Qwen/Qwen2.5-0.5B").empty());
}

// mmproj 低危：目录里只有视觉投影文件时不得当主权重返回，启动计划须退 1 且原因明确
DEBUG_TEST(lingshu_run, mmproj_only_dir_rejects_as_missing_weight) {
    const fs::path root = make_test_dir("lingshu_mmproj_only");
    const fs::path model_dir = root / "vision" / "clip-only";
    {
        std::error_code ec;
        fs::create_directories(model_dir, ec);
    }
    write_placeholder_gguf(model_dir / "mmproj-model-f16.gguf");

    // 纯函数层：返回空 + only_mmproj=true
    bool only_mmproj = false;
    const std::string gguf = lingshu::find_weight_gguf(model_dir, &only_mmproj);
    DEBUG_EXPECT_TRUE(gguf.empty());
    DEBUG_EXPECT_TRUE(only_mmproj);

    // 默认参数形态（出参缺省）同样返回空，不能悄悄退化回 candidates.front()
    DEBUG_EXPECT_TRUE(lingshu::find_weight_gguf(model_dir).empty());

    // 启动计划层：退 1，原因点明只找到 mmproj
    int exit_code = 0;
    std::string error;
    const lingshu::RunLaunchPlan plan = lingshu::build_run_launch_plan(
        "vision/clip-only", lingshu::to_utf8(root), full_params(), 0, exit_code, error);
    DEBUG_EXPECT_EQ(exit_code, 1);
    DEBUG_EXPECT_TRUE(plan.gguf_path.empty());
    DEBUG_EXPECT_TRUE(error.find("mmproj") != std::string::npos);
    DEBUG_EXPECT_TRUE(error.find("缺少主权重") != std::string::npos);
}

// 不存在的模型：启动计划退 1 且给出中文原因（前置校验必须先于拉起）
DEBUG_TEST(lingshu_run, build_plan_rejects_missing_model) {    const fs::path root = make_test_dir("lingshu_run_missing");
    int exit_code = 0;
    std::string error;
    const lingshu::RunLaunchPlan plan = lingshu::build_run_launch_plan(
        "NoSuchModel", lingshu::to_utf8(root), full_params(), 0, exit_code, error);
    DEBUG_EXPECT_EQ(exit_code, 1);
    DEBUG_EXPECT_FALSE(error.empty());
    DEBUG_EXPECT_TRUE(error.find("模型未找到") != std::string::npos);
    DEBUG_EXPECT_TRUE(plan.gguf_path.empty());
    DEBUG_EXPECT_EQ(plan.llama_port, 0);
}

// 启动计划明确拒绝 8765（参数类错误退 2，文案点明保留端口）
DEBUG_TEST(lingshu_run, build_plan_rejects_reserved_port) {
    const fs::path root = make_test_dir("lingshu_run_reserved_port");
    const fs::path model_dir = root / "local" / "demo";
    std::error_code ec;
    fs::create_directories(model_dir, ec);
    write_placeholder_gguf(model_dir / "demo.gguf");

    int exit_code = 0;
    std::string error;
    const lingshu::RunLaunchPlan plan = lingshu::build_run_launch_plan(
        "local/demo", lingshu::to_utf8(root), full_params(), 8765, exit_code, error);
    DEBUG_EXPECT_EQ(exit_code, 2);
    DEBUG_EXPECT_EQ(plan.llama_port, 0);
    DEBUG_EXPECT_TRUE(error.find("8765") != std::string::npos);
}

// 正常路径：目录 + gguf + 端口 + argv 一次装配到位
DEBUG_TEST(lingshu_run, build_plan_success) {
    const fs::path root = make_test_dir("lingshu_run_plan_ok");
    const fs::path model_dir = root / "local" / "demo";
    std::error_code ec;
    fs::create_directories(model_dir, ec);
    write_placeholder_gguf(model_dir / "demo-q4.gguf");

    int exit_code = 42;  // 非 0 初值：成功时必须被清 0
    std::string error = "should be cleared";
    const lingshu::RunLaunchPlan plan = lingshu::build_run_launch_plan(
        "local/demo", lingshu::to_utf8(root), full_params(), 34999, exit_code, error);
    DEBUG_EXPECT_EQ(exit_code, 0);
    DEBUG_EXPECT_TRUE(error.empty());
    DEBUG_EXPECT_STREQ(plan.model.c_str(), "local/demo");
    DEBUG_EXPECT_EQ(plan.llama_port, 34999);
    DEBUG_EXPECT_FALSE(plan.gguf_path.empty());
    DEBUG_EXPECT_TRUE(plan.gguf_path.find("demo-q4.gguf") != std::string::npos);
    DEBUG_EXPECT_TRUE(!plan.extra_args.empty());
    DEBUG_EXPECT_EQ(arg_value(plan.extra_args, "--ctx-size"), std::string("8192"));
}

// ---------------------------------------------------------------- 闸门映射

// gate_exit_code 的 0/1/2/3 映射（C3 退出码矩阵）
DEBUG_TEST(lingshu_run, gate_exit_code_mapping) {
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(lingshu::GateStatus::ok), 0);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(lingshu::GateStatus::rejected), 1);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(lingshu::GateStatus::invalid_input), 2);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(lingshu::GateStatus::probe_error), 3);
}

// 不存在的模型目录：predict_requirement 标 input_valid=false，判定 invalid_input -> 退 2
DEBUG_TEST(lingshu_run, gate_invalid_path_exit_two) {
    const fs::path missing =
        fs::temp_directory_path() / "lingshu_run_no_such_model_dir_zzz";
    std::string error;
    const lingshu::ResourceRequirement req =
        lingshu::predict_requirement(missing, full_params(), error);
    DEBUG_EXPECT_FALSE(req.input_valid);
    DEBUG_EXPECT_FALSE(error.empty());

    const lingshu::GateDecision decision = lingshu::can_load(req);
    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 2);
    DEBUG_EXPECT_TRUE(decision.reason.find("模型路径无效") != std::string::npos);
}

// 极小内存快照 + 真实 gguf：拒绝 -> 退 1（--run 的 rejected 分支同一条映射）
DEBUG_TEST(lingshu_run, gate_rejected_exit_one) {
    const fs::path dir = make_test_dir("lingshu_run_gate_rejected");
    const fs::path gguf = dir / "w.gguf";
    write_placeholder_gguf(gguf);
    // 填充到 8 MiB 让需求非零
    {
        std::error_code ec;
        fs::resize_file(gguf, 8ULL * 1024ULL * 1024ULL, ec);
    }

    std::string error;
    const lingshu::ResourceRequirement req =
        lingshu::predict_requirement(gguf, full_params(), error);
    DEBUG_EXPECT_TRUE(req.input_valid);
    DEBUG_EXPECT_TRUE(req.ram_bytes > 0);

    lingshu::ResourceSnapshot tiny;
    tiny.ram_valid = true;
    tiny.ram_total_bytes = 1ULL * 1024ULL * 1024ULL;
    tiny.ram_available_bytes = 1ULL * 1024ULL * 1024ULL;
    tiny.gpu_available = false;
    lingshu::set_external_snapshot(tiny);
    const lingshu::GateDecision decision = lingshu::can_load(req);
    lingshu::clear_external_snapshot();

    DEBUG_EXPECT_FALSE(decision.allowed);
    DEBUG_EXPECT_EQ(lingshu::gate_exit_code(decision.status), 1);
    DEBUG_EXPECT_TRUE(decision.reason.find("内存不足") != std::string::npos);
}

// ---------------------------------------------------------------- 注册表契约

// /api/resource/release 的定位契约：token 与 PID 双通道命中同一记录；
// 按 token 删除后两通道都不再命中（证明清理无残留）
DEBUG_TEST(lingshu_run, registry_contract_for_release) {
    const fs::path dir = make_test_dir("lingshu_run_registry");
    lingshu::RunRegistry reg(dir / "run_registry.json");

    lingshu::RunRegistryEntry entry;
    entry.run_token = lingshu::RunRegistry::generate_run_token();
    DEBUG_EXPECT_FALSE(entry.run_token.empty());
    entry.model = "Qwen/Qwen2.5-0.5B";
    entry.params = full_params();
    entry.pid = 4321;
    entry.note = "run-session";

    std::string error;
    DEBUG_EXPECT_TRUE(reg.register_entry(entry, error));
    DEBUG_EXPECT_TRUE(error.empty());

    lingshu::RunRegistryEntry by_token;
    DEBUG_EXPECT_TRUE(reg.query_by_token(entry.run_token, by_token));
    DEBUG_EXPECT_STREQ(by_token.model.c_str(), entry.model.c_str());
    DEBUG_EXPECT_EQ(by_token.pid, static_cast<std::int64_t>(4321));
    DEBUG_EXPECT_EQ(by_token.params.size(), full_params().size());

    lingshu::RunRegistryEntry by_pid;
    DEBUG_EXPECT_TRUE(reg.query_by_pid(4321, by_pid));
    DEBUG_EXPECT_STREQ(by_pid.run_token.c_str(), entry.run_token.c_str());

    // 重复 token 登记必须失败（避免同 token 两条记录）
    std::string dup_error;
    DEBUG_EXPECT_FALSE(reg.register_entry(entry, dup_error));
    DEBUG_EXPECT_FALSE(dup_error.empty());

    std::string remove_error;
    DEBUG_EXPECT_TRUE(reg.remove_by_token(entry.run_token, remove_error));
    lingshu::RunRegistryEntry gone;
    DEBUG_EXPECT_FALSE(reg.query_by_token(entry.run_token, gone));
    DEBUG_EXPECT_FALSE(reg.query_by_pid(4321, gone));
    DEBUG_EXPECT_TRUE(reg.list_all().empty());
}

// ---------------------------------------------------------------- CLI 接入

// --run 恰好 1 个操作数；与 --server/--stop/业务命令互斥；--port 同现合法；
// 8765 显式拒绝；--port 单独出现仍退 2（既有规则不放开）
DEBUG_TEST(lingshu_run, cli_run_parse_and_mutex) {
    const lingshu::CliParseResult ok_run = lingshu::parse_cli({"--run", "local/demo"});
    DEBUG_EXPECT_TRUE(ok_run.ok);
    DEBUG_EXPECT_EQ(ok_run.exit_code, 0);
    DEBUG_EXPECT_TRUE(ok_run.options.mode == lingshu::RunMode::cmd_run);
    DEBUG_EXPECT_EQ(ok_run.options.operands.size(), 1u);
    DEBUG_EXPECT_EQ(ok_run.options.port, 0);
    // --run 不是后端业务命令
    DEBUG_EXPECT_STREQ(lingshu::mode_command_name(lingshu::RunMode::cmd_run), "");
    DEBUG_EXPECT_STREQ(lingshu::mode_switch_name(lingshu::RunMode::cmd_run), "--run");

    // 缺操作数 / 多操作数 -> 2
    const lingshu::CliParseResult no_operand = lingshu::parse_cli({"--run"});
    DEBUG_EXPECT_FALSE(no_operand.ok);
    DEBUG_EXPECT_EQ(no_operand.exit_code, 2);

    const lingshu::CliParseResult two_operands =
        lingshu::parse_cli({"--run", "a", "b"});
    DEBUG_EXPECT_FALSE(two_operands.ok);
    DEBUG_EXPECT_EQ(two_operands.exit_code, 2);
    DEBUG_EXPECT_TRUE(two_operands.message.find("恰好 1 个操作数") != std::string::npos);

    // 与 --server / --stop / --list 并存 -> 2
    const lingshu::CliParseResult with_server =
        lingshu::parse_cli({"--run", "m", "--server"});
    DEBUG_EXPECT_FALSE(with_server.ok);
    DEBUG_EXPECT_EQ(with_server.exit_code, 2);

    const lingshu::CliParseResult with_stop = lingshu::parse_cli({"--stop", "--run", "m"});
    DEBUG_EXPECT_FALSE(with_stop.ok);
    DEBUG_EXPECT_EQ(with_stop.exit_code, 2);

    const lingshu::CliParseResult with_list = lingshu::parse_cli({"--run", "m", "--list"});
    DEBUG_EXPECT_FALSE(with_list.ok);
    DEBUG_EXPECT_EQ(with_list.exit_code, 2);

    // --port 与 --run 同现合法，端口落到 options.port
    const lingshu::CliParseResult with_port =
        lingshu::parse_cli({"--run", "m", "--port", "34999"});
    DEBUG_EXPECT_TRUE(with_port.ok);
    DEBUG_EXPECT_TRUE(with_port.options.mode == lingshu::RunMode::cmd_run);
    DEBUG_EXPECT_EQ(with_port.options.port, 34999);

    // 8765 显式拒绝（C6 保留端口）-> 2 且文案点明
    const lingshu::CliParseResult reserved =
        lingshu::parse_cli({"--run", "m", "--port", "8765"});
    DEBUG_EXPECT_FALSE(reserved.ok);
    DEBUG_EXPECT_EQ(reserved.exit_code, 2);
    DEBUG_EXPECT_TRUE(reserved.message.find("8765") != std::string::npos);

    // 越界端口 -> 2
    const lingshu::CliParseResult bad_port =
        lingshu::parse_cli({"--run", "m", "--port", "70000"});
    DEBUG_EXPECT_FALSE(bad_port.ok);
    DEBUG_EXPECT_EQ(bad_port.exit_code, 2);

    // 既有规则不放开：--port 单独出现仍退 2
    const lingshu::CliParseResult port_alone = lingshu::parse_cli({"--port", "9000"});
    DEBUG_EXPECT_FALSE(port_alone.ok);
    DEBUG_EXPECT_EQ(port_alone.exit_code, 2);
    DEBUG_EXPECT_TRUE(port_alone.message.find("--port") != std::string::npos);

    // --server --port 仍合法（回归）
    const lingshu::CliParseResult server_port =
        lingshu::parse_cli({"--server", "--port", "9000"});
    DEBUG_EXPECT_TRUE(server_port.ok);
    DEBUG_EXPECT_TRUE(server_port.options.mode == lingshu::RunMode::server);
    DEBUG_EXPECT_EQ(server_port.options.port, 9000);

    // --help 优先级最高
    const lingshu::CliParseResult with_help = lingshu::parse_cli({"--run", "--help"});
    DEBUG_EXPECT_TRUE(with_help.ok);
    DEBUG_EXPECT_TRUE(with_help.options.mode == lingshu::RunMode::help);
}

// ---------------------------------------------------------------- 退出路径 RAII 收尾

// 非 std::exception 异常穿透时的收尾（T7 遗留项③）：main.cpp 顶层 catch (...) 会
// 绕过 role_run.cpp 里显式的 cleanup()，因此必须靠 scope guard 的析构兜住。
// 这里用一个"会抛 int 的注入步骤"模拟那条路径，断言三条收尾都执行且只执行一次。
DEBUG_TEST(lingshu_run, cleanup_guard_runs_on_unknown_exception) {
    int stop_calls = 0;
    int registry_calls = 0;
    int release_calls = 0;
    bool thrown = false;
    bool observed_after_throw = false;

    try {
        lingshu::CleanupGuard guard([&]() {
            ++stop_calls;      // 模拟 srv.stop()
            ++registry_calls;  // 模拟 remove_by_token
            ++release_calls;   // 模拟 release(requirement)
        });
        DEBUG_EXPECT_TRUE(guard.armed());
        throw 42;  // 非 std::exception：与 main.cpp 的 catch (...) 同一类路径
    } catch (...) {
        thrown = true;
        // 此时 guard 已随栈展开析构：三条收尾都应已执行
        observed_after_throw = (stop_calls == 1 && registry_calls == 1 && release_calls == 1);
    }
    DEBUG_EXPECT_TRUE(thrown);
    DEBUG_EXPECT_TRUE(observed_after_throw);

    // 幂等：显式 fire() 之后再析构不重复执行
    int once = 0;
    {
        lingshu::CleanupGuard guard([&]() { ++once; });
        guard.fire();
        DEBUG_EXPECT_FALSE(guard.armed());
    }
    DEBUG_EXPECT_EQ(once, 1);

    // dismiss() 后析构不执行
    int dismissed = 0;
    {
        lingshu::CleanupGuard guard([&]() { ++dismissed; });
        guard.dismiss();
    }
    DEBUG_EXPECT_EQ(dismissed, 0);

    // 收尾动作自身抛异常：析构必须吞掉（否则 std::terminate），且不会二次执行
    int after_throw_runs = 0;
    {
        lingshu::CleanupGuard guard([&]() {
            ++after_throw_runs;
            throw std::runtime_error("cleanup boom");
        });
    }
    DEBUG_EXPECT_EQ(after_throw_runs, 1);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
