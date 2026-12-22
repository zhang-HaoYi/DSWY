// examples/model/main.cpp
// model 单 exe 入口：无 argv 进入 TUI 顶层菜单；有 argv 转交命令解析器
// （一次性通道，成功 0、参数错误 2，文本直写控制台——TUI 未激活）。
//
// C14 调试层全关（用户裁定）：本入口不声明 MYLIB_V3_PROFILE_DECLARE_LAYER 静态实例、
// 不调用 rhi::debug::debug_layer::enable()、不定义任何强制开宏——Release 构型下
// V3 profile 层 / RHI 调试层 / DX12 原生调试层 / Vulkan validation 四层全关。

#include "cli/command_parser.h"
#include "ui/main_menu.h"

#include "message/print.hpp"
#include "network/network.hpp"
#include "thread/pool.hpp"

int main(int argc, char** argv) {
    // 消息子系统预热（B①，model 侧规避；机制与修法同 tests/ai/test_gpu_backward.cpp
    // 的 T10.4）：首次带 {} 的 LOG 会构造 MES::fmt 的函数局部静态对象（解析器表、
    // 互斥量、初始化标志，见 src/message/format_engine.cpp 的 get_resolver_map /
    // get_mutex / ensure_initialized）。放在此处——main 的第一条语句——先于本进程
    // 在 main 内创建的任何函数局部静态单例（线程池、log_sink、terminal_ui_manager、
    // 训练期 compatible_gpu_manager 等）触发构造，解析器表即为最早构造、退出期最晚
    // 析构；此后这些单例的 atexit 析构若再打 LOG，面对的仍是活表，不会在已销毁的
    // 解析器表上调用而踩 std::bad_function_call → terminate → 0xC0000409。
    // 定性（如实）：已知覆盖 + 未知兜底，不是根修——T10.4 在测试侧以同一机制修过
    // 实测的同族退出期崩溃（崩溃帧见该测试注释）；本入口的 0xC0000409 无栈帧可比对，
    // 无法确证就是这条竞态。根修在库侧 message 静态析构顺序（手册 C6 挂账自
    // 2026-12-01），按用户裁定不立项，此处只做 model 侧规避。
    LOG_INFO("消息子系统预热（静态析构顺序保护）: {}", 1);

    // 初始化网络库（HTTP 下载需要）
    network::network_init net_init;

    // 初始化线程池（自适应硬件核心数）
    auto& pool = thread::get_pool();
    if (!pool.is_initialized()) {
        pool.init();  // 使用默认参数：core_threads = hardware_concurrency()
    }

    if (argc > 1) {
        // 一次性命令模式：不安装日志承接层，文本直写控制台（C4 例外）
        return app::run_command(argc, argv);
    }

    return app::run_tui_session();
}
