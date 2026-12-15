/// @file test_lingshu_noui_gate.cpp
/// @brief T7：run_launcher 的 UI 门桩测试
///
/// 本 TU 为 role_launcher.cpp 的全部外部依赖提供桩（探活命中 healthy，直接走到 UI 门）：
/// - LINGSHU_BUILD_UI=ON：桩 enter_ui_placeholder 计数，验证 no_ui=true 跳过、false 进入。
/// - LINGSHU_BUILD_UI=OFF：不提供 enter_ui_placeholder 桩，验证无 UI 编译无副作用、可链接。
///
/// 同一源文件编两个目标（COMPILE_DEFS 区分），避免依赖真实网络/进程/文件系统。

#include <debug/test.hpp>

#include <cstdint>
#include <filesystem>
#include <string>

#include "config/lingshu_config.h"
#include "roles/frontend_protocol.h"
#include "roles/role_launcher.h"
#include "server/ctl_file.h"

#ifdef LINGSHU_BUILD_UI
#include "ui/ui_placeholder.h"
#endif

// ---- launcher 外部依赖桩：探活命中 healthy，跳过 spawn/wait，直接走到 UI 门 ----
bool lingshu::ctl_usable(const std::filesystem::path&, uint16_t,
                         lingshu::CtlInfo&, std::string&) {
    return false;
}

lingshu::LingshuConfig lingshu::load_config(const std::filesystem::path&) {
    return lingshu::LingshuConfig{};
}

lingshu::health_probe_report lingshu::probe_health(uint16_t, int) {
    lingshu::health_probe_report report;
    report.result = lingshu::health_probe_result::healthy;
    report.detail = "stub healthy";
    return report;
}

bool lingshu::spawn_self_server(uint16_t, std::string&) {
    return true;
}

bool lingshu::wait_until_ready(uint16_t, int, int, std::string&) {
    return true;
}

#ifdef LINGSHU_BUILD_UI
static int g_ui_entered = 0;

void lingshu::enter_ui_placeholder() {
    ++g_ui_entered;
}

// UI 编译链：no_ui=true 拉起后端后跳过 UI 循环；默认进入 UI。
DEBUG_TEST(lingshu_noui_gate, ui_on_no_ui_skips_ui) {
    g_ui_entered = 0;
    lingshu::CliOptions opts;
    opts.no_ui = true;
    DEBUG_EXPECT_EQ(lingshu::run_launcher(opts), 0);
    DEBUG_EXPECT_EQ(g_ui_entered, 0);
}

DEBUG_TEST(lingshu_noui_gate, ui_on_default_enters_ui) {
    g_ui_entered = 0;
    lingshu::CliOptions opts;
    opts.no_ui = false;
    DEBUG_EXPECT_EQ(lingshu::run_launcher(opts), 0);
    DEBUG_EXPECT_EQ(g_ui_entered, 1);
}
#else
// 无 UI 编译链：不提供 enter_ui_placeholder 桩也能链接；no_ui 两态无副作用。
DEBUG_TEST(lingshu_noui_gate, ui_off_no_ui_has_no_side_effect) {
    lingshu::CliOptions opts;
    opts.no_ui = true;
    DEBUG_EXPECT_EQ(lingshu::run_launcher(opts), 0);
    opts.no_ui = false;
    DEBUG_EXPECT_EQ(lingshu::run_launcher(opts), 0);
}
#endif

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
