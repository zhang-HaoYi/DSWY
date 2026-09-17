// ============================================================================
// @file main.cpp
// @brief 灵枢（Ling Shu）· AI 桌面助手示例
// ----------------------------------------------------------------------------
// 界面骨架复刻 examples/灵枢/code.html（软件名以「灵枢」为准，设计稿中
// MiMo Studio 为误写）。数据全部经 include/ling_shu/api.h 服务接口获取，
// 当前为 stub 占位；【AI 接入点】标注位置等待接入推理服务。
//
// 构建：cmake --build build --target example_ling_shu
// 运行：build/bin/<配置>/灵枢/example_ling_shu.exe
// ============================================================================

#include "app.h"
#include <SDL2/SDL.h>

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    ling_shu::app app;
    if (!app.initialize()) {
        SDL_Log("灵枢：初始化失败");
        return 1;
    }
    app.run();
    return 0;
}
