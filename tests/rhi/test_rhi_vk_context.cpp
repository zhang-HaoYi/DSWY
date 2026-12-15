// ==============================================================================
// test_rhi_vk_context.cpp — Vulkan 上下文生命周期测试（T4a 门禁）
//
// 覆盖：
//   1. initialize / shutdown / get_device / get_backend_type / is_valid 生命周期
//      （含幂等与 shutdown 后 get_device 显式抛错）
//   2. C15：validation 请求判定与 messenger 注入一致性、初始化全程零 error
//   3. C15 负向：layer 缺失（VK_LAYER_PATH 指向空目录）时 initialize() **显式
//      失败**（禁止静默跳过），恢复路径后重新初始化成功
//   4. 适配器/队列族选择结果有效（graphics 必有；compute/transfer 族落位）
//   5. vk_features 表在 initialize 后写入进程缓存（get_vk_features 一致）
//
// 运行环境：ctest 注册时带 MYLIB_RHI_VK_VALIDATION=1（Release 也强制开
// validation；debug 构建默认开）。layer 发现由 vk_ensure_layer_search_path
// 按 vulkan-1.dll 同目录注入 VK_LAYER_PATH。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/vulkan/vk_backend.h"
#include "rhi/vulkan/vk_context.h"
#include "rhi/vulkan/vk_device.h"
#include "rhi/vulkan/vk_utils.h"
#include "message/print.hpp"

#include <string>

namespace {

using rhi::vulkan::vk_validation_error_count;
using rhi::vulkan::vk_validation_reset_counters;
using rhi::vulkan::vk_validation_requested;

// 每用例收尾断言：validation 零 error（C15 门禁口径）。调用点为 test_body 末尾。
void expect_validation_clean(const char* where) {
    const auto errs = vk_validation_error_count();
    DEBUG_EXPECT_EQ(errs, 0ull);
    if (errs != 0) {
        std::cout << "  [validation error @" << where << "] count=" << errs << "\n";
    }
}

// 夹具：注册 + 创建 + 初始化 vk 上下文（每用例重建，计数器清零）
class vk_context_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        vk_validation_reset_counters();
        context_ = nullptr;
        try {
            context_ = rhi::context_factory::create(rhi::backend_type::vulkan);
        } catch (const std::exception& e) {
            std::cout << "  [SETUP-FAIL] create(vulkan) 抛出: " << e.what() << "\n";
            return;
        }
        if (context_) {
            initialized_ = context_->initialize();
        }
    }

    void tear_down() override {
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
        initialized_ = false;
    }

    std::unique_ptr<rhi::context> context_;
    bool initialized_ = false;
};

} // namespace

// ------------------------------------------------------------------------------
// 用例1：生命周期 initialize/shutdown/get_device/is_valid（含幂等）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_context_fixture, initialize_shutdown_lifecycle) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(initialized_);

    DEBUG_EXPECT_TRUE(context_->is_valid());
    DEBUG_EXPECT_TRUE(context_->get_backend_type() == rhi::backend_type::vulkan);

    // get_device 返回真实 vk_device
    auto dev = context_->get_device();
    DEBUG_ASSERT_TRUE(dev != nullptr);
    DEBUG_EXPECT_TRUE(dev->get_backend_type() == rhi::backend_type::vulkan);

    // 设备信息非空（真实查询；详细一致性在 test_rhi_vk_device_info 断言）
    const auto info = dev->get_device_info();
    DEBUG_EXPECT_FALSE(info.device_name.empty());
    DEBUG_EXPECT_GT(info.max_compute_work_group_size, 0u);
    DEBUG_EXPECT_GT(info.max_storage_buffer_size, 0u);

    // 已初始化后再 initialize → 幂等 true
    DEBUG_EXPECT_TRUE(context_->initialize());

    // shutdown：is_valid false、get_device 显式抛错（不静默返回空）
    context_->shutdown();
    DEBUG_EXPECT_FALSE(context_->is_valid());
    bool threw = false;
    std::string msg;
    try {
        auto dead = context_->get_device();
        (void)dead;
    } catch (const std::exception& e) {
        threw = true;
        msg = e.what();
    }
    DEBUG_EXPECT_TRUE(threw);
    DEBUG_EXPECT_TRUE(msg.find("未初始化") != std::string::npos);

    // shutdown 幂等（二次调用不崩、不重复销毁）
    context_->shutdown();
    DEBUG_EXPECT_FALSE(context_->is_valid());

    // 重新初始化成功（冷启动可重复）
    DEBUG_EXPECT_TRUE(context_->initialize());
    DEBUG_EXPECT_TRUE(context_->is_valid());
    auto dev2 = context_->get_device();
    DEBUG_EXPECT_TRUE(dev2 != nullptr);

    expect_validation_clean("lifecycle");
}

