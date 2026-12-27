// ==============================================================================
// test_rhi_hook.cpp
// T2 RHI 图形 API present 抓帧钩子测试（STANDARDS §4.1 新增库行为配测试 / §4.4 debug::test）
//
// 方案：docs/compose/plans/2026-12-18-CV截图函数重写与RHI图形API钩子联合开发.md §6 T2
// 覆盖（不依赖真实 GPU 硬件）：
//   ① 默认未安装钩子时槽查询为空（零影响）
//   ② 安装 / 卸载换槽（线程安全原子快照语义）
//   ③ backend_type 映射（复用 rhi::backend_type，无平行枚举）
//   ④ 软失败路径：无 GPU 上下文抓帧返回 unsupported
//   ⑤ 缓冲所有权：runtime MemoryToken + BufferPool 租借，拷入自有 vector 后无裸指针逃逸
//
// 两态兜底：Debug 构型 DSWY_RHI_HOOK_ENABLE=1（槽/抓帧入口存在），Release=0
// （整头为空，钩子 API 不存在）。本文件全部用例用 #if DSWY_RHI_HOOK_ENABLE 分支，
// 两种构型都能编过、都能跑。关闭态只验证基础数据形态（与后端无关）。
// ==============================================================================

#include "debug/test.hpp"

#include "rhi/hook/rhi_hook_config.h"
#include "rhi/hook/rhi_hook_types.h"
#include "rhi/context.h"   // rhi::context / device：假 context 在两态都要能用

#include <cstdint>
#include <iostream>
#include <memory>

#if DSWY_RHI_HOOK_ENABLE
#  include "rhi/hook/rhi_hook.h"
// 内部缓冲租借头（runtime MemoryToken + BufferPool），从源码树相对引入，
// 用于直接钉住租借/归还与所有权语义（不属于公共头，不在 include/ 下）。
#  include "../../../src/rhi/hook/frame_buffer_pool.h"
#endif

namespace {

// 枚举类须先转 int 再比较：debug::test 的失败信息走 operator<< 字符串化，
// 枚举无 << 重载会触发 C2679（与 test_rhi_debug_layer.cpp 同口径）。
int as_int(rhi::backend_type type) { return static_cast<int>(type); }
int as_int(rhi::hook::capture_status status) { return static_cast<int>(status); }

// 最小假 context：不创建任何 GPU 设备，仅暴露 backend_type 与 is_valid。
// 用于验证「无 GPU 上下文 / 软失败」与 backend_type 映射，不触碰真实硬件。
class fake_context : public rhi::context {
public:
    explicit fake_context(rhi::backend_type type) : type_(type) {}
    bool initialize() override { return true; }
    void shutdown() override {}
    std::unique_ptr<rhi::device> get_device() override { return nullptr; }
    rhi::backend_type get_backend_type() const override { return type_; }
    bool is_valid() const override { return false; } // 无设备 ⇒ 软失败路径
private:
    rhi::backend_type type_;
};

} // namespace

// ==============================================================================
// ① 基础数据形态（两态都存在：与后端无关）
// ==============================================================================
DEBUG_TEST(rhi_hook, frame_capture_defaults) {
    rhi::hook::frame_capture frame;
    DEBUG_EXPECT_EQ(frame.width, 0u);
    DEBUG_EXPECT_EQ(frame.height, 0u);
    DEBUG_EXPECT_TRUE(frame.pixels.empty());
    DEBUG_EXPECT_EQ(as_int(frame.backend), as_int(rhi::backend_type::none));
    DEBUG_EXPECT_EQ(frame.frame_number, 0u);
    DEBUG_EXPECT_EQ(as_int(frame.status), as_int(rhi::hook::capture_status::unsupported));
}

#if DSWY_RHI_HOOK_ENABLE

