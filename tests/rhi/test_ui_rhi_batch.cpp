// ==============================================================================
// test_ui_rhi_batch.cpp —— rhi_ui_renderer 批处理 × 裁剪 / 圆角填充 回归测试
//
// 覆盖两个根因级缺陷（T4 修复轮/审查轮实测定性，本轮修根因）：
//
//   缺陷 A「攒批 + flush 时套 scissor」：渲染器把绘制指令攒批、flush 时才真正
//     提交，flush 会套用**当时**的 scissor。后果：在 push_scissor 之前本应画到
//     更大区域的内容（典型：面板背景 quad）随之后的 draw_text 一起被裁掉。
//     → 本 exe 用例 draws_before_push_keep_outer_scissor 断言语义契约；
//       「跨 scissor 边界的绘制不被误裁」的出图面在 test_ui_rhi_batch_gl。
//
//   缺陷 B「圆角填充」：圆角矩形填充实现有问题，填充区大面积不上墨，调用方只好
//     补 draw_rect 底衬（property_grid 工具栏、dropdown 弹层）。渲染器侧的真因是
//     SDF 片元的覆盖率方向写反（内部 dist<0 被 smoothstep 夹成 0 ⇒ alpha=0），
//     几何回退路径则是矩形互相重叠（半透明填充被叠画两遍）。
//     → 本 exe 用例 rounded_tiles_disjoint_and_area_matches 断言覆盖率与不重叠；
//       圆角像素覆盖率的出图面在 test_ui_rhi_batch_gl。
//
// 口径（不得误读）：
//   1. 本可执行程序只含 2 条用例（上面两条），均为纯几何/语义断言、不依赖 GL，
//      任何环境都真跑 ⇒ main 末尾汇总行的分母 k_case_total = 2、分子恒 0。
//      （真空跑计数在本 exe 不会触发，该行仅作自描述，不得据此宣称 GL 出图面已覆盖。）
//   2. 需要真实 GL 上下文（GLFW 隐藏窗口 + FBO 离屏读回）的 2 条出图用例在独立
//      可执行程序 test_ui_rhi_batch_gl（test_ui_rhi_batch_gl.cpp），无 GL 时
//      真空跑 PASS 并由**那边**累计计数、打印汇总行。两 exe 的汇总行各管各的用例，
//      判覆盖时分别读取：只抄 `[  PASSED  ]` 会高估覆盖度，N=0 才是真跑。
//   3. 像素断言用**定量**阈值（覆盖率百分比 / 通道差），不依赖肉眼观感。
// ==============================================================================

// 顺序约束：GL/GLEW 头必须先于其它 GL 头；glew_init.h 自身用 std::string 却不引入
// <string> ⇒ 标准头必须在前。
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <debug/test.hpp>

#include "UI/Window/backend/rhi/rhi_ui_renderer.h"
#include "UI/Window/core/ui_types.h"

// 纯几何真值（生产路径与测试共用同一份实现，避免"测试另写一套逻辑"的假绿）
#include "../../src/UI/rhi/ui_rhi_draw_state.h"

namespace {

using namespace ui;

constexpr int k_case_total = 2;    // 本可执行程序用例总数（语义契约 + 圆角几何，
                                   // 均不依赖 GL）；GL 出图用例在 test_ui_rhi_batch_gl
int g_vacuous_case_count = 0;      // 因环境未就绪而提前返回的用例数（累积，本 exe 恒 0）

// ── 用例 3 用的记录式渲染器：只记「每条绘制归属哪个 scissor」，
//    用于在无 GL 环境下断言记录期语义契约 ──
struct recorded_draw {
    enum class kind { rect, rounded } k;
    rect r;
    rect scissor;          // 记录这条绘制时**生效**的裁剪
};

class recording_renderer : public ui_renderer {
public:
    std::vector<recorded_draw> draws;
    std::vector<rect> scissors;        // 裁剪栈（记录期快照）
    rect viewport{0, 0, 800, 600};

