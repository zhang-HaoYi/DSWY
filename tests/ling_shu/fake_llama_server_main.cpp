/**
 * @file fake_llama_server_main.cpp
 * @brief 进程级 llama-server 桩入口（测试夹具可执行，不注册 CTest）
 *
 * 用途（T6 端到端人工验证）：真机 llama-server.exe 因缺 ggml/llama/mtmd DLL
 * 无法运行（0xC0000135），把本夹具的编译产物改名/复制为
 * <ling_shu 输出目录>/bin/llama-server.exe 后，后端 v1 的 jit 拉起链
 * （LlamaServer::start -> --host/--port argv -> wait_ready 轮询 /health）就能
 * 走通，于是 ling_shu --run 可以在无真机 llama 的机器上完成
 * 「拉起后端 -> v1 真流式 -> 多轮 -> 退出收尾」的全链路验证。
 *
 * 行为：解析 --port N（后端 argv 形如 --model X --host 127.0.0.1 --port N ...），
 * 在该端口起 FakeLlamaServer（/health 200 + /v1/chat/completions chunked SSE），
 * 然后常驻直到被后端停止（后端 shutdown_path 为空，走强杀兜底，属预期路径）。
 * 端口缺失或绑定失败即以非 0 退出，LlamaServer::wait_ready 会据此报
 * 「子进程已退出」，链路照常给出明确错误。
 *
 * 先例：tests/ai/tool/CMakeLists.txt 的 test_tool_exe_fixture（fixture 可执行，
 * 不是测试用例）。
 */

#include <chrono>
#include <cstdint>
#include <string>
#include <thread>

#include "fake_llama_server.h"

namespace {

/// 从 argv 取 --port 的值（0 = 未给或非法）
std::uint16_t port_from_args(int argc, char* argv[]) {
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string key = argv[i] != nullptr ? argv[i] : "";
        if (key != "--port") {
            continue;
        }
        try {
            const std::string value = argv[i + 1] != nullptr ? argv[i + 1] : "";
            const int parsed = std::stoi(value);
            if (parsed > 0 && parsed <= 65535) {
                return static_cast<std::uint16_t>(parsed);
            }
        } catch (...) {
            return 0;  // 非法值按未给处理
        }
    }
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::uint16_t port = port_from_args(argc, argv);
    if (port == 0) {
        return 2;  // 后端必须显式给端口，桩不自作主张选端口
    }
    lingshu::test::FakeLlamaServer server;
    if (!server.Start(port)) {
        return 3;  // 端口被占用或权限不足
    }
    // 常驻服务：等后端强停（析构与 join 由进程终止统一兜底）
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}
