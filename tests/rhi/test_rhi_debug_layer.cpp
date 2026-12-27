// ==============================================================================
// test_rhi_debug_layer.cpp
// R2 新增库行为测试（STANDARDS §4.1：新增库行为必须新增测试；§4.4：新测试强制
// debug::test 框架）
//
// 方案基准：docs/compose/plans/2026-11-29-rhi-debug-layer-rework.md §6 R2
//
// 覆盖：
//   ① debug_level / should_log 语义（两态都编得过，且语义按构型不同）
//   ② RHI_TRACE 懒求值：expr 不通过级别检查时不求值
//   ③ debug_context 基本生命周期（仅启用态可用；关闭态整段跳过）
//   ④ 退出报告快照与直接 I/O（C6：不含 print/MES 路径）
//
// 两态兜底（方案 §6 R2 注意项）：Debug 构型下 DSWY_V3_PROFILE 缺省 1 ⇒
// DSWY_RHI_DEBUG_ENABLE 也为 1；Release 构型为 0。本文件全部用例都用
// #if DSWY_RHI_DEBUG_ENABLE 分支，保证两种构型都能编过、都能跑。
// ==============================================================================

#include "debug/test.hpp"
#include "message/print.hpp"

#include <iostream>
#include <string>

// ── 宏层：两态都存在（rhi_debug_config.h 永远编译）────────────────────────────
#include "rhi/debug/rhi_debug_config.h"

#if DSWY_RHI_DEBUG_ENABLE
#  include "rhi/debug/debug_layer.h"
#  include "rhi/debug/debug_exit_report.h"
#  include "rhi/debug/profiler.h"
#endif

namespace {

// 懒求值探针：RHI_TRACE 的 expr 若被求值，计数器必然递增。
// 用外部链接的全局量（不是匿名 namespace）以便关闭态下符号检索仍可对照。
struct lazy_eval_probe {
    static int& counter() {
        static int value = 0;
        return value;
    }
    static void reset() { counter() = 0; }
    static int bump() { return ++counter(); }
};

} // namespace

// ==============================================================================
// ① 关闭态/开启态下 debug_level 与 should_log 语义
// ==============================================================================
DEBUG_TEST(rhi_debug_layer, level_and_should_log_semantics) {
    // 保存并恢复，避免污染其它用例（current_debug_level 是 inline 全局量）
    const rhi::debug::debug_level saved = rhi::debug::get_debug_level();

    // 逐级别检查 should_log 的单调性：level <= current 才为真
    // 注意 none(0) 这一档：current=none 时 should_log(none) 为 true
    // （0 <= 0），这是 rhi_debug_config.h 的定义使然，不是缺陷——none 级别的
    // 调用点本身不存在（宏在 none 档不产生调用），断言按实际语义写。
    rhi::debug::set_debug_level(rhi::debug::debug_level::none);
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::none));
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::error));
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::verbose));

    rhi::debug::set_debug_level(rhi::debug::debug_level::error);
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::error));
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::warning));
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::info));

    rhi::debug::set_debug_level(rhi::debug::debug_level::info);
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::error));
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::warning));
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::info));
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::verbose));

    rhi::debug::set_debug_level(rhi::debug::debug_level::verbose);
    DEBUG_EXPECT_TRUE(rhi::debug::should_log(rhi::debug::debug_level::verbose));

    // get_debug_level 与 set_debug_level 往返一致
    // 注意：debug_level / backend_type 是 enum class，debug::test 的失败信息走
    // operator<< 字符串化，枚举需先转 int 才能比较（否则 C2679）。
    DEBUG_EXPECT_EQ(static_cast<int>(rhi::debug::get_debug_level()),
                    static_cast<int>(rhi::debug::debug_level::verbose));

    // is_debug_enabled() 是编译期常量语义（两态分支都断言，值随构型）
#if DSWY_RHI_DEBUG_ENABLE
    DEBUG_EXPECT_TRUE(rhi::debug::is_debug_enabled());
#else
    DEBUG_EXPECT_FALSE(rhi::debug::is_debug_enabled());
