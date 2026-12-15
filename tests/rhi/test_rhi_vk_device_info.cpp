// ==============================================================================
// test_rhi_vk_device_info.cpp — Vulkan 设备信息 / 特性诚实口径测试（T4c 门禁）
//
// 覆盖：
//   1. get_device_info 全部数值与独立重查的 vkPhysicalDeviceLimits /
//      vkGetPhysicalDeviceMemoryProperties 逐项一致（真实查询，非占位默认）
//   2. C14：supports_feature 与 vk_features 表逐项一致；表与**独立重查的**
//      vkGetPhysicalDeviceFeatures2 / 设备扩展枚举一致；表外字符串一律 false
//   3. supports_texture_format 与 vkGetPhysicalDeviceFormatProperties 一致
//      （r8g8b8_unorm 无 VkFormat ⇒ 诚实 false）
//   4. 原生 fence/semaphore 创建与状态
//
// 运行环境：ctest 注册带 MYLIB_RHI_VK_VALIDATION=1。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/vulkan/vk_backend.h"
#include "rhi/vulkan/vk_context.h"
#include "rhi/vulkan/vk_device.h"
#include "rhi/vulkan/vk_utils.h"
#include "message/print.hpp"

#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

using rhi::vulkan::vk_validation_error_count;
using rhi::vulkan::vk_validation_reset_counters;

void expect_validation_clean(const char* where) {
    const auto errs = vk_validation_error_count();
    DEBUG_EXPECT_EQ(errs, 0ull);
    if (errs != 0) {
        std::cout << "  [validation error @" << where << "] count=" << errs << "\n";
    }
}

class vk_device_info_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {
        vk_validation_reset_counters();
        context_ = nullptr;
        device_ = nullptr;
        try {
            context_ = rhi::context_factory::create(rhi::backend_type::vulkan);
        } catch (const std::exception& e) {
            std::cout << "  [SETUP-FAIL] create(vulkan): " << e.what() << "\n";
            return;
        }
        if (!context_ || !context_->initialize()) {
            if (context_) { context_->shutdown(); context_.reset(); }
            return;
        }
        device_ = context_->get_device();
        vk_dev_ = dynamic_cast<rhi::vulkan::vk_device*>(device_.get());
    }

    void tear_down() override {
        vk_dev_ = nullptr;
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
    }

    std::unique_ptr<rhi::context> context_;
    std::unique_ptr<rhi::device> device_;
    rhi::vulkan::vk_device* vk_dev_ = nullptr;
};

// vk_features 表全字段名（与 vk_backend.h 字段一一对应，C14 全量遍历基准）
const char* const k_all_feature_names[] = {
    "compute_shader", "tessellation", "geometry_shader", "multi_draw_indirect",
    "shader_storage_buffer", "uniform_buffer", "texture_filter_anisotropic",
    "texture_compression_bc", "raytracing", "mesh_shader",
    "conservative_rasterization", "timeline_semaphore", "descriptor_indexing",
    "dynamic_rendering"
};

} // namespace

// ------------------------------------------------------------------------------
// 用例1：get_device_info 数值来自真实 vkPhysicalDeviceLimits 查询
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_device_info_fixture, device_info_from_real_limits) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(vk_dev_ != nullptr);

    const auto info = device_->get_device_info();

    // 独立重查（不经 rhi 封装）：vkGetPhysicalDeviceProperties / MemoryProperties
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(vk_dev_->get_physical_device(), &props);
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(vk_dev_->get_physical_device(), &mem);

    // 逐项一致
    DEBUG_EXPECT_STREQ(info.device_name.c_str(), props.deviceName);
    DEBUG_EXPECT_EQ(info.max_compute_work_group_size, props.limits.maxComputeWorkGroupSize[0]);
    DEBUG_EXPECT_EQ(info.max_compute_work_group_count[0], props.limits.maxComputeWorkGroupCount[0]);
    DEBUG_EXPECT_EQ(info.max_compute_work_group_count[1], props.limits.maxComputeWorkGroupCount[1]);
    DEBUG_EXPECT_EQ(info.max_compute_work_group_count[2], props.limits.maxComputeWorkGroupCount[2]);
    DEBUG_EXPECT_EQ(info.max_storage_buffer_size,
                    static_cast<size_t>(props.limits.maxStorageBufferRange));
    // 单个 workgroup 共享内存上限：与 vkPhysicalDeviceLimits 真值一致（T1）
    DEBUG_EXPECT_EQ(info.max_compute_shared_memory_size,
                    props.limits.maxComputeSharedMemorySize);

    // 显存 = 真实堆容量（DEVICE_LOCAL 汇总）
    size_t vid = 0, sys = 0;
    for (uint32_t i = 0; i < mem.memoryHeapCount; ++i) {
        const auto sz = static_cast<size_t>(mem.memoryHeaps[i].size);
        if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) vid += sz;
        else sys += sz;
    }
    DEBUG_EXPECT_EQ(info.dedicated_video_memory, vid);
    DEBUG_EXPECT_EQ(info.dedicated_system_memory, sys);

    // 数值非占位（>0）
    DEBUG_EXPECT_GT(info.max_compute_work_group_size, 0u);
    DEBUG_EXPECT_GT(info.max_storage_buffer_size, 0u);
    DEBUG_EXPECT_GT(info.dedicated_video_memory, 0u);

    std::cout << "  [INFO] device=" << info.device_name
              << " wg_size=" << info.max_compute_work_group_size
              << " ssbo_max=" << info.max_storage_buffer_size
              << " vidmem=" << (info.dedicated_video_memory >> 20) << "MB\n";

    expect_validation_clean("device_info");
}