// ==============================================================================
// ① 默认未安装时槽查询为空（对现有 present 行为零影响）
// ==============================================================================
DEBUG_TEST(rhi_hook, default_slot_is_empty) {
    // 其它用例可能已安装钩子；本用例先卸载再断言空，保证顺序无关。
    rhi::hook::install_present_hook(rhi::hook::present_hook{});
    DEBUG_EXPECT_FALSE(rhi::hook::is_present_hook_installed());
    DEBUG_EXPECT_FALSE(static_cast<bool>(rhi::hook::get_present_hook()));

    // 未安装时抓帧 = 软失败（unsupported），且返回帧号/后端仍被正确回显。
    fake_context ctx(rhi::backend_type::directx12);
    auto frame = rhi::hook::capture_present_frame(&ctx, 42);
    DEBUG_EXPECT_EQ(as_int(frame.status), as_int(rhi::hook::capture_status::unsupported));
    DEBUG_EXPECT_EQ(as_int(frame.backend), as_int(rhi::backend_type::directx12));
    DEBUG_EXPECT_EQ(frame.frame_number, 42u);
    DEBUG_EXPECT_TRUE(frame.pixels.empty());
}

// ==============================================================================
// ② 安装 / 卸载换槽（原子快照：读侧持有强引用，卸载不影响已取快照）
// ==============================================================================
DEBUG_TEST(rhi_hook, install_and_uninstall_slot) {
    rhi::hook::install_present_hook(rhi::hook::present_hook{});
    DEBUG_EXPECT_FALSE(rhi::hook::is_present_hook_installed());

    // 安装一个确定性假钩子：回显宽高/后端/帧号，填 4 字节像素。
    rhi::hook::present_hook fake = [](rhi::context* ctx, uint64_t frame_number) {
        rhi::hook::frame_capture out;
        out.backend = ctx ? ctx->get_backend_type() : rhi::backend_type::none;
        out.frame_number = frame_number;
        out.width = 2;
        out.height = 2;
        out.pixels = { 1, 2, 3, 4 };
        out.status = rhi::hook::capture_status::ok;
        return out;
    };
    rhi::hook::install_present_hook(fake);
    DEBUG_EXPECT_TRUE(rhi::hook::is_present_hook_installed());

    // 取快照后卸载：快照仍持有强引用，内容不因换槽而改变。
    auto snapshot = rhi::hook::get_present_hook();
    DEBUG_EXPECT_TRUE(static_cast<bool>(snapshot));
    rhi::hook::install_present_hook(rhi::hook::present_hook{});
    DEBUG_EXPECT_FALSE(rhi::hook::is_present_hook_installed());

    fake_context ctx(rhi::backend_type::opengl);
    auto frame = (*snapshot)(&ctx, 7);
    DEBUG_EXPECT_EQ(as_int(frame.status), as_int(rhi::hook::capture_status::ok));
    DEBUG_EXPECT_EQ(frame.width, 2u);
    DEBUG_EXPECT_EQ(frame.height, 2u);
    DEBUG_EXPECT_EQ(frame.pixels.size(), 4u);
    DEBUG_EXPECT_EQ(static_cast<int>(frame.pixels[3]), 4);
    DEBUG_EXPECT_EQ(as_int(frame.backend), as_int(rhi::backend_type::opengl));
    DEBUG_EXPECT_EQ(frame.frame_number, 7u);

    // 卸载后统一入口回到软失败（零影响口径）。
    auto soft = rhi::hook::capture_present_frame(&ctx, 8);
    DEBUG_EXPECT_EQ(as_int(soft.status), as_int(rhi::hook::capture_status::unsupported));
}

// ==============================================================================
// ③ backend_type 映射：钩子回显后端类型，无平行枚举
// ==============================================================================
DEBUG_TEST(rhi_hook, backend_type_passthrough) {
    rhi::hook::present_hook echo = [](rhi::context* ctx, uint64_t /*frame_number*/) {
        rhi::hook::frame_capture out;
        out.backend = ctx ? ctx->get_backend_type() : rhi::backend_type::none;
        out.status = rhi::hook::capture_status::ok;
        return out;
    };
    rhi::hook::install_present_hook(echo);

    const rhi::backend_type cases[] = {
        rhi::backend_type::none, rhi::backend_type::opengl,
        rhi::backend_type::vulkan, rhi::backend_type::directx12,
        rhi::backend_type::metal, rhi::backend_type::webui
    };
    for (auto type : cases) {
        fake_context ctx(type);
        auto frame = rhi::hook::capture_present_frame(&ctx, 0);
        DEBUG_EXPECT_EQ(as_int(frame.status), as_int(rhi::hook::capture_status::ok));
        DEBUG_EXPECT_EQ(as_int(frame.backend), as_int(type));
    }

    // 空上下文也安全：钩子收到 nullptr，回显 none。
    auto none_frame = rhi::hook::capture_present_frame(nullptr, 0);
    DEBUG_EXPECT_EQ(as_int(none_frame.status), as_int(rhi::hook::capture_status::ok));
    DEBUG_EXPECT_EQ(as_int(none_frame.backend), as_int(rhi::backend_type::none));

    rhi::hook::install_present_hook(rhi::hook::present_hook{});
}