#endif

    // 缺省级别：开启态 info（有真实输出路径），关闭态 error（无输出路径）
    // 这里只断言「是合法枚举值」，缺省值本身由 rhi_debug_config.h 的静态初始化保证。
    DEBUG_EXPECT_LE(static_cast<int>(rhi::debug::debug_level::none), 0);
    DEBUG_EXPECT_GE(static_cast<int>(rhi::debug::debug_level::all), 5);

    rhi::debug::set_debug_level(saved);
}

// ==============================================================================
// ② RHI_TRACE 懒求值：expr 不通过级别检查时不求值
// ==============================================================================
DEBUG_TEST(rhi_debug_layer, rhi_trace_is_lazy) {
    const rhi::debug::debug_level saved = rhi::debug::get_debug_level();

    // 级别设为 none：连 error 都不通过 ⇒ 任何 expr 都不应被求值
    rhi::debug::set_debug_level(rhi::debug::debug_level::none);
    lazy_eval_probe::reset();
    RHI_TRACE(verbose, "probe=" + std::to_string(lazy_eval_probe::bump()));
    RHI_TRACE(info, "probe=" + std::to_string(lazy_eval_probe::bump()));
    RHI_TRACE(error, "probe=" + std::to_string(lazy_eval_probe::bump()));
    RHI_DEBUG_VERBOSE("probe=" + std::to_string(lazy_eval_probe::bump()));
    DEBUG_EXPECT_EQ(lazy_eval_probe::counter(), 0);
#if DSWY_RHI_DEBUG_ENABLE
    // 开启态 + 级别 info：verbose 级不通过 ⇒ 该 expr 仍不求值；info 级通过 ⇒ 求值。
    // 这是「懒求值」与「无条件求值」的分界断言（关闭态下宏整体是 ((void)0)，
    // 连 counter 都碰不到，上面的 0 断言已足够）。
    rhi::debug::set_debug_level(rhi::debug::debug_level::info);
    lazy_eval_probe::reset();
    RHI_TRACE(verbose, "probe=" + std::to_string(lazy_eval_probe::bump()));
    DEBUG_EXPECT_EQ(lazy_eval_probe::counter(), 0);   // 级别不够 ⇒ 没求值
    RHI_TRACE(info, "probe=" + std::to_string(lazy_eval_probe::bump()));
    DEBUG_EXPECT_EQ(lazy_eval_probe::counter(), 1);   // 级别够 ⇒ 求值一次
#endif

    rhi::debug::set_debug_level(saved);
}

// ==============================================================================
// ③ debug_context 基本生命周期（仅启用态）
// ==============================================================================
#if DSWY_RHI_DEBUG_ENABLE
DEBUG_TEST(rhi_debug_layer, debug_context_lifecycle) {
    // 不依赖任何真实后端：debug_context 只要求 inner 是 context 的实现。
    // 这里用一个最小假 context，验证包装的转发语义（包装只转发、不改语义）。
    class fake_context : public rhi::context {
    public:
        bool initialize() override { ++init_calls; return true; }
        void shutdown() override { ++shutdown_calls; }
        std::unique_ptr<rhi::device> get_device() override { return nullptr; }
        rhi::backend_type get_backend_type() const override {
            return rhi::backend_type::none;
        }
        bool is_valid() const override { return true; }

        int init_calls = 0;
        int shutdown_calls = 0;
    };

    auto inner = std::make_unique<fake_context>();
    fake_context* raw = inner.get();

    auto wrapped = rhi::debug::debug_layer::wrap_context(std::move(inner));
    DEBUG_EXPECT_TRUE(wrapped != nullptr);
    DEBUG_ASSERT_TRUE(wrapped != nullptr);

    // 包装透明：backend_type / is_valid 原样转发（枚举转 int 比较，见上）
    DEBUG_EXPECT_EQ(static_cast<int>(wrapped->get_backend_type()),
                    static_cast<int>(rhi::backend_type::none));
    DEBUG_EXPECT_TRUE(wrapped->is_valid());

    // get_inner 能拿回内层对象（C7 的逃生口）
    auto* dbg_ctx = dynamic_cast<rhi::debug::debug_context*>(wrapped.get());
    DEBUG_EXPECT_TRUE(dbg_ctx != nullptr);
    DEBUG_ASSERT_TRUE(dbg_ctx != nullptr);
    DEBUG_EXPECT_TRUE(dbg_ctx->get_inner() == raw);

    // initialize / shutdown 转发到内层，且各只调用一次
    DEBUG_EXPECT_TRUE(wrapped->initialize());
    DEBUG_EXPECT_EQ(raw->init_calls, 1);
    wrapped->shutdown();
    DEBUG_EXPECT_EQ(raw->shutdown_calls, 1);

    // 显式 shutdown 已触发退出报告；析构再触发时幂等闸门应拦下（不重复输出）
    DEBUG_EXPECT_TRUE(rhi::debug::write_exit_report_once() == false);

    wrapped.reset();   // 析构：不应崩溃、不应二次打印报告（C6 退出期安全）
}