// ------------------------------------------------------------------------------
// 用例2：C14 —— supports_feature 与 vk_features 表 + 独立重查三方一致
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_device_info_fixture, supports_feature_honest_consistency) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(vk_dev_ != nullptr);

    const auto& table = vk_dev_->get_features_table();

    // ① 进程缓存表 == 设备表（get_vk_features 与 supports_feature 同源）
    const auto cached = rhi::vulkan::get_vk_features();
    for (const char* name : k_all_feature_names) {
        const bool in_table = [&]() {
            return rhi::vulkan::vk_features_lookup(table, name);
        }();
        const bool in_cache = rhi::vulkan::vk_features_lookup(cached, name);
        DEBUG_EXPECT_EQ(in_table, in_cache);
        // supports_feature == 表值（逐项）
        DEBUG_EXPECT_EQ(device_->supports_feature(name), in_table);
    }

    // ② 表值 == 独立重查（vkGetPhysicalDeviceFeatures2 链 Vulkan11/12/13 +
    //    设备扩展枚举）——按字段来源分组核对
    const VkPhysicalDevice phys = vk_dev_->get_physical_device();
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(phys, &props);

    VkPhysicalDeviceFeatures2 f2{};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    VkPhysicalDeviceVulkan11Features f11{};
    f11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    VkPhysicalDeviceVulkan12Features f12{};
    f12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    VkPhysicalDeviceVulkan13Features f13{};
    f13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    const bool has12 = props.apiVersion >= VK_API_VERSION_1_2;
    const bool has13 = props.apiVersion >= VK_API_VERSION_1_3;
    if (has13) { f2.pNext = &f11; f11.pNext = &f12; f12.pNext = &f13; }
    else if (has12) { f2.pNext = &f11; f11.pNext = &f12; }
    else { f2.pNext = &f11; }
    vkGetPhysicalDeviceFeatures2(phys, &f2);

    const auto exts = rhi::vulkan::vk_enumerate_device_extension_names(phys);
    auto has_ext = [&](const char* n) { return rhi::vulkan::vk_has_extension(exts, n); };

    // core feature bit 字段：逐项 == 原始 bit
    DEBUG_EXPECT_EQ(device_->supports_feature("tessellation"),
                    f2.features.tessellationShader != VK_FALSE);
    DEBUG_EXPECT_EQ(device_->supports_feature("geometry_shader"),
                    f2.features.geometryShader != VK_FALSE);
    DEBUG_EXPECT_EQ(device_->supports_feature("multi_draw_indirect"),
                    f2.features.multiDrawIndirect != VK_FALSE);
    DEBUG_EXPECT_EQ(device_->supports_feature("texture_filter_anisotropic"),
                    f2.features.samplerAnisotropy != VK_FALSE);
    DEBUG_EXPECT_EQ(device_->supports_feature("texture_compression_bc"),
                    f2.features.textureCompressionBC != VK_FALSE);

    // 核心保证字段（Vulkan 1.0 规范必选，无 feature bit）：诚实 true
    DEBUG_EXPECT_TRUE(device_->supports_feature("compute_shader"));
    DEBUG_EXPECT_TRUE(device_->supports_feature("uniform_buffer"));
    DEBUG_EXPECT_TRUE(device_->supports_feature("shader_storage_buffer"));

    // 扩展门控字段：== 扩展名存在（1.2/1.3 核心化时按核心版本判）
    const bool expect_ray = has_ext("VK_KHR_acceleration_structure") ||
                            has_ext("VK_KHR_ray_query") ||
                            has_ext("VK_KHR_ray_tracing_pipeline");
    DEBUG_EXPECT_EQ(device_->supports_feature("raytracing"), expect_ray);

    const bool expect_mesh = has_ext("VK_EXT_mesh_shader") || has_ext("VK_NV_mesh_shader");
    DEBUG_EXPECT_EQ(device_->supports_feature("mesh_shader"), expect_mesh);

    DEBUG_EXPECT_EQ(device_->supports_feature("conservative_rasterization"),
                    has_ext("VK_EXT_conservative_rasterization"));

    const bool expect_timeline = (has12 && f12.timelineSemaphore != VK_FALSE) ||
                                 has_ext("VK_KHR_timeline_semaphore");
    DEBUG_EXPECT_EQ(device_->supports_feature("timeline_semaphore"), expect_timeline);

    const bool expect_desc_indexing = (has12 && f12.descriptorIndexing != VK_FALSE) ||
                                      has_ext("VK_EXT_descriptor_indexing");
    DEBUG_EXPECT_EQ(device_->supports_feature("descriptor_indexing"), expect_desc_indexing);

    const bool expect_dyn_render = (has13 && f13.dynamicRendering != VK_FALSE) ||
                                   has_ext("VK_KHR_dynamic_rendering");
    DEBUG_EXPECT_EQ(device_->supports_feature("dynamic_rendering"), expect_dyn_render);

    // 表外字符串（含 GL/DX12 专属项）一律 false，不虚报
    DEBUG_EXPECT_FALSE(device_->supports_feature(""));
    DEBUG_EXPECT_FALSE(device_->supports_feature("compute"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("no_such_feature"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("variable_rate_shading"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("sampler_feedback"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("tiled_resources"));
    DEBUG_EXPECT_FALSE(device_->supports_feature("root_signature_version_1_1"));

    expect_validation_clean("supports_feature_consistency");
}

// ------------------------------------------------------------------------------
// 用例3：supports_texture_format 与 vkGetPhysicalDeviceFormatProperties 一致
//        （r8g8b8_unorm 无 VkFormat ⇒ 诚实 false）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_device_info_fixture, supports_texture_format_honest) {
    DEBUG_ASSERT_TRUE(vk_dev_ != nullptr);
    const VkPhysicalDevice phys = vk_dev_->get_physical_device();

    auto raw_supported = [&](rhi::texture_format fmt) -> bool {
        const VkFormat f = rhi::vulkan::vk_to_format(fmt);
        if (f == VK_FORMAT_UNDEFINED) return false;
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(phys, f, &fp);
        return (fp.linearTilingFeatures | fp.optimalTilingFeatures) != 0;
    };

    // 逐项 == 独立重查
    const rhi::texture_format samples[] = {
        rhi::texture_format::r8g8b8a8_unorm,
        rhi::texture_format::b8g8r8a8_unorm,
        rhi::texture_format::r16g16b16a16_float,
        rhi::texture_format::r32g32b32a32_float,
        rhi::texture_format::d32_float,
        rhi::texture_format::d24_unorm_s8_uint,
        rhi::texture_format::bc7_unorm,
        rhi::texture_format::r8g8b8_unorm,     // Vulkan 无 24 位 RGB 格式
        rhi::texture_format::none,
    };
    for (auto fmt : samples) {
        DEBUG_EXPECT_EQ(device_->supports_texture_format(fmt), raw_supported(fmt));
    }

    // 常用格式支持 + 无 VkFormat 格式诚实 false
    DEBUG_EXPECT_TRUE(device_->supports_texture_format(rhi::texture_format::r8g8b8a8_unorm));
    DEBUG_EXPECT_FALSE(device_->supports_texture_format(rhi::texture_format::r8g8b8_unorm));
    DEBUG_EXPECT_FALSE(device_->supports_texture_format(rhi::texture_format::none));

    expect_validation_clean("supports_texture_format");
}

// ------------------------------------------------------------------------------
// 用例4：原生 fence / semaphore
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_device_info_fixture, fence_semaphore_native) {
    DEBUG_ASSERT_TRUE(vk_dev_ != nullptr);

    // signaled 创建 → wait 立即返回 → is_signaled true；reset → false
    auto f = device_->create_fence(true);
    DEBUG_ASSERT_TRUE(f != nullptr);
    f->wait();                          // 已置位：立即返回（不挂起）
    DEBUG_EXPECT_TRUE(f->is_signaled());
    f->reset();
    DEBUG_EXPECT_FALSE(f->is_signaled());

    auto f2 = device_->create_fence(false);
    DEBUG_ASSERT_TRUE(f2 != nullptr);
    DEBUG_EXPECT_FALSE(f2->is_signaled());

    auto s = device_->create_semaphore();
    DEBUG_ASSERT_TRUE(s != nullptr);
    auto* vk_s = dynamic_cast<rhi::vulkan::vk_semaphore*>(s.get());
    DEBUG_EXPECT_TRUE(vk_s != nullptr);
    if (vk_s) DEBUG_EXPECT_TRUE(vk_s->get_vk_semaphore() != VK_NULL_HANDLE);

    expect_validation_clean("fence_semaphore");
}

// ------------------------------------------------------------------------------
// 主函数
// ------------------------------------------------------------------------------
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== Vulkan 设备信息/特性测试（T4c）===");
    return debug::test::run_all_tests(config);
}
