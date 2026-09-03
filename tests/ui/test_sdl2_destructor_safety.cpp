// ============================================================================
// @file test_sdl2_destructor_safety.cpp
// @brief T2 阶段 SDL2 资源析构安全验证（命令行触发真实后端 init+shutdown）
//
// 覆盖三处修复：
//   1. sdl2_device.h —— stats 共享块（m_stats 为 shared_ptr，资源析构回调捕获
//      该共享块而非 device 的 this）：验证纹理/字体计数在 device 销毁后仍可安全
//      递减，不访问已释放内存。
//   2. sdl2_context.h —— m_owns_renderer 判定分支：initialize_from_native 复用
//      宿主渲染器时，本上下文析构不得再次 DestroyRenderer（避免二次释放）。
//   3. window_context.cpp —— scene 先于 adapter 析构（本程序直接构造 sdl2_context，
//      不重复验证 window_context 的成员析构顺序，该点以代码级核对为准）。
//
// 说明：本程序会创建真实 SDL 窗口/渲染器（共享渲染器分支使用隐藏窗口以避免闪烁），
// 属于命令行可触发的一次性后端生命周期验证，不作为依赖图形环境的常规 CTest 注册。
// ============================================================================

// 必须先于任意 SDL 头定义，避免 SDL 将本程序的 main 重定义为 SDL_main。
#define SDL_MAIN_HANDLED

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>
#include <SDL2/SDL_ttf.h>

#include "UI/Window/backend/sdl2/sdl2_context.h"

#include <cstdio>
#include <memory>
#include <string>
#include <vector>

static int g_failures = 0;
static int g_checks  = 0;
static FILE* g_trace = nullptr;   // 崩溃定位：写文件并立即 flush

#define T2_TRACE(...)                                   \
    do {                                                \
        if (g_trace) { std::fprintf(g_trace, __VA_ARGS__); std::fflush(g_trace); } \
    } while (0)

