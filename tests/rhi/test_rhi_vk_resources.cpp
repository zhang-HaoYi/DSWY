// ==============================================================================
// test_rhi_vk_resources.cpp — Vulkan 资源 / 上传读回 / VRAM 溢出测试（T4b 门禁）
//
// 覆盖：
//   1. host-visible 缓冲 map/unmap/upload/readback 往返
//   2. staging 上传读回往返（device 抽象接口 + vk 原生 device-local 内部
//      staging 拷贝双路径）
//   3. 纹理 upload_data / readback_pixels 像素往返（layout 状态机全程无
//      validation error）
//   4. sampler 原生创建
//   5. C4 溢出三接口状态机 + 使用期数值一致性（set_overflow/release_storage/
//      ensure_storage/is_storage_released）
//   6. **C4 端到端触发链路**（对齐 GL 调用方路径）：池按脚本化显存使用率进入
//      溢出模式 → acquire → upload → readback 数值一致 → 回池 retire 释放
//      VRAM → 复用 → 退出溢出恢复驻留；**溢出模式下数值一致性断言**，
//      不复刻 GL「驱逐在用缓冲→数值归零」缺陷。
//
// 运行环境：ctest 注册带 MYLIB_RHI_VK_VALIDATION=1。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/context.h"
#include "rhi/backend_registry.h"
#include "rhi/vulkan/vk_backend.h"
#include "rhi/vulkan/vk_buffer_pool.h"
#include "rhi/vulkan/vk_context.h"
#include "rhi/vulkan/vk_device.h"
#include "rhi/vulkan/vk_resources.h"
#include "rhi/vulkan/vk_utils.h"
#include "message/print.hpp"

#include <cstdint>
#include <iostream>
#include <memory>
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

// 脚本化溢出池：覆写 vram_usage_pct 以确定性驱动溢出状态机（对齐
// gl_buffer_pool 的 protected virtual 测试钩子设计，无需真实显存贴边）
class scripted_vk_pool : public rhi::vulkan::vk_buffer_pool {
public:
    using rhi::vulkan::vk_buffer_pool::vk_buffer_pool;
    int forced_pct = -1;   // -1 = 采样失败语义（状态保持）
protected:
    int vram_usage_pct() override { return forced_pct; }
};

class vk_resources_fixture : public debug::test::test_fixture {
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
            std::cout << "  [SETUP-FAIL] initialize 失败\n";
            return;
        }
        device_ = context_->get_device();
    }

    void tear_down() override {
        device_.reset();
        if (context_) {
            context_->shutdown();
            context_.reset();
        }
    }

    std::unique_ptr<rhi::context> context_;
    std::unique_ptr<rhi::device> device_;
};

// 数值一致性校验（溢出模式下数值一致性断言的核心工具）
bool values_equal(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    return a.size() == b.size() && a == b;
}

} // namespace

// ------------------------------------------------------------------------------
// 用例1：host-visible 缓冲 map/unmap/upload/readback 往返
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, buffer_host_visible_roundtrip) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    auto buf = device_->create_buffer(1024, rhi::buffer_type::storage,
                                      rhi::buffer_usage::storage_buffer,
                                      rhi::memory_property::host_visible |
                                      rhi::memory_property::host_coherent);
    DEBUG_ASSERT_TRUE(buf != nullptr);
    DEBUG_EXPECT_EQ(buf->get_size(), 1024u);
    DEBUG_EXPECT_TRUE(buf->get_type() == rhi::buffer_type::storage);

    // 原生句柄非空（VkBuffer）
    auto* vk_buf = dynamic_cast<rhi::vulkan::vk_buffer*>(buf.get());
    DEBUG_ASSERT_TRUE(vk_buf != nullptr);
    DEBUG_EXPECT_TRUE(vk_buf->get_native_handle() != nullptr);
    DEBUG_EXPECT_TRUE(vk_buf->is_valid_handle());
    DEBUG_EXPECT_TRUE(vk_buf->is_host_visible());

    // map → 写 → unmap → readback 往返
    std::vector<uint32_t> pattern(256);
    for (uint32_t i = 0; i < pattern.size(); ++i) pattern[i] = i * 7u + 1u;

    void* mapped = buf->map();
    DEBUG_ASSERT_TRUE(mapped != nullptr);
    std::memcpy(mapped, pattern.data(), pattern.size() * sizeof(uint32_t));
    buf->unmap();

    std::vector<uint32_t> readback(256, 0);
    DEBUG_EXPECT_TRUE(buf->readback_data(readback.data(),
                                         readback.size() * sizeof(uint32_t)));
    for (size_t i = 0; i < pattern.size(); ++i) {
        DEBUG_EXPECT_EQ(readback[i], pattern[i]);
    }

    // 边界：越界读回返回 false
    std::vector<uint8_t> tmp(16);
    DEBUG_EXPECT_FALSE(buf->readback_data(tmp.data(), 16, 1024));  // offset+size 越界

    expect_validation_clean("buffer_host_visible");
}