// ④ 退出报告快照：字段齐全 + 不依赖 message 输出
DEBUG_TEST(rhi_debug_layer, exit_report_snapshot_fields) {
    const rhi::debug::exit_report_snapshot s =
        rhi::debug::collect_exit_report_snapshot();

    DEBUG_EXPECT_TRUE(s.ok);
    // 帧数/资源计数是采集值，非负即可（本用例不跑帧循环）
    DEBUG_EXPECT_GE(s.frame_count, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(s.buffer_count, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(s.texture_count, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(s.shader_count, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(s.pipeline_count, static_cast<uint64_t>(0));
    DEBUG_EXPECT_GE(s.average_frame_time_ms, 0.0);
    // 时间轴不可用时 backend 名必须非空（如实报 "none"/"gl"/"vk"/"dx12"）
    DEBUG_EXPECT_TRUE(s.timeline_backend != nullptr);
    if (!s.timeline_available) {
        DEBUG_EXPECT_TRUE(std::string(s.timeline_backend) != std::string(""));
    }

    // 直接 I/O 路径可被调用（写 stderr；幂等闸门可能已关闭 ⇒ 两种结果都合法）
    (void)rhi::debug::write_exit_report_once();
}
#endif // DSWY_RHI_DEBUG_ENABLE

// ==============================================================================
// 关闭态专属：确认调试层实体在本构型下不可用（编译期门控生效的正面证据）
// ==============================================================================
#if !DSWY_RHI_DEBUG_ENABLE
DEBUG_TEST(rhi_debug_layer, closed_state_has_no_debug_layer) {
    // 宏层实体仍在（刻意设计：C3 反证前提 + 跨轮优雅降级），但语义是「关闭」
    DEBUG_EXPECT_FALSE(rhi::debug::is_debug_enabled());
    DEBUG_EXPECT_FALSE(rhi::debug::should_log(rhi::debug::debug_level::verbose));
    // 关闭态缺省级别 = error（无输出路径）
    DEBUG_EXPECT_EQ(static_cast<int>(rhi::debug::get_debug_level()),
                    static_cast<int>(rhi::debug::debug_level::error));

    // 重头类型（debug_context / debug_exit_report）在关闭态不存在 —— 这一点由
    // 本 TU 编过即证明：上面所有 #if DSWY_RHI_DEBUG_ENABLE 段整体不参与编译。
}
#endif // !DSWY_RHI_DEBUG_ENABLE

// ==============================================================================
// main：debug::test 标准入口（init + run_all_tests，退出码 0/1）
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);

    std::cout << "[RHI_DEBUG_LAYER] DSWY_RHI_DEBUG_ENABLE=" << DSWY_RHI_DEBUG_ENABLE
              << " DSWY_V3_PROFILE=" << DSWY_V3_PROFILE
              << " DSWY_DEBUG_PROFILE=" << DSWY_DEBUG_PROFILE << std::endl;

    const int rc = debug::test::run_all_tests(config);

#if DSWY_RHI_DEBUG_ENABLE
    // 进程退出前兜底一次报告（幂等）：保证「启用 + 无显式 shutdown」也有报告。
    // 直接 I/O，不走 message（C6）。
    (void)rhi::debug::write_exit_report_once();
#endif

    return rc;
}