// ------------------------------------------------------------------------------
// 用例2：C15 —— validation 请求判定与 messenger 注入一致 + 全程零 error
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_context_fixture, validation_injection_consistency) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(initialized_);

    auto* vk_ctx = dynamic_cast<rhi::vulkan::vk_context*>(context_.get());
    DEBUG_ASSERT_TRUE(vk_ctx != nullptr);

    // 请求判定与实际注入一致：请求 ⇒ messenger 已建、validation_active；
    // 不请求 ⇒ 未建（Release 无环境变量的手工运行路径）
    if (vk_validation_requested()) {
        DEBUG_EXPECT_TRUE(vk_ctx->validation_active());
        const auto created =
            rhi::vulkan::vk_validation_state().messenger_created.load();
        DEBUG_EXPECT_GT(created, 0ull);
        std::cout << "  [INFO] validation ON, messenger_created=" << created << "\n";
    } else {
        DEBUG_EXPECT_FALSE(vk_ctx->validation_active());
        std::cout << "  [INFO] validation OFF（未设置 MYLIB_RHI_VK_VALIDATION 且非 debug 构建）\n";
    }

    // 过程零 error（warning 单列打印供台账）
    const auto warns = rhi::vulkan::vk_validation_warning_count();
    if (warns > 0) {
        std::cout << "  [validation warning 台账] count=" << warns
                  << "（由实现轮逐条解释入检查点）\n";
    }
    expect_validation_clean("validation_injection");
}

// ------------------------------------------------------------------------------
// 用例3：C15 负向 —— layer 缺失时 initialize() 显式失败（禁止静默跳过）
// ------------------------------------------------------------------------------
DEBUG_TEST(vk_context, layer_missing_fails_explicitly) {
    // ① 纯判定函数：空枚举 ⇒ 不满足（确定性，不依赖 loader 缓存行为）
    std::string missing;
    const std::vector<VkLayerProperties> empty_layers;
    DEBUG_EXPECT_FALSE(rhi::vulkan::vk_validation_layer_satisfied(empty_layers, missing));
    DEBUG_EXPECT_TRUE(missing.find("VK_LAYER_KHRONOS_validation") != std::string::npos);

    // ② 真实路径：VK_LAYER_PATH 指向空目录 ⇒ 枚举不到 layer ⇒ 显式失败
    std::string old_path;
    const bool had_path = rhi::vulkan::vk_env_get("VK_LAYER_PATH", old_path);
    const std::string empty_dir = "C:\\Windows\\Temp\\vk_empty_layer_dir_nonexistent";
    rhi::vulkan::vk_env_set("VK_LAYER_PATH", empty_dir);
    rhi::vulkan::vk_env_set("MYLIB_RHI_VK_VALIDATION", "1");

    {
        auto ctx = rhi::context_factory::create(rhi::backend_type::vulkan);
        DEBUG_ASSERT_TRUE(ctx != nullptr);
        const bool ok = ctx->initialize();
        DEBUG_EXPECT_FALSE(ok);              // 显式失败，不静默跳过
        DEBUG_EXPECT_FALSE(ctx->is_valid());
        ctx->shutdown();
    }

    // ③ 恢复环境后重新初始化成功（注入逻辑自愈路径）
    if (had_path) {
        rhi::vulkan::vk_env_set("VK_LAYER_PATH", old_path);
    } else {
        rhi::vulkan::vk_env_set("VK_LAYER_PATH", "");  // 清空（恢复未设置态由 ensure 注入）
        // Windows 下置空串等价删除该环境变量
    }
    vk_validation_reset_counters();
    {
        auto ctx = rhi::context_factory::create(rhi::backend_type::vulkan);
        DEBUG_ASSERT_TRUE(ctx != nullptr);
        const bool ok = ctx->initialize();
        DEBUG_EXPECT_TRUE(ok);
        if (ok) {
            auto* vk_ctx = dynamic_cast<rhi::vulkan::vk_context*>(ctx.get());
            DEBUG_EXPECT_TRUE(vk_ctx && vk_ctx->validation_active());
            ctx->shutdown();
        }
    }
    expect_validation_clean("layer_missing_negative");
}