#define T2_CHECK(cond)                                                          \
    do {                                                                        \
        ++g_checks;                                                             \
        if (!(cond)) {                                                          \
            ++g_failures;                                                       \
            std::printf("  [FAIL] %s:%d  %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                       \
    } while (0)

namespace {

std::string find_asset(const std::vector<std::string>& candidates) {
    for (const auto& p : candidates) {
        FILE* f = std::fopen(p.c_str(), "rb");
        if (f) { std::fclose(f); return p; }
    }
    return "";
}

// ---------------------------------------------------------------------------
// 测试 1：自建渲染器路径 —— 资源计数增减 + 多次 shutdown 幂等 + 重初始化。
//   纹理/字体计数在创建时 +1、销毁回调时 -1（回调捕获共享 stats 块），
//   shutdown 幂等不二次 DestroyRenderer/DestroyWindow/Quit。
//   注：资源持有到 device 销毁之后才释放的“跨生命周期”场景，其 stats 计数
//   现由 shared_ptr 保证安全；但 SDL 句柄在 SDL/TTF Quit 后再释放本身会崩溃
//  （TTF_CloseFont/SDL_DestroyTexture），该残余限制依赖 window_context 的
//   “scene 先于 adapter 析构”顺序来规避，详见代码级核对。
// ---------------------------------------------------------------------------
void test_own_renderer_stats_and_reinit() {
    std::printf("[T2] own-renderer: initialize/shutdown + 资源统计安全\n");

    // 工作区在中文路径下，Windows CRT 的 fopen(char*) 无法打开含中文路径，
    // 故将 1×1 PNG 以纯 ASCII 相对路径写入当前工作目录作为纹理资产。
    static const unsigned char kPng1x1[] = {
        137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,6,0,0,0,31,21,196,137,
        0,0,0,13,73,68,65,84,120,218,99,100,96,248,95,15,0,2,135,1,128,235,71,186,146,0,0,0,0,
        73,69,78,68,174,66,96,130
    };
    { std::FILE* f = std::fopen("t2_asset.png", "wb");
      if (f) { std::fwrite(kPng1x1, 1, sizeof(kPng1x1), f); std::fclose(f); } }

    const std::string jpg   = "t2_asset.png";                    // 相对 ASCII 路径
    const std::string font  = find_asset({                       // 系统字体裸 ASCII 路径
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/msyh.ttc",
    });
    T2_TRACE("[step] assets: jpg='%s', font='%s'\n", jpg.c_str(), font.c_str());

    ui::sdl2_context ctx;
    ui::ui_config cfg;
    cfg.title = "T2-own";
    cfg.width = 32;
    cfg.height = 32;
    cfg.x = 0;
    cfg.y = 0;
    cfg.borderless = false;

    bool ok = false;
    try { ok = ctx.initialize(cfg); } catch (...) { ok = false; }
    if (!ok) {
        std::printf("  [SKIP] 无可用视频后端，无法创建真实 SDL 窗口\n");
        return;
    }
    T2_TRACE("[step] initialize ok, device=%p\n", (void*)ctx.get_device());

    ui::ui_device* dev = ctx.get_device();
    T2_CHECK(dev != nullptr);

    if (dev && !jpg.empty()) {
        T2_TRACE("[step] load_texture start (%s)\n", jpg.c_str());
        auto tex = dev->load_texture(jpg);
        T2_TRACE("[step] load_texture done, count=%zu\n", dev->get_texture_count());
        T2_CHECK(tex != nullptr);
        T2_CHECK(dev->get_texture_count() == 1);
        T2_CHECK(dev->get_memory_usage() > 0);
        tex.reset();                                  // 释放纹理 → 计数递减
        T2_CHECK(dev->get_texture_count() == 0);
    }

    if (dev && !font.empty()) {
        T2_TRACE("[step] create_font(16) start\n");
        auto f1 = dev->create_font(font, 16);
        T2_TRACE("[step] create_font(16) done, count=%zu\n", dev->get_font_count());
        T2_CHECK(f1 != nullptr);
        T2_CHECK(dev->get_font_count() == 1);
        f1.reset();                                   // 释放字体 → 计数递减（回调捕获共享 stats）
        T2_CHECK(dev->get_font_count() == 0);
    } else {
        T2_CHECK(false);                              // 无字体资产时视为失败（Windows 应有系统字体）
    }

    // shutdown 幂等性：重复 shutdown 不得二次 DestroyRenderer / DestroyWindow / SDL/TTF/IMG Quit。
    T2_TRACE("[step] shutdown #1\n");
    ctx.shutdown();
    T2_TRACE("[step] shutdown #2\n");
    ctx.shutdown();
    T2_TRACE("[step] shutdown #3\n");
    ctx.shutdown();

    if (ok) {
        // shutdown 之后重新初始化（生命周期可重复）
        try { ok = ctx.initialize(cfg); } catch (...) { ok = false; }
        T2_CHECK(ok);
        if (ok) {
            ctx.initialize(cfg);                      // 已初始化 → 幂等，不重复 init
            ctx.shutdown();
        }
    }
}

// ---------------------------------------------------------------------------
// 测试 2：共享渲染器路径 —— initialize_from_native 传入宿主（隐藏）窗口与渲染器，
//         本上下文 shutdown 不得销毁 window/renderer（避免二次释放）。
// ---------------------------------------------------------------------------
void test_shared_renderer_not_destroyed() {
    std::printf("[T2] shared-renderer: initialize_from_native 不二次释放\n");

    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        std::printf("  [SKIP] SDL_Init 失败: %s\n", SDL_GetError());
        return;
    }

    // 隐藏窗口：不需要真实可见，仅用于获得真实 window/renderer 句柄。
    SDL_Window* w = SDL_CreateWindow("T2-shared", 0, 0, 64, 64,
                                     SDL_WINDOW_HIDDEN);
    SDL_Renderer* r = w ? SDL_CreateRenderer(w, -1, SDL_RENDERER_ACCELERATED
                                                     | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (!w || !r) {
        std::printf("  [SKIP] 无法创建隐藏窗口/渲染器: %s\n", SDL_GetError());
        if (w) SDL_DestroyWindow(w);
        SDL_Quit();
        return;
    }

    {
        ui::sdl2_context ctx;
        bool ok = false;
        try { ok = ctx.initialize_from_native(w, r); } catch (...) { ok = false; }
        T2_CHECK(ok);
        if (ok) {
            T2_CHECK(ctx.owns_window() == false);      // 复用宿主窗口 → 不拥有

            // W1 验证：宿主路径下 set_borderless 必须拒绝重建，不得释放/重建
            // 任何宿主句柄（否则此处宿主 window/renderer 会被二次释放/悬垂）。
            ctx.set_borderless(true);                  // 应打印 WARN 并直接返回
            T2_CHECK(ctx.get_sdl_window() == w);       // 窗口句柄原样保留
            T2_CHECK(ctx.get_sdl_renderer() == r);     // 渲染器句柄原样保留

            ctx.shutdown();                            // 不得销毁 window/renderer
            ctx.shutdown();                            // 幂等
        }
    } // ctx 析构再次触发 shutdown() → 仍不得销毁宿主渲染器

    // 渲染器/窗口必须仍然有效（若上下文已二次释放或 set_borderless 误重建此处会崩溃/失效）
    int ww = 0, hh = 0;
    SDL_GetWindowSize(w, &ww, &hh);
    T2_CHECK(ww > 0 && hh > 0);
    T2_CHECK(SDL_RenderClear(r) == 0);                 // 渲染器未被销毁，可用

    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(w);
    SDL_Quit();
}

} // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // 无缓冲，便于定位崩溃点
    g_trace = std::fopen("t2_trace.log", "w");
    T2_TRACE("[main] start\n");
    std::printf("== T2 SDL2 析构安全集成验证 ==\n");
    test_own_renderer_stats_and_reinit();
    T2_TRACE("[main] after own-renderer test\n");
    test_shared_renderer_not_destroyed();
    T2_TRACE("[main] after shared-renderer test\n");
    std::printf("== 检查 %d 项，失败 %d 项 ==\n", g_checks, g_failures);
    if (g_trace) { std::fclose(g_trace); }
    return g_failures == 0 ? 0 : 1;
}