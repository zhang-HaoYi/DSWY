#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


/**
 * @file perf_timeline.h
 * @brief 性能时间戳的「总体抽象 + 后端挂载」——rhi debug 层新增顶层设施
 *
 * ## 职责
 *
 * 给上层（v3 执行器性能调试层）提供一个与后端无关的时间戳抽象：
 * 帧起点/帧终点、成对打点（begin_mark/end_mark）、批量取回（collect）。
 * 真实实现由后端在自己的 register_backend() 里经 install_perf_timeline()
 * 幂等挂载到进程级槽位；抽象头本身零后端依赖——只含标准库，绝不把
 * windows.h / d3d12.h / GL 头拖进普通 TU（同 include/rhi/fp16_env.h 的写法：
 * 公共头零后端依赖 + 惰性钩子 + 缓存位）。
 *
 * ## 编译期开关（C1 铁律：关闭态零开销）
 *
 * 定义 DSWY_PERF_PROFILE ⇒ DSWY_PERF_TIMELINE = 1；中立头
 * include/debug/debug_config.hpp 的 DSWY_DEBUG_PROFILE 为真时同样 = 1；
 * 两者都不为真 ⇒ = 0（外部直接定义 DSWY_PERF_TIMELINE 仍是最高优先）。
 * 关闭时整个接口定义消失（不是空函数体）：不留符号、不留字符串、
 * 不留分支——调用方同样必须整段 #if 包起来，见各后端实现头。
 *
 * ## 语义契约（T2 消费方按此编码）
 *
 * - available()  ：false ⇒ 本后端无时间戳，调用方应整段跳过，不得报数。
 * - begin_frame()：帧起点；false ⇒ 本帧不打点（不要继续 begin_mark）。
 * - begin_mark() ：返回 slot 索引；失败返回 k_invalid_slot。
 * - end_mark()   ：关闭该 slot（未配对成功的 slot 在 collect 中被跳过）。
 * - end_frame()  ：帧终点，不取回（不阻塞）。
 * - collect()    ：帧末调用一次，批量取回本帧各 mark；唯一允许阻塞的点。
 * - reset()      ：清空本帧账本（不销毁后端资源）。
 *
 * label 指针由调用方保活（实现只存指针，不复制字符串）。
 *
 * ## 与既有设施的关系（刻意不相关，避免激活死代码）
 *
 * 既有 include/rhi/debug/gpu_timer.h 是 GL 专用（GL_TIME_ELAPSED，硬依赖
 * GL/glew.h，节点内阻塞取值），与「批量取回、后端无关」契约不同，本头既不
 * 复用它也不改它；同样不依赖 debug/resource_tracker、debug/profiler 等本层
 * 既有设施。
 *
 * @see rhi::directx12::dx12_perf_timeline（DX12 真实实现）
 * @see rhi::opengl::gl_perf_timeline / rhi::vulkan::vk_perf_timeline（恒不可用实现位）
 */

// ===== 编译期开关 =====
// 统合登记：DSWY_PERF_TIMELINE 的唯一派生点在 include/debug/debug_config.hpp
// （本头只消费，不再自行定义；避免两套派生在包含顺序下冲突）。
// 派生优先级（见 debug_config.hpp）：外部 DSWY_PERF_TIMELINE / 旧键 MYLIB_PERF_TIMELINE
// 最高 > DSWY_PERF_PROFILE 或旧键 MYLIB_PERF_PROFILE 已定义 > DSWY_DEBUG_PROFILE > 0。
// 相对路径核对：本文件在 include/rhi/debug/ 下，上溯两级到 include/
// ⇒ ../../debug/debug_config.hpp（debug -> rhi -> include）。
//
// 为什么走中立头而不是 AI 头：C6 铁律 rhi 零 AI 依赖。该中立头只有预处理器
// 逻辑（零 include、零类型、零函数），rhi_debug_config.h 已经在用同一条路径。
//
// 关闭态本头整段消失：不留符号、不留字符串、不留分支，
// 这是 rhi 侧自己的 C1 契约，不因多了一个来源而放宽。
#include "../../debug/debug_config.hpp"

#if DSWY_PERF_TIMELINE