// ==============================================================================
// ④ 软失败路径：无 GPU 上下文 / 未注册后端 → unsupported，不安装钩子
// ==============================================================================
DEBUG_TEST(rhi_hook, soft_failure_without_context) {
    rhi::hook::install_present_hook(rhi::hook::present_hook{});

    // 空上下文 + 未安装 ⇒ unsupported，空快照
    auto frame = rhi::hook::capture_present_frame(nullptr, 99);
    DEBUG_EXPECT_EQ(as_int(frame.status), as_int(rhi::hook::capture_status::unsupported));
    DEBUG_EXPECT_TRUE(frame.pixels.empty());
    DEBUG_EXPECT_EQ(as_int(frame.backend), as_int(rhi::backend_type::none));
    DEBUG_EXPECT_EQ(frame.frame_number, 99u);

    // Vulkan swapchain 未实现：install_default_hook 走软失败，不改变槽位
    const bool installed = rhi::hook::install_default_hook(rhi::backend_type::vulkan);
    DEBUG_EXPECT_FALSE(installed);
    DEBUG_EXPECT_FALSE(rhi::hook::is_present_hook_installed());
}

// ==============================================================================
// ⑤ 缓冲所有权：runtime MemoryToken + BufferPool 租借 + 自有 vector 所有权
// ==============================================================================
DEBUG_TEST(rhi_hook, frame_buffer_ownership) {
    using namespace rhi::hook::detail;

    // 小帧：走 BufferPool 块，租借非空，析构归还（可重复租借，不泄漏）
    {
        frame_buffer_lease lease(1024u);
        DEBUG_EXPECT_TRUE(static_cast<bool>(lease));
        DEBUG_EXPECT_TRUE(lease.data() != nullptr);
    }
    {
        frame_buffer_lease lease(1024u);
        DEBUG_EXPECT_TRUE(static_cast<bool>(lease));
    }

    // 超大帧：超过 BufferPool 块大小，降级到 MemoryToken 直接分配，仍非空
    {
        const size_t huge = kHookFrameBlockBytes + 1024u;
        frame_buffer_lease lease(huge);
        DEBUG_EXPECT_TRUE(static_cast<bool>(lease));
        DEBUG_EXPECT_TRUE(lease.data() != nullptr);
    }

    // 零字节：安全返回空租借
    {
        frame_buffer_lease lease(0);
        DEBUG_EXPECT_FALSE(static_cast<bool>(lease));
        DEBUG_EXPECT_TRUE(lease.data() == nullptr);
    }

    // 公共交付对象的所有权：vector 拷贝后两对象独立，改一方不影响另一方
    rhi::hook::frame_capture original;
    original.pixels = { 10, 20, 30, 40 };
    original.width = 2;
    original.height = 2;
    original.status = rhi::hook::capture_status::ok;
    auto copy = original;
    copy.pixels[0] = 99;
    DEBUG_EXPECT_EQ(static_cast<int>(original.pixels[0]), 10);
    DEBUG_EXPECT_EQ(static_cast<int>(copy.pixels[0]), 99);
    DEBUG_EXPECT_EQ(copy.pixels.size(), 4u);
}

#endif // DSWY_RHI_HOOK_ENABLE

// ==============================================================================
// main：debug::test 标准入口（init + run_all_tests，退出码 0/1）
// ==============================================================================
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    std::cout << "[RHI_HOOK] DSWY_RHI_HOOK_ENABLE=" << DSWY_RHI_HOOK_ENABLE << std::endl;
    return debug::test::run_all_tests(config);
}