// ------------------------------------------------------------------------------
// 用例2：staging 上传/读回往返（device 抽象接口路径，对齐 GL/DX12 口径）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, staging_upload_download_roundtrip) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    const size_t count = 512;
    std::vector<float> input(count);
    for (size_t i = 0; i < count; ++i) input[i] = static_cast<float>(i) * 0.5f - 100.0f;

    auto staging = device_->create_staging_buffer(count * sizeof(float),
                                                  rhi::buffer_type::storage,
                                                  rhi::staging_direction::bidirectional);
    DEBUG_ASSERT_TRUE(staging != nullptr);

    // 上传（map→memcpy→unmap，溢出态先 ensure_storage 的 C4 链路）
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(staging.get(), input.data(),
                                                    input.size() * sizeof(float)));

    // 读回（queue idle + map 读）
    std::vector<float> output(count, -1.0f);
    DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(staging.get(), output.data(),
                                                        output.size() * sizeof(float)));
    for (size_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(output[i], input[i], 1e-6f);
    }

    // 批量读回路径（download_buffers_from_gpu 覆写）
    std::vector<float> output2(count, -1.0f);
    rhi::device::download_request req;
    req.staging = staging.get();
    req.out_data = output2.data();
    req.size = output2.size() * sizeof(float);
    DEBUG_EXPECT_TRUE(device_->download_buffers_from_gpu({req}));
    for (size_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(output2[i], input[i], 1e-6f);
    }

    expect_validation_clean("staging_roundtrip");
}

// ------------------------------------------------------------------------------
// 用例3：device-local 缓冲的原生 staging 拷贝往返（GPU 路径）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, device_local_staging_roundtrip) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    const size_t count = 1024;
    std::vector<uint32_t> input(count);
    for (size_t i = 0; i < count; ++i) input[i] = static_cast<uint32_t>(0xDEAD0000u + i);

    // device-local 目标（非 host-visible）
    auto dev_buf = device_->create_buffer(count * sizeof(uint32_t),
                                          rhi::buffer_type::storage,
                                          rhi::buffer_usage::storage_buffer,
                                          rhi::memory_property::device_local);
    DEBUG_ASSERT_TRUE(dev_buf != nullptr);
    auto* vk_dev_buf = dynamic_cast<rhi::vulkan::vk_buffer*>(dev_buf.get());
    DEBUG_ASSERT_TRUE(vk_dev_buf != nullptr);
    DEBUG_EXPECT_FALSE(vk_dev_buf->is_host_visible());

    auto* vk_dev = dynamic_cast<rhi::vulkan::vk_device*>(device_.get());
    DEBUG_ASSERT_TRUE(vk_dev != nullptr);

    // 上传（内部 staging + 一次性提交拷贝）
    DEBUG_EXPECT_TRUE(vk_dev->upload_to_device_local(dev_buf.get(), input.data(),
                                                     input.size() * sizeof(uint32_t)));
    // 读回（内部 staging 反向拷贝）
    std::vector<uint32_t> output(count, 0);
    DEBUG_EXPECT_TRUE(vk_dev->readback_from_device_local(dev_buf.get(), output.data(),
                                                         output.size() * sizeof(uint32_t)));
    for (size_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_EQ(output[i], input[i]);
    }

    // 抽象接口 readback_data 同样可用（内部 staging 路径）
    std::vector<uint32_t> output2(count, 0);
    DEBUG_EXPECT_TRUE(dev_buf->readback_data(output2.data(),
                                             output2.size() * sizeof(uint32_t)));
    for (size_t i = 0; i < count; ++i) {
        DEBUG_EXPECT_EQ(output2[i], input[i]);
    }

    expect_validation_clean("device_local_roundtrip");
}