#include <atomic>
#include <cstdint>
#include <vector>

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {
namespace debug {

// 单条打点结果
struct timeline_mark {
    const char* label;  // 调用方保活的标签指针（实现不复制）
    double ms;          // GPU 时间轴上的区间耗时（毫秒）
};

// 设备侧时间戳总体抽象（后端挂载点）
class perf_timeline {
public:
    virtual ~perf_timeline() = default;

    virtual bool available() const noexcept = 0;           // false = 本后端无时间戳
    virtual const char* backend_name() const noexcept = 0; // "dx12" / "gl" / "vk" / "none"

    virtual bool begin_frame() noexcept = 0;                       // 帧起点，失败返回 false
    virtual std::uint32_t begin_mark(const char* label) noexcept = 0;  // 返回 slot；失败 k_invalid_slot
    virtual void end_mark(std::uint32_t slot) noexcept = 0;
    virtual bool end_frame() noexcept = 0;                         // 帧终点（还不取回）

    // 批量取回：帧末调用一次，不在节点内阻塞；out 追加本帧各 mark
    virtual void collect(std::vector<timeline_mark>& out) = 0;

    virtual void reset() = 0;

    static constexpr std::uint32_t k_invalid_slot = 0xFFFFFFFFu;
};

// 进程级挂载点（惰性钩子，照 fp16_env.h 形态；缺省 null = 未挂载 = 不可用）
//
// 存储用函数内 static atomic：inline 函数内的 static 局部量在全程序唯一
// （ODR 保证），无需新增 .cpp、无需 dswy_rhi 源列表变更。
namespace detail {

inline std::atomic<perf_timeline*>& perf_timeline_slot() {
    static std::atomic<perf_timeline*> slot{nullptr};
    return slot;
}

} // namespace detail

inline perf_timeline* get_perf_timeline() noexcept {
    return detail::perf_timeline_slot().load(std::memory_order_acquire);
}

// 由后端 register_backend() 幂等调用（重复覆盖为同一实现，无副作用）
inline void install_perf_timeline(perf_timeline* tl) noexcept {
    detail::perf_timeline_slot().store(tl, std::memory_order_release);
}

// ===== 恒不可用实现 =====
// 用途一：无时间戳后端的实现位（GL/VK 当前形态——留挂载点、报不可用、不伪造）。
// 用途二：未知/占位后端（backend_name 缺省 "none"）。
// 行为契约：available()=false、begin_frame()=false、begin_mark()=k_invalid_slot，
// 其余调用安全空转（不抛、不崩、不误报可用）。
class unavailable_perf_timeline : public perf_timeline {
public:
    explicit constexpr unavailable_perf_timeline(const char* name = "none") noexcept
        : name_(name) {}

    bool available() const noexcept override { return false; }
    const char* backend_name() const noexcept override { return name_; }

    bool begin_frame() noexcept override { return false; }
    std::uint32_t begin_mark(const char*) noexcept override { return k_invalid_slot; }
    void end_mark(std::uint32_t) noexcept override {}
    bool end_frame() noexcept override { return false; }
    void collect(std::vector<timeline_mark>&) override {}
    void reset() override {}

private:
    const char* name_;
};

// ===== GL / VK 实现位（当前恒不可用）=====
// 放抽象头内而非各后端目录：两后端当前都只提供「报不可用」的行为，不需要后端
// 私有头/资源，放在此处可保证它们参与编译（被 perf_timeline.h 的包含者一并编译），
// 且不把 GL/glew/vulkan 头拖进任何包含了抽象头的 TU。
//
// 挂载点已备好：gl_perf_timeline / vk_perf_timeline 是进程级文件级 static 单例
// 形态的稳定对象（见下方 accessor），后端具备真实 query 能力时的接线步骤 =
//   ① 重写本类实现（GL: GL_TIME_ELAPSED 同步取值需改批量异步 fence 形态）；
//   ② 在 opengl::register_backend() / vulkan::register_backend() 里调用
//      install_perf_timeline(&gl_perf_timeline_instance())。
// 当前两后端不安装：进程级槽位保持 null ⇒ get_perf_timeline() 返回 null ⇒
// 上层按「未挂载 = 不可用」跳过。这与「误报可用」严格不同（不会伪造数据）。
class gl_perf_timeline final : public unavailable_perf_timeline {
public:
    gl_perf_timeline() : unavailable_perf_timeline("gl") {}
};

class vk_perf_timeline final : public unavailable_perf_timeline {
public:
    vk_perf_timeline() : unavailable_perf_timeline("vk") {}
};

// 稳定单例访问（函数内 static；供后端 register_backend() 接线与测试取用）。
// 返回的实例 available() 恒为 false，调用任何方法都安全空转。
inline gl_perf_timeline& gl_perf_timeline_instance() noexcept {
    static gl_perf_timeline tl;
    return tl;
}

inline vk_perf_timeline& vk_perf_timeline_instance() noexcept {
    static vk_perf_timeline tl;
    return tl;
}

} // namespace debug
} // namespace rhi

#endif // DSWY_PERF_TIMELINE