    void set_blend_mode(blend_mode) override {}
    void draw_rect(const rect& r, const color&, const color&, int) override {
        draws.push_back({recorded_draw::kind::rect, r, current_scissor()});
    }
    void draw_text(const std::string&, const point&, ui_font*, const color&) override {}
    void draw_texture(ui_texture*, const rect&, const rect*, const color&) override {}
    void draw_image(ui_texture*, const rect&, ui_scale_mode, float, const color&) override {}
    void draw_line(const point&, const point&, const color&, int) override {}
    void draw_circle(const point&, int, const color&, const color&) override {}
    void draw_path(const std::vector<point>&, const color&, int) override {}
    void draw_rounded_rect(const rect& r, int, const color&, const color&, int) override {
        draws.push_back({recorded_draw::kind::rounded, r, current_scissor()});
    }
    void draw_shadow(const rect&, int, const color&, int, int) override {}
    void draw_gradient_rect(const rect&, const color&, const color&,
                            const color&, const color&) override {}
    void begin_batch() override {}
    void end_batch() override {}
    void flush() override {}
    size_t get_draw_call_count() const override { return draws.size(); }
    size_t get_vertex_count() const override { return draws.size() * 4; }
    void reset_stats() override { draws.clear(); }
    void push_scissor(const rect& r) override {
        scissors.push_back(ui::rhi_detail::nested_scissor(
            scissors.empty() ? nullptr : &scissors.back(), r));
    }
    void pop_scissor() override { if (!scissors.empty()) scissors.pop_back(); }
    rect get_current_scissor() const override {
        return ui::rhi_detail::effective_scissor(
            scissors.empty() ? nullptr : &scissors.back(), viewport);
    }

private:
    rect current_scissor() const { return get_current_scissor(); }
};

// rect 没有 ostream 适配，DEBUG_EXPECT_EQ 无法直接比较 —— 逐分量断言
#define EXPECT_RECT_EQ(actual, expected)                                        \
    do {                                                                        \
        const rect _ra = (actual);                                              \
        const rect _re = (expected);                                            \
        DEBUG_EXPECT_EQ(_ra.x, _re.x);                                          \
        DEBUG_EXPECT_EQ(_ra.y, _re.y);                                          \
        DEBUG_EXPECT_EQ(_ra.width, _re.width);                                  \
        DEBUG_EXPECT_EQ(_ra.height, _re.height);                                \
    } while (0)

// ==============================================================================
// 用例 3（无 GL）：记录期裁剪语义契约
//
// 断言：进入 push_scissor 之前记录的绘制，其归属裁剪**必须**仍是更大的外层裁剪，
// 而不是被之后 push 的裁剪覆盖。这正是缺陷 A 的语义面——旧实现里所有顶点共享
// flush 时刻的那一个 scissor，控件层无法表达「这条要画到外框」。
// ==============================================================================
DEBUG_TEST(ui_rhi_batch, draws_before_push_keep_outer_scissor) {
    recording_renderer r;
    const rect panel(100, 100, 200, 200);
    const rect content(100, 100, 200, 120);      // 行区比面板矮

    r.draw_rect(panel, color::white(), color::transparent(), 0);   // 面板底：应归视口
    r.push_scissor(content);
    r.draw_rect(rect(100, 100, 10, 10), color::white(), color::transparent(), 0);  // 行内：应归 content
    r.pop_scissor();
    r.draw_rect(rect(100, 400, 10, 10), color::white(), color::transparent(), 0);  // 弹出后：回到视口

    DEBUG_EXPECT_EQ(r.draws.size(), static_cast<size_t>(3));
    if (r.draws.size() != 3) return;

    // ① 面板底未被之后的 content 裁剪吞掉 —— 缺陷 A 的核心断言
    EXPECT_RECT_EQ(r.draws[0].scissor, r.viewport);
    // ② 行内绘制确实归属 content
    EXPECT_RECT_EQ(r.draws[1].scissor, content);
    // ③ pop 之后回到视口
    EXPECT_RECT_EQ(r.draws[2].scissor, r.viewport);

    // ④ 嵌套 push 只能更小：子裁剪放大请求被父级求交拦截
    r.reset_stats();
    r.push_scissor(rect(50, 50, 60, 60));
    r.push_scissor(rect(0, 0, 400, 400));     // 故意给出比父级大的矩形
    EXPECT_RECT_EQ(r.get_current_scissor(), rect(50, 50, 60, 60));
    r.pop_scissor();
    r.pop_scissor();
}

// ==============================================================================
// 用例 5（无 GL）：圆角矩形几何 —— 瓦片两两不相交 + 面积与解析真值一致
//
// 旧实现的「中央竖条」与「顶部/底部横条」完全重叠（半透明填充会被叠画两遍）。
// 这里用面积与相交判定把「不重叠」与「覆盖率≈解析面积」钉死。
// （2026-11-29 修复轮更正：旧注释「且角扇与矩形之间留缝 ⇒ 角部/边中部缺墨」经
//   质量轮 Python 忠实复刻证伪 —— 旧几何栅格覆盖率 99.95% ≈ 解析面积，与新实现
//   同值；按钮缺墨真因是 SDF 片元覆盖率方向写反，见 ui_sdf_shader.md §5.1。
//   ③ 的覆盖率断言保留为几何不变量守卫。）
// ==============================================================================
DEBUG_TEST(ui_rhi_batch, rounded_tiles_disjoint_and_area_matches) {
    const rect r(10, 20, 93, 26);      // 与工具栏按钮同量级（实测 93x26）
    const int radius = 6;
    const auto t = ui::rhi_detail::make_rounded_tiles(r, radius);
    DEBUG_EXPECT_TRUE(t.valid);
    DEBUG_EXPECT_EQ(t.radius, radius);

    const rect tiles[5] = {t.center, t.top, t.bottom, t.left, t.right};

    // ① 5 块瓦片两两不相交（旧实现的 center 与 top/bottom 面积完全重叠）
    for (int i = 0; i < 5; ++i) {
        for (int j = i + 1; j < 5; ++j) {
            const bool hit = tiles[i].intersects(tiles[j]);
            if (hit) {
                std::cout << "[圆角] 瓦片 " << i << " 与 " << j << " 相交: ("
                          << tiles[i].x << "," << tiles[i].y << ","
                          << tiles[i].width << "x" << tiles[i].height << ") vs ("
                          << tiles[j].x << "," << tiles[j].y << ","
                          << tiles[j].width << "x" << tiles[j].height << ")\n";
            }
            DEBUG_EXPECT_FALSE(hit);
        }
    }

    // ② 5 块瓦片面积之和 = (w-2r)*(h-2r) + 2r*(w-2r) + 2r*(h-2r)
    //    = w*h - 4r^2（圆角矩形的"十字"部分，四个 1/4 圆盘另计 = pi*r^2）
    long tile_area = 0;
    for (const rect& tr : tiles) {
        if (tr.width > 0 && tr.height > 0) tile_area += static_cast<long>(tr.width) * tr.height;
    }
    const long expect_tile_area =
        static_cast<long>(r.width) * r.height - 4L * radius * radius;
    DEBUG_EXPECT_EQ(tile_area, expect_tile_area);

    // ③ 覆盖率：栅格化点覆盖 vs 解析面积，误差必须很小（旧实现会明显偏小）
    int inside = 0;
    for (int y = r.y; y < r.y + r.height; ++y) {
        for (int x = r.x; x < r.x + r.width; ++x) {
            if (ui::rhi_detail::rounded_rect_contains(r, radius,
                    static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f)) {
                ++inside;
            }
        }
    }
    const double raster = static_cast<double>(inside);
    const double analytic = ui::rhi_detail::rounded_rect_area(r, radius);
    const double err = (analytic > 0.0) ? (raster / analytic) : 0.0;
    std::cout << "[圆角] 覆盖率 raster=" << raster << " analytic=" << analytic
              << " ratio=" << err << "\n";
    // 栅格半像素采样的误差应在 2% 内
    DEBUG_EXPECT_GE(err, 0.98);
    DEBUG_EXPECT_LE(err, 1.02);

    // ④ 四角必须真的被切掉：角点 (x, y) 不得落在形状内
    DEBUG_EXPECT_FALSE(ui::rhi_detail::rounded_rect_contains(r, radius,
        static_cast<float>(r.x) + 0.5f, static_cast<float>(r.y) + 0.5f));
    DEBUG_EXPECT_FALSE(ui::rhi_detail::rounded_rect_contains(r, radius,
        static_cast<float>(r.x + r.width) - 0.5f, static_cast<float>(r.y) + 0.5f));
    // ⑤ 中心与边中点必须在形状内
    DEBUG_EXPECT_TRUE(ui::rhi_detail::rounded_rect_contains(r, radius,
        static_cast<float>(r.x + r.width / 2), static_cast<float>(r.y + r.height / 2)));
    DEBUG_EXPECT_TRUE(ui::rhi_detail::rounded_rect_contains(r, radius,
        static_cast<float>(r.x + r.width / 2), static_cast<float>(r.y) + 0.5f));

    // ⑥ 分段数不低于修复前的固定值 8（观感不回退）
    DEBUG_EXPECT_GE(ui::rhi_detail::corner_segment_count(radius), 8);
    DEBUG_EXPECT_GE(ui::rhi_detail::corner_segment_count(2), 8);
    DEBUG_EXPECT_LE(ui::rhi_detail::corner_segment_count(2000), 24);
}

} // namespace

// ==============================================================================
// 需要真实 GL 上下文 + 离屏 FBO 的 2 条出图用例放在独立可执行程序
// test_ui_rhi_batch_gl（test_ui_rhi_batch_gl.cpp）：它们直接引入 GL/GLEW 头，
// 与上面纯几何用例（生产路径共用逻辑）编译要求不同。本 exe 因此只有 2 条用例，
// main 末尾汇总行的分母 k_case_total = 2 即此（2026-11-29 修复轮 P3-f 更正，
// 早前误记 5 —— 把兄弟 exe 的用例也算了进来）。
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();

    // 真空跑自描述汇总：N = 因环境未就绪而提前返回的用例数
    std::cout << "[rhi 批处理/圆角] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 部分用例未真跑；N=0 ⇒ 全部真跑）" << std::endl;
    return rc;
}