// ------------------------------------------------------------------------------
// 用例4：纹理上传/读回像素往返（layout 状态机 + 屏障全程零 validation error）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, texture_upload_readback_roundtrip) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    const uint32_t W = 8, H = 8;
    auto tex = device_->create_texture(rhi::texture_type::texture_2d,
                                       rhi::texture_format::r8g8b8a8_unorm,
                                       rhi::extents3d{W, H, 1}, 1, 1,
                                       rhi::texture_usage::sampled |
                                       rhi::texture_usage::transfer_src |
                                       rhi::texture_usage::transfer_dst);
    DEBUG_ASSERT_TRUE(tex != nullptr);

    auto* vk_tex = dynamic_cast<rhi::vulkan::vk_texture*>(tex.get());
    DEBUG_ASSERT_TRUE(vk_tex != nullptr);
    DEBUG_EXPECT_TRUE(vk_tex->get_native_handle() != nullptr);
    DEBUG_EXPECT_TRUE(vk_tex->get_layout() == VK_IMAGE_LAYOUT_UNDEFINED);

    // 上传像素图案
    std::vector<uint8_t> pixels(W * H * 4);
    for (uint32_t i = 0; i < W * H; ++i) {
        pixels[i * 4 + 0] = static_cast<uint8_t>(i);
        pixels[i * 4 + 1] = static_cast<uint8_t>(255 - i);
        pixels[i * 4 + 2] = static_cast<uint8_t>(i * 3);
        pixels[i * 4 + 3] = 255;
    }
    tex->upload_data(pixels.data(), 0);
    // 上传后 layout 迁移到 SHADER_READ_ONLY（状态机可观察）
    DEBUG_EXPECT_TRUE(vk_tex->get_layout() == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    // 读回全图，逐像素比对
    std::vector<uint8_t> out(W * H * 4, 0);
    DEBUG_EXPECT_TRUE(tex->readback_pixels(out.data(), rhi::texture_format::r8g8b8a8_unorm,
                                           0, 0, W, H, 0));
    DEBUG_EXPECT_TRUE(values_equal(pixels, out));

    // 二次上传（layout 非 UNDEFINED 路径）→ 再读回仍一致
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = static_cast<uint8_t>(pixels[i] + 1);
    }
    tex->upload_data(pixels.data(), 0);
    std::vector<uint8_t> out2(W * H * 4, 0);
    DEBUG_EXPECT_TRUE(tex->readback_pixels(out2.data(), rhi::texture_format::r8g8b8a8_unorm,
                                           0, 0, W, H, 0));
    DEBUG_EXPECT_TRUE(values_equal(pixels, out2));

    expect_validation_clean("texture_roundtrip");
}

// ------------------------------------------------------------------------------
// 用例5：sampler 原生创建（VkSampler）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, sampler_native_create) {
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    auto s = device_->create_sampler(rhi::filter_mode::linear, rhi::filter_mode::linear,
                                     rhi::address_mode::repeat, rhi::address_mode::repeat,
                                     rhi::address_mode::repeat, rhi::compare_op::less);
    DEBUG_ASSERT_TRUE(s != nullptr);
    auto* vk_s = dynamic_cast<rhi::vulkan::vk_sampler*>(s.get());
    DEBUG_ASSERT_TRUE(vk_s != nullptr);
    DEBUG_EXPECT_TRUE(vk_s->get_vk_sampler() != VK_NULL_HANDLE);

    // 比较采样器（compare_op != never）同样可建
    auto s2 = device_->create_sampler(rhi::filter_mode::nearest, rhi::filter_mode::nearest,
                                      rhi::address_mode::clamp_to_edge,
                                      rhi::address_mode::clamp_to_edge,
                                      rhi::address_mode::clamp_to_edge,
                                      rhi::compare_op::never);
    DEBUG_ASSERT_TRUE(s2 != nullptr);

    expect_validation_clean("sampler");
}

