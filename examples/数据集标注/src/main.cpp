// ============================================================================
// @file main.cpp
// @brief 数据集标注工具 · 程序入口
// ----------------------------------------------------------------------------
// 构建：cmake --build build --target dataset_annotator
// 运行：build/bin/<配置>/数据集标注/dataset_annotator.exe [图片目录]
// 支持命令行传入图片目录直接打开（UTF-8，Windows 下由宽字符命令行转换）。
// ============================================================================

#include "app.h"

#include <SDL2/SDL.h>

#include <string>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
    #include <shellapi.h>
    #pragma comment(lib, "shell32.lib")

static std::string get_startup_folder_utf8() {
    int argc_w = 0;
    LPWSTR* argv_w = CommandLineToArgvW(GetCommandLineW(), &argc_w);
    std::string out;
    if (argv_w && argc_w > 1) {
        int n = WideCharToMultiByte(CP_UTF8, 0, argv_w[1], -1, nullptr, 0, nullptr, nullptr);
        if (n > 1) {
            out.resize(n - 1);
            WideCharToMultiByte(CP_UTF8, 0, argv_w[1], -1, out.data(), n, nullptr, nullptr);
        }
    }
    if (argv_w) LocalFree(argv_w);
    return out;
}
#else
static std::string get_startup_folder_utf8(int argc, char** argv) {
    return argc > 1 ? std::string(argv[1]) : std::string();
}
#endif

int main(int argc, char* argv[]) {
#ifdef _WIN32
    (void)argc;
    (void)argv;
    std::string startup = get_startup_folder_utf8();
#else
    std::string startup = get_startup_folder_utf8(argc, argv);
#endif

    ui_anno::app app;
    if (!app.initialize(startup.empty() ? nullptr : startup.c_str())) {
        SDL_Log("数据集标注工具：初始化失败");
        return 1;
    }
    app.run();
    return 0;
}