// ------------------------------------------------------------------------------
// 用例4：适配器选择与三队列族挑选结果有效（T5 铺路）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_context_fixture, adapter_and_queue_family_selection) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(initialized_);

    auto* vk_ctx = dynamic_cast<rhi::vulkan::vk_context*>(context_.get());
    DEBUG_ASSERT_TRUE(vk_ctx != nullptr);
    auto core = vk_ctx->get_core();
    DEBUG_ASSERT_TRUE(core != nullptr);

    DEBUG_EXPECT_TRUE(core->physical != VK_NULL_HANDLE);
    DEBUG_EXPECT_TRUE(core->device != VK_NULL_HANDLE);
    DEBUG_EXPECT_TRUE(core->graphics_queue != VK_NULL_HANDLE);

    // graphics 族必需；compute/transfer 族必有（独立或回退共享）
    DEBUG_EXPECT_NE(core->graphics_family, VK_QUEUE_FAMILY_IGNORED);
    DEBUG_EXPECT_NE(core->compute_family, VK_QUEUE_FAMILY_IGNORED);
    DEBUG_EXPECT_NE(core->transfer_family, VK_QUEUE_FAMILY_IGNORED);
    // 本机 RTX 5060：期望 compute/transfer 有独立族（不作硬断言——回退共享
    // 也是合法实现，仅打印观察）
    std::cout << "  [INFO] queues: graphics=" << core->graphics_family
              << " compute=" << core->compute_family
              << (core->dedicated_compute_family ? "(dedicated)" : "(shared)")
              << " transfer=" << core->transfer_family
              << (core->dedicated_transfer_family ? "(dedicated)" : "(shared)") << "\n";

    // 属性/内存查询非空
    DEBUG_EXPECT_FALSE(std::string(core->props.deviceName).empty());
    DEBUG_EXPECT_GT(core->props.limits.maxComputeWorkGroupSize[0], 0u);
    DEBUG_EXPECT_GT(core->mem_props.memoryHeapCount, 0u);

    // 特性表已填充并同步到进程缓存（C14 数据源一致性）
    const auto cached = rhi::vulkan::get_vk_features();
    DEBUG_EXPECT_TRUE(core->features_table.compute_shader);          // 核心保证
    DEBUG_EXPECT_TRUE(cached.compute_shader);
    DEBUG_EXPECT_EQ(cached.compute_shader, core->features_table.compute_shader);
    DEBUG_EXPECT_EQ(cached.dynamic_rendering, core->features_table.dynamic_rendering);
    DEBUG_EXPECT_EQ(cached.raytracing, core->features_table.raytracing);

    expect_validation_clean("adapter_queues");
}

// ------------------------------------------------------------------------------
// 主函数
// ------------------------------------------------------------------------------
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== Vulkan 上下文生命周期测试（T4a）===");
    std::cout << "  MYLIB_RHI_VK_VALIDATION 请求 validation: "
              << (vk_validation_requested() ? "YES" : "NO") << "\n";
    return debug::test::run_all_tests(config);
}
