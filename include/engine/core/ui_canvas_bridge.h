#pragma once

// ==============================================================================
// engine/core/ui_canvas_bridge.h —— ui 画布承接通路（游戏引擎基建 r3）
//
// 目标：引擎绘制经 ui 库「自绘画布」（canvas 控件，模式 A set_paint）承接，
// 由 ui 提交直出。验收内容 = 一个不断变换颜色的渐变色三角形。
//
// ── 承接机制（帧时序）──────────────────────────────────────────────────────
//   · create()：sdl2::window（原生窗口 RAII）→ create_opengl_adapter /
//     create_dx12_adapter（owns_window=false）→ window_manager::register_window
//     → scene 挂 canvas（全窗口 bounds）→ set_paint 装模式 A 回调。
//   · 帧循环（run_frames 内部，等价 window_context::render 的拆分版）：
//       begin_frame（GL：make_current + 清屏）→ scene.render →
//       【模式 A 回调立即经 rhi 画三角形并 submit_and_wait；回调尾 GL 截屏
//        （上下文 current、GL_BACK 未换；end_frame 因 ui 批空早退不覆盖，
//         与 end_frame 后截屏等价）】→ end_frame →
//       render_ui（present + swap + done_current）。
//   · canvas 模式 A 不向 ui 批次塞顶点，场景内无其它控件 ⇒ ui 批恒空 ⇒
//     end_frame 早退、不清屏、不覆盖引擎绘制（承接成立的关键）。
//
// ── 与 r2 宿主（context_host）的衔接口径【如实记录】───────────────────────
//   · ui 窗口适配器内部直造 rhi 上下文（不经 context_factory 钩子）⇒
//     is_hosted(adapter 的 context) == false，「注入同一物理 device」的
//     宿主红利不适用于 ui 窗口上下文。
//   · 本桥与宿主的实际关系 = 同进程共存：宿主激活期创建本桥窗口上下文，
//     共存观测计数（coexist_warning_count）与线程违规计数均应为 0
//     （窗口附着上下文 m_owns_window=false，不受无窗口旧路径约束）。
//
// ── 后端口径 ───────────────────────────────────────────────────────────────
//   · opengl：真验证路径——N 帧无错 + glReadPixels 像素证明三角形有内容
//     且逐帧变色 + BMP 截图（首/末帧）。
//   · dx12：历史遗留预存失败——保证「能创建、能提交」（链路级），
//     渲染结果不保证；详见测试内【预存失败】注释。不为 DX12 改动 rhi。
//
// ── 截图数据口径 ───────────────────────────────────────────────────────────
//   · first_capture()/last_capture()：RGBA8，glReadPixels 原始序
//     （y=0 为画面【底】行，与 GL framebuffer 一致）；
//     BMP 写出直用该序（24bpp 自下而上存储 ⇒ 文件正立）。
// ==============================================================================

#include "../../mylib/result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rhi { class context; }   // 仅指针参数，完整类型由实现按需包含

namespace engine::core {

/// 桥接观测面（测试断言与诊断用；命名对齐 engine 既有 camelCase 类型口径）
struct canvasBridgeStats {
    bool     created     = false;   // 窗口/画布链路是否建立
    bool     is_gl       = false;   // true = OpenGL 路径；false = DX12 路径
    int      width       = 0;       // 画布（窗口内容）像素宽
    int      height      = 0;       // 画布像素高
    uint32_t frame_count = 0;       // 已完成的完整帧数（含 ui present）
    uint32_t draw_count  = 0;       // 三角形成功提交次数（submit_and_wait 成功）
    uint32_t error_count = 0;       // 绘制链路错误累计（回调内异常被捕获计数）
};

/// ui 画布承接桥（非拷贝；PIMPL 隔离 SDL/GL/UI 重头，测试 TU 保持普通 main）
class uiCanvasBridge {
public:
    uiCanvasBridge();
    ~uiCanvasBridge();
    uiCanvasBridge(const uiCanvasBridge&) = delete;
    uiCanvasBridge& operator=(const uiCanvasBridge&) = delete;

    /**
     * @brief 创建承接链路：原生窗口 → 适配器 → 注册窗口 → 挂 canvas → 装模式 A 回调
     * @param width   窗口内容宽（画布 bounds = 整窗）
     * @param height  窗口内容高
     * @param backend "opengl" 或 "dx12"
     * @return 成功 = 链路就绪可 run_frames；失败 = 见 message()
     *         （典型失败：GL ICD 不可用 / 无 GPU 环境——调用方可转 vacuous）
     *
     * 窗口创建可能抛 std::runtime_error（sdl2::window GL 上下文失败），
     * 本方法内部捕获并转为失败 result，绝不外抛。
     */
    mylib::result<void> create(uint32_t width, uint32_t height, const std::string& backend);

    /**
     * @brief 跑 n 帧：事件泵 → 更新 → 拆分渲染（截屏窗口在 end_frame 后、present 前）
     * @param frame_count 帧数
     * @param capture_dir GL 路径非空时：首/末帧各写一张 BMP（自动建目录）
     * @param dwell_ms 每帧 present 后驻留毫秒数（0 = 不驻留）。拉长画面在屏
     *        上的可见时长，供肉眼观察逐帧变色动画（渲染本身不加速/减速）
     * @return 成功 = 全部帧完成；失败 = 见 message()
     *
     * 未 create 先调用返回失败。DX12 路径渲染结果不保证（预存失败），
     * 错误计入 stats().error_count 且不中断帧循环。
     */
    mylib::result<void> run_frames(uint32_t frame_count,
                                   const std::string& capture_dir = std::string(),
                                   uint32_t dwell_ms = 0);

    /// 主动清理（幂等；析构亦调用）：关窗（经 window_manager 摘除）+ 释放 rhi 资源
    void shutdown();

    bool is_created() const;
    const canvasBridgeStats& stats() const;

    // ── 截图像素（GL；RGBA8，y=0 为画面底行；无截屏时为空）───────────────
    const std::vector<uint8_t>& first_capture() const;
    const std::vector<uint8_t>& last_capture() const;
    int capture_width() const;
    int capture_height() const;

    /**
     * @brief 本桥窗口的 rhi 上下文指针（宿主衔接判定 is_hosted 用）
     * @return GL = 适配器 gl_context；DX12 / 未创建 = nullptr
     */
    const rhi::context* native_context() const;

private:
    struct impl;
    std::unique_ptr<impl> m_impl;
};

} // namespace engine::core