// ------------------------------------------------------------------------------
// 用例6：C4 溢出三接口状态机 + 使用期数值一致性
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, overflow_interface_state_machine) {
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    auto buf = device_->create_buffer(4096, rhi::buffer_type::storage,
                                      rhi::buffer_usage::storage_buffer,
                                      rhi::memory_property::host_visible |
                                      rhi::memory_property::host_coherent);
    DEBUG_ASSERT_TRUE(buf != nullptr);
    auto* vk_buf = dynamic_cast<rhi::vulkan::vk_buffer*>(buf.get());
    DEBUG_ASSERT_TRUE(vk_buf != nullptr);

    // 初始：非溢出、存储驻留
    DEBUG_EXPECT_FALSE(vk_buf->is_overflow());
    DEBUG_EXPECT_FALSE(vk_buf->is_storage_released());
    const void* handle_before = vk_buf->get_native_handle();
    DEBUG_EXPECT_TRUE(handle_before != nullptr);

    // 标记溢出 → 释放 VRAM（对象身份保留）
    vk_buf->set_overflow(true);
    DEBUG_EXPECT_TRUE(vk_buf->is_overflow());
    vk_buf->release_storage();
    DEBUG_EXPECT_TRUE(vk_buf->is_storage_released());
    DEBUG_EXPECT_TRUE(vk_buf->get_vk_buffer() == VK_NULL_HANDLE);
    DEBUG_EXPECT_TRUE(vk_buf->get_native_handle() == nullptr);   // VRAM 已释放
    // 幂等：二次 release 无副作用
    vk_buf->release_storage();
    DEBUG_EXPECT_TRUE(vk_buf->is_storage_released());

    // 使用期：upload 路径 ensure_storage 重建 → 数值一致
    std::vector<uint32_t> data(512);
    for (size_t i = 0; i < data.size(); ++i) data[i] = static_cast<uint32_t>(1000 + i);
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(buf.get(), data.data(),
                                                    data.size() * sizeof(uint32_t)));
    DEBUG_EXPECT_FALSE(vk_buf->is_storage_released());   // 重建成功
    DEBUG_EXPECT_TRUE(vk_buf->get_vk_buffer() != VK_NULL_HANDLE);  // 句柄非 NULL（GL 缺陷对照）

    std::vector<uint32_t> out(data.size(), 0);
    DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(buf.get(), out.data(),
                                                        out.size() * sizeof(uint32_t)));
    for (size_t i = 0; i < data.size(); ++i) {
        DEBUG_EXPECT_EQ(out[i], data[i]);   // 溢出使用期数值一致性
    }

    // 再次释放（回池语义）→ 再上传 B 组数据 → 读回 B 一致
    vk_buf->release_storage();
    DEBUG_EXPECT_TRUE(vk_buf->is_storage_released());
    std::vector<uint32_t> data2(data.size());
    for (size_t i = 0; i < data2.size(); ++i) data2[i] = static_cast<uint32_t>(70000 + i);
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(buf.get(), data2.data(),
                                                    data2.size() * sizeof(uint32_t)));
    std::vector<uint32_t> out2(data2.size(), 0);
    DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(buf.get(), out2.data(),
                                                        out2.size() * sizeof(uint32_t)));
    for (size_t i = 0; i < data2.size(); ++i) {
        DEBUG_EXPECT_EQ(out2[i], data2[i]);
    }

    // ensure_storage 幂等（已驻留时直接 true）
    DEBUG_EXPECT_TRUE(vk_buf->ensure_storage());
    DEBUG_EXPECT_FALSE(vk_buf->is_storage_released());

    expect_validation_clean("overflow_interface");
}

