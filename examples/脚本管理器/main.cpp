// examples/脚本管理器/main.cpp
// 脚本管理器入口：argv 解析
//   --server : MCP stdio 服务模式（无 UI，见 mcp_server.cpp）
//   其余     : 三区终端客户端界面（见 ui_app.cpp）
//
// 两模式共用数据流：ToolExecutor 构造期扫描 exe 旁 res/tools/，
// 所有对脚本的访问都只经 ToolExecutor::execute / call_word，不绕开 tool 模块。

#include <string>
#include <cstring>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

#include "mcp_server.h"
#include "ui_app.h"

int main(int argc, char* argv[]) {
    bool server_mode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--server") == 0) {
            server_mode = true;
        } else if (std::strcmp(argv[i], "--help") == 0 ||
                   std::strcmp(argv[i], "-h") == 0) {
            // 帮助信息走 stderr，避免污染 stdout（server 模式协议流纪律前置习惯）
            std::string help =
                "脚本管理器 (script-manager)\n"
                "用法:\n"
                "  example_script_manager            启动三区终端客户端\n"
                "  example_script_manager --server   以 MCP stdio 服务运行\n"
                "                                    (newline-delimited JSON-RPC 2.0,\n"
                "                                     stdout 仅协议行, 日志在 stderr)\n";
#if defined(_WIN32)
            _write(2, help.data(), static_cast<unsigned>(help.size()));
#else
            (void)!write(2, help.data(), help.size());
#endif
            return 0;
        }
    }

    if (server_mode) {
        return run_mcp_server();
    }
    return run_ui_app();
}