// ------------------------------------------------------------------------------
// 用例7：C4 端到端触发链路（池 → 溢出 → upload/dispatch 语义 → 回池释放 →
//        复用恢复）+ 溢出模式下数值一致性（不复刻 GL 驱逐在用缓冲缺陷）
// ------------------------------------------------------------------------------
DEBUG_TEST_F(vk_resources_fixture, overflow_end_to_end_trigger) {
    DEBUG_ASSERT_TRUE(context_ != nullptr);
    DEBUG_ASSERT_TRUE(device_ != nullptr);

    auto pool = std::make_shared<scripted_vk_pool>(
        dynamic_cast<rhi::vulkan::vk_device*>(device_.get())->get_core());
    pool->reset();

    const size_t bytes = 64 * 1024;
    std::vector<uint8_t> payload_a(bytes, 0xA1);
    std::vector<uint8_t> payload_b(bytes, 0xB2);
    std::vector<uint8_t> payload_c(bytes, 0xC3);
    std::vector<uint8_t> payload_d(bytes, 0xD4);

    // ── 阶段1：非溢出模式（使用率 10%）────────────────────────────────────
    pool->forced_pct = 10;
    auto t1 = pool->acquire(bytes);
    DEBUG_ASSERT_TRUE(!!t1.buffer);
    if (!t1.buffer) return;
    auto* raw1 = t1.buffer.get();
    auto* vk_raw1 = dynamic_cast<rhi::vulkan::vk_buffer*>(raw1);
    DEBUG_ASSERT_TRUE(vk_raw1 != nullptr);
    DEBUG_EXPECT_FALSE(vk_raw1->is_overflow());
    DEBUG_EXPECT_FALSE(vk_raw1->is_storage_released());  // 正常驻留

    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(raw1, payload_a.data(), bytes));
    // 【在用缓冲不被驱逐】持用期间存储必须驻留、句柄非 NULL
    DEBUG_EXPECT_FALSE(vk_raw1->is_storage_released());
    DEBUG_EXPECT_TRUE(vk_raw1->get_vk_buffer() != VK_NULL_HANDLE);
    {
        std::vector<uint8_t> out(bytes, 0);
        DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(raw1, out.data(), bytes));
        DEBUG_EXPECT_TRUE(values_equal(payload_a, out));   // 非溢出数值一致
    }

    // ── 阶段2：进入溢出模式（使用率 95%）→ 新缓冲不自驻 VRAM ──────────────
    pool->forced_pct = 95;
    auto t2 = pool->acquire(bytes);
    DEBUG_ASSERT_TRUE(!!t2.buffer);
    if (!t2.buffer) return;
    auto* raw2 = t2.buffer.get();
    auto* vk_raw2 = dynamic_cast<rhi::vulkan::vk_buffer*>(raw2);
    DEBUG_ASSERT_TRUE(vk_raw2 != nullptr);
    DEBUG_EXPECT_TRUE(vk_raw2->is_overflow());            // 溢出标记生效

    // 溢出模式下使用期：upload 先 ensure（C4 链路）→ 数值一致（核心断言）
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(raw2, payload_b.data(), bytes));
    DEBUG_EXPECT_FALSE(vk_raw2->is_storage_released());   // 使用期已重建
    DEBUG_EXPECT_TRUE(vk_raw2->get_vk_buffer() != VK_NULL_HANDLE);  // 句柄非 NULL
    {
        std::vector<uint8_t> out(bytes, 0);
        DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(raw2, out.data(), bytes));
        DEBUG_EXPECT_TRUE(values_equal(payload_b, out));   // ★溢出模式数值一致性
    }

    // 释放（gpu_tensor 析构 → pending 延迟退役）
    rhi::buffer* raw_pooled = raw2;
    t2 = {};
    DEBUG_EXPECT_EQ(pool->pending_count(), 1u);
    pool->retire_until(pool->current_submit_seq());
    DEBUG_EXPECT_EQ(pool->pending_count(), 0u);
    // 回池确认（GPU 已完成）→ 溢出缓冲释放 VRAM（数据驻留 host_data 语义）
    DEBUG_EXPECT_TRUE(vk_raw2->is_storage_released());

    // ── 阶段3：溢出模式下复用 → 上传 C → 数值一致（复用路径不复刻缺陷）────
    auto t3 = pool->acquire(bytes);
    DEBUG_ASSERT_TRUE(!!t3.buffer);
    if (!t3.buffer) return;
    DEBUG_EXPECT_TRUE(t3.buffer.get() == raw_pooled);     // 同桶复用同一对象
    auto* vk_raw3 = dynamic_cast<rhi::vulkan::vk_buffer*>(t3.buffer.get());
    DEBUG_ASSERT_TRUE(vk_raw3 != nullptr);
    DEBUG_EXPECT_TRUE(vk_raw3->is_overflow());
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(t3.buffer.get(), payload_c.data(), bytes));
    DEBUG_EXPECT_FALSE(vk_raw3->is_storage_released());
    {
        std::vector<uint8_t> out(bytes, 0);
        DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(t3.buffer.get(), out.data(), bytes));
        DEBUG_EXPECT_TRUE(values_equal(payload_c, out));  // ★复用后数值一致
    }

    // ── 阶段4：使用率回落（10%）→ 退出溢出 → 复用恢复 VRAM 驻留 ───────────
    t3 = {};
    pool->retire_until(pool->current_submit_seq());
    pool->forced_pct = 10;
    auto t4 = pool->acquire(bytes);
    DEBUG_ASSERT_TRUE(!!t4.buffer);
    if (!t4.buffer) return;
    DEBUG_EXPECT_TRUE(t4.buffer.get() == raw_pooled);
    auto* vk_raw4 = dynamic_cast<rhi::vulkan::vk_buffer*>(t4.buffer.get());
    DEBUG_ASSERT_TRUE(vk_raw4 != nullptr);
    DEBUG_EXPECT_FALSE(vk_raw4->is_overflow());           // 退出溢出
    DEBUG_EXPECT_FALSE(vk_raw4->is_storage_released());   // 复用时已 ensure 恢复驻留
    DEBUG_EXPECT_TRUE(device_->upload_buffer_to_gpu(t4.buffer.get(), payload_d.data(), bytes));
    {
        std::vector<uint8_t> out(bytes, 0);
        DEBUG_EXPECT_TRUE(device_->download_buffer_from_gpu(t4.buffer.get(), out.data(), bytes));
        DEBUG_EXPECT_TRUE(values_equal(payload_d, out));  // 恢复期数值一致
    }
    t4 = {};
    pool->retire_until(pool->current_submit_seq());

    // ── 阶段5：采样失败（-1）状态保持（防自激振荡，同 GL 语义）─────────────
    pool->forced_pct = -1;
    auto t5 = pool->acquire(bytes);
    DEBUG_ASSERT_TRUE(!!t5.buffer);
    if (t5.buffer) {
        auto* vk_raw5 = dynamic_cast<rhi::vulkan::vk_buffer*>(t5.buffer.get());
        DEBUG_ASSERT_TRUE(vk_raw5 != nullptr);
        DEBUG_EXPECT_FALSE(vk_raw5->is_overflow());       // 未进入溢出（状态保持）
        t5 = {};
    }
    pool->retire_until(pool->current_submit_seq());

    // 池统计非空（含 evicted 关键字，对齐 DX12 stats 口径）
    const std::string stats = pool->stats_summary();
    DEBUG_EXPECT_TRUE(stats.find("created") != std::string::npos);
    DEBUG_EXPECT_TRUE(stats.find("evicted") != std::string::npos);

    pool.reset();   // 池先于 context 销毁（生命周期契约）
    expect_validation_clean("overflow_e2e");
}

// ------------------------------------------------------------------------------
// 主函数
// ------------------------------------------------------------------------------
int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    print(MES::_inf, "=== Vulkan 资源/上传读回/溢出测试（T4b）===");
    return debug::test::run_all_tests(config);
}
