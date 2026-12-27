// ==============================================================================
// test_rhi_compat.cpp
// RHI 变量别名兼容与调试开关验收（debug::test 框架）
//
// 覆盖：
//   1. DSWY_* 规范名与 MYLIB_* / RHI_* 旧别名同值（编译期与运行期）
//   2. 调试/性能开关默认值保持既有 Debug/Release 口径（单一派生来源）
//   3. 诊断环境变量规范键与旧键字符串登记正确
//   4. 新键优先、旧键回退的真实读取：T15_PROF、GL submit executor、VK validation、
//      描述符堆池/缓存开关、RHI_GL_* / RHI_DESC_CACHE_* 等（含环境恢复）
//   5. 抽象 submitter 队列路由默认空桩
//
// 环境变量写入使用平台封装（Windows _putenv_s，其它平台 setenv/unsetenv），
// 并由 scoped_env 在用例结束时恢复原值/原未设置状态。
// ==============================================================================
#include "debug/test.hpp"
#include "rhi/debug/rhi_debug_config.h"
#include "rhi/types.h"
#include "rhi/fp16_env.h"
#include "rhi/command_queue.h"
#include "rhi/compute_shader.h"
#include "rhi/opengl/gl_submit_executor.h"
#if defined(_WIN32) || defined(_WIN64)
#  include "rhi/directx12/dx12_descriptor_set.h"
#endif

#include <cstdlib>
#include <optional>
#include <string>

// ---- 编译期契约：规范名必须存在，旧别名必须与新名同源 ----
#ifndef DSWY_API
#  error "DSWY_API 未定义：rhi 公共头必须包含 include/config.hpp"
#endif
#ifndef DSWY_PERF_FENCE_STATS
#  error "DSWY_PERF_FENCE_STATS 未统合登记"
#endif
#ifndef DSWY_RHI_DEBUG_ENABLE
#  error "DSWY_RHI_DEBUG_ENABLE 未统合登记"
#endif

#if defined(DSWY_RHI_HAS_OPENGL) && !defined(MYLIB_RHI_HAS_OPENGL)
#  error "DSWY_RHI_HAS_OPENGL 存在时 MYLIB_RHI_HAS_OPENGL 别名必须同值"
#endif
#if defined(MYLIB_RHI_HAS_OPENGL) && !defined(DSWY_RHI_HAS_OPENGL)
#  error "MYLIB_RHI_HAS_OPENGL 输入必须归一化到 DSWY_RHI_HAS_OPENGL"
#endif
#if defined(DSWY_RHI_HAS_DX12) && !defined(MYLIB_RHI_HAS_DX12)
#  error "DSWY_RHI_HAS_DX12 存在时 MYLIB_RHI_HAS_DX12 别名必须同值"
#endif
#if defined(DSWY_RHI_HAS_VULKAN) && !defined(MYLIB_RHI_HAS_VULKAN)
#  error "DSWY_RHI_HAS_VULKAN 存在时 MYLIB_RHI_HAS_VULKAN 别名必须同值"
#endif
#if defined(RHI_DEBUG_ENABLE) && (RHI_DEBUG_ENABLE != DSWY_RHI_DEBUG_ENABLE)
#  error "RHI_DEBUG_ENABLE 旧别名必须与 DSWY_RHI_DEBUG_ENABLE 同值"
#endif
#if defined(RHI_HOOK_ENABLE) && (RHI_HOOK_ENABLE != DSWY_RHI_HOOK_ENABLE)
#  error "RHI_HOOK_ENABLE 旧别名必须与 DSWY_RHI_HOOK_ENABLE 同值"
#endif
#if defined(MYLIB_PERF_FENCE_STATS) && (MYLIB_PERF_FENCE_STATS != DSWY_PERF_FENCE_STATS)
#  error "MYLIB_PERF_FENCE_STATS 旧别名必须与 DSWY_PERF_FENCE_STATS 同值"
#endif

namespace {

#if defined(_WIN32) || defined(_WIN64)
void set_env_raw(const char* name, const char* value) {
    _putenv_s(name, value != nullptr ? value : "");
}
void unset_env_raw(const char* name) {
    _putenv_s(name, "");
}
#else
void set_env_raw(const char* name, const char* value) {
    if (value != nullptr) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
}
void unset_env_raw(const char* name) {
    unsetenv(name);
}
#endif

// 环境变量 RAII：构造时记录原值/未设置状态，析构时恢复，避免用例间污染
class scoped_env {
public:
    explicit scoped_env(const char* name) : name_(name) {
        const char* raw = std::getenv(name_.c_str());
        if (raw != nullptr) {
            had_value_ = true;
            old_value_ = raw;
        } else {
            unset_env_raw(name_.c_str());
        }
    }
    ~scoped_env() {
        if (had_value_) {
            set_env_raw(name_.c_str(), old_value_.c_str());
        } else {
            unset_env_raw(name_.c_str());
        }
    }
    scoped_env(const scoped_env&) = delete;
    scoped_env& operator=(const scoped_env&) = delete;

    void set(const char* value) { set_env_raw(name_.c_str(), value); }
    void unset() { unset_env_raw(name_.c_str()); }

private:
    std::string name_;
    bool had_value_ = false;
    std::string old_value_;
};

} // namespace

DEBUG_TEST(rhi_compat, debug_switch_defaults) {
    // fence 统计缺省口径逐位不变（1 = 记账开）
    DEBUG_EXPECT_EQ(DSWY_PERF_FENCE_STATS, 1);
    // RHI 调试层与 present 钩子严格派生自联合调试层主开关
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_RHI_DEBUG_ENABLE),
                    static_cast<int>(DSWY_DEBUG_PROFILE));
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_RHI_HOOK_ENABLE),
                    static_cast<int>(DSWY_DEBUG_PROFILE));
    // 时间轴默认派生：未显式给 DSWY_PERF_PROFILE / DSWY_PERF_TIMELINE 时跟 DSWY_DEBUG_PROFILE
    DEBUG_EXPECT_EQ(static_cast<int>(DSWY_PERF_TIMELINE),
                    static_cast<int>(DSWY_DEBUG_PROFILE));
    // 运行期查询与编译期开关一致
    DEBUG_EXPECT_EQ(rhi::debug::is_debug_enabled(),
                    static_cast<bool>(DSWY_RHI_DEBUG_ENABLE));
}

DEBUG_TEST(rhi_compat, legacy_aliases_equal_canonical) {
    DEBUG_EXPECT_EQ(static_cast<int>(RHI_DEBUG_ENABLE), static_cast<int>(DSWY_RHI_DEBUG_ENABLE));
    DEBUG_EXPECT_EQ(static_cast<int>(RHI_HOOK_ENABLE), static_cast<int>(DSWY_RHI_HOOK_ENABLE));
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_PERF_FENCE_STATS),
                    static_cast<int>(DSWY_PERF_FENCE_STATS));
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_PERF_TIMELINE),
                    static_cast<int>(DSWY_PERF_TIMELINE));
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_DEBUG_PROFILE),
                    static_cast<int>(DSWY_DEBUG_PROFILE));
    DEBUG_EXPECT_EQ(static_cast<int>(MYLIB_RHI_DEBUG_ENABLE),
                    static_cast<int>(DSWY_RHI_DEBUG_ENABLE));
}

DEBUG_TEST(rhi_compat, env_key_registration) {
    // 规范键（字符串登记）
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DEBUG_REPORT) == "DSWY_RHI_DEBUG_REPORT");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_VK_VALIDATION) == "DSWY_RHI_VK_VALIDATION");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DESC_HEAP_POOL) == "DSWY_RHI_DESC_HEAP_POOL");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DESC_CACHE_LARGE) == "DSWY_RHI_DESC_CACHE_LARGE");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_T15_PROF) == "DSWY_RHI_T15_PROF");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_GL_DISPATCH_DEBUG_LOG) == "DSWY_RHI_GL_DISPATCH_DEBUG_LOG");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_GL_FULL_ERROR_CHECK) == "DSWY_RHI_GL_FULL_ERROR_CHECK");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_GL_LEGACY_ALL_BARRIERS) == "DSWY_RHI_GL_LEGACY_ALL_BARRIERS");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_GL_SUBMIT_EXECUTOR) == "DSWY_RHI_GL_SUBMIT_EXECUTOR");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DX12_LEGACY_PER_BARRIERS) == "DSWY_RHI_DX12_LEGACY_PER_BARRIERS");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DESC_CACHE_FORCE_HASH_COLLISION) == "DSWY_RHI_DESC_CACHE_FORCE_HASH_COLLISION");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_DESC_CACHE_NO_BUCKET_COMPARE) == "DSWY_RHI_DESC_CACHE_NO_BUCKET_COMPARE");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_FP16_LEGACY_FP32) == "DSWY_RHI_FP16_LEGACY_FP32");
    DEBUG_EXPECT_TRUE(std::string(DSWY_RHI_SM610_LINALG) == "DSWY_RHI_SM610_LINALG");
    // 旧键登记（无前缀 RHI_* 与 MYLIB_RHI_* 并存，供回退读取）
    DEBUG_EXPECT_TRUE(std::string(MYLIB_RHI_DEBUG_REPORT) == "MYLIB_RHI_DEBUG_REPORT");
    DEBUG_EXPECT_TRUE(std::string(MYLIB_RHI_VK_VALIDATION) == "MYLIB_RHI_VK_VALIDATION");
    DEBUG_EXPECT_TRUE(std::string(MYLIB_RHI_DESC_HEAP_POOL) == "MYLIB_RHI_DESC_HEAP_POOL");
    DEBUG_EXPECT_TRUE(std::string(MYLIB_RHI_DESC_CACHE_LARGE) == "MYLIB_RHI_DESC_CACHE_LARGE");
    DEBUG_EXPECT_TRUE(std::string(MYLIB_T15_PROF) == "MYLIB_T15_PROF");
    DEBUG_EXPECT_TRUE(std::string(RHI_GL_DISPATCH_DEBUG_LOG) == "RHI_GL_DISPATCH_DEBUG_LOG");
    DEBUG_EXPECT_TRUE(std::string(RHI_GL_FULL_ERROR_CHECK) == "RHI_GL_FULL_ERROR_CHECK");
    DEBUG_EXPECT_TRUE(std::string(RHI_GL_LEGACY_ALL_BARRIERS) == "RHI_GL_LEGACY_ALL_BARRIERS");
    DEBUG_EXPECT_TRUE(std::string(RHI_GL_SUBMIT_EXECUTOR) == "RHI_GL_SUBMIT_EXECUTOR");
    DEBUG_EXPECT_TRUE(std::string(RHI_DX12_LEGACY_PER_BARRIERS) == "RHI_DX12_LEGACY_PER_BARRIERS");
    DEBUG_EXPECT_TRUE(std::string(RHI_DESC_CACHE_FORCE_HASH_COLLISION) == "RHI_DESC_CACHE_FORCE_HASH_COLLISION");
    DEBUG_EXPECT_TRUE(std::string(RHI_DESC_CACHE_NO_BUCKET_COMPARE) == "RHI_DESC_CACHE_NO_BUCKET_COMPARE");
    DEBUG_EXPECT_TRUE(std::string(RHI_FP16_LEGACY_FP32) == "RHI_FP16_LEGACY_FP32");
    DEBUG_EXPECT_TRUE(std::string(RHI_SM610_LINALG) == "RHI_SM610_LINALG");
}

DEBUG_TEST(rhi_compat, vk_validation_legacy_env_fallback_and_priority) {
    scoped_env new_key(DSWY_RHI_VK_VALIDATION);
    scoped_env old_key(MYLIB_RHI_VK_VALIDATION);
    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_FALSE(dswy::debug::env_on(DSWY_RHI_VK_VALIDATION));

    // 仅旧键 MYLIB_RHI_VK_VALIDATION（无前缀 RHI_ 体系之外的 MYLIB_ 同名回退键）设置时仍生效
    old_key.set("1");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_RHI_VK_VALIDATION));

    // 新键已设置时优先于旧键（新键为假值时不得回退到旧键真值）
    new_key.set("0");
    DEBUG_EXPECT_FALSE(dswy::debug::env_on(DSWY_RHI_VK_VALIDATION));
    new_key.unset();
    DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_RHI_VK_VALIDATION));

    old_key.unset();
    DEBUG_EXPECT_FALSE(dswy::debug::env_on(DSWY_RHI_VK_VALIDATION));
}

DEBUG_TEST(rhi_compat, t15_prof_legacy_env_fallback_and_priority) {
    scoped_env new_key(DSWY_RHI_T15_PROF);
    scoped_env old_rhi_key("MYLIB_RHI_T15_PROF");
    scoped_env old_legacy_key(MYLIB_T15_PROF);
    new_key.unset();
    old_rhi_key.unset();
    old_legacy_key.unset();
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());

    // 旧键 MYLIB_T15_PROF 精确 "1" 语义
    old_legacy_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::t15_cs_prof::env_enabled());
    old_legacy_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());
    old_legacy_key.set("on");
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());

    // 新键优先：新键 "1" 覆盖旧键 "0"
    new_key.set("1");
    old_legacy_key.set("0");
    DEBUG_EXPECT_TRUE(rhi::t15_cs_prof::env_enabled());
    // 新键 "0" 覆盖旧键 "1"
    new_key.set("0");
    old_legacy_key.set("1");
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());
    // 新键非精确 "1"（"on"）同样不落回旧键
    new_key.set("on");
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());
    new_key.unset();
    old_legacy_key.unset();
    DEBUG_EXPECT_FALSE(rhi::t15_cs_prof::env_enabled());
#if defined(_WIN32) || defined(_WIN64)
    // DX12 描述符 T15 打点同源逻辑
    scoped_env dx_new_key(DSWY_RHI_T15_PROF);
    scoped_env dx_old_key(MYLIB_T15_PROF);
    dx_new_key.unset();
    dx_old_key.unset();
    dx_old_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::directx12::t15_prof::env_enabled());
    dx_new_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::directx12::t15_prof::env_enabled());
    dx_new_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::directx12::t15_prof::env_enabled());
    dx_new_key.unset();
    dx_old_key.unset();
    DEBUG_EXPECT_FALSE(rhi::directx12::t15_prof::env_enabled());
#endif
}

DEBUG_TEST(rhi_compat, gl_submit_executor_legacy_env_fallback_and_first_char_semantics) {
    scoped_env new_key(DSWY_RHI_GL_SUBMIT_EXECUTOR);
    scoped_env old_key(RHI_GL_SUBMIT_EXECUTOR);
    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());  // 缺省开

    // 基线语义：值首字符为 '0' 关闭；"off"/"1" 等首字符非 '0' 仍为开
    old_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::opengl::gl_submit_executor::env_enabled());
    old_key.set("01");
    DEBUG_EXPECT_FALSE(rhi::opengl::gl_submit_executor::env_enabled());
    old_key.set("off");
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());
    old_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());

    // 新键优先
    old_key.set("0");
    new_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());
    old_key.set("1");
    new_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::opengl::gl_submit_executor::env_enabled());
    new_key.set("off");
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());

    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_TRUE(rhi::opengl::gl_submit_executor::env_enabled());
}

DEBUG_TEST(rhi_compat, env_on_compat_new_key_priority_generic) {
    scoped_env new_key(DSWY_RHI_GL_DISPATCH_DEBUG_LOG);
    scoped_env old_key(RHI_GL_DISPATCH_DEBUG_LOG);
    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_FALSE(dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG));

    old_key.set("1");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG));
    new_key.set("0");
    DEBUG_EXPECT_FALSE(dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG));
    new_key.set("1");
    old_key.set("0");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG));
    new_key.unset();
    old_key.set("1");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on_compat(DSWY_RHI_GL_DISPATCH_DEBUG_LOG, RHI_GL_DISPATCH_DEBUG_LOG));

    // 同类旧键（如 RHI_DESC_CACHE_FORCE_HASH_COLLISION）走同一兼容读取
    scoped_env old_desc(RHI_DESC_CACHE_FORCE_HASH_COLLISION);
    old_desc.unset();
    old_desc.set("1");
    DEBUG_EXPECT_TRUE(dswy::debug::env_on_compat(DSWY_RHI_DESC_CACHE_FORCE_HASH_COLLISION,
                                                 RHI_DESC_CACHE_FORCE_HASH_COLLISION));
}

#if defined(_WIN32) || defined(_WIN64)
DEBUG_TEST(rhi_compat, dx12_desc_heap_pool_legacy_env_fallback_and_priority) {
    scoped_env new_key(DSWY_RHI_DESC_HEAP_POOL);
    scoped_env old_key(MYLIB_RHI_DESC_HEAP_POOL);
    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_TRUE(rhi::directx12::dx12_desc_heap_pool_enabled());  // 缺省开

    old_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::directx12::dx12_desc_heap_pool_enabled());
    old_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::directx12::dx12_desc_heap_pool_enabled());

    // 新键优先：新键 "1" 覆盖旧键 "0"
    old_key.set("0");
    new_key.set("1");
    DEBUG_EXPECT_TRUE(rhi::directx12::dx12_desc_heap_pool_enabled());
    // 新键 "0" 覆盖旧键 "1"
    old_key.set("1");
    new_key.set("0");
    DEBUG_EXPECT_FALSE(rhi::directx12::dx12_desc_heap_pool_enabled());
    new_key.unset();
    old_key.unset();
    DEBUG_EXPECT_TRUE(rhi::directx12::dx12_desc_heap_pool_enabled());
}
#endif

DEBUG_TEST(rhi_compat, legacy_env_keys_read_through_canonical_env) {
    // MYLIB_RHI_DESC_CACHE_LARGE / MYLIB_RHI_DEBUG_REPORT 等无前缀旧键由 env_on 自动回退
    scoped_env old_cache(MYLIB_RHI_DESC_CACHE_LARGE);
    old_cache.unset();
    {
        const char* raw = std::getenv(MYLIB_RHI_DESC_CACHE_LARGE);
        DEBUG_EXPECT_TRUE(raw == nullptr || *raw == 0);
    }
    old_cache.set("0");
    {
        std::string out;
        DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_RHI_DESC_CACHE_LARGE, out));
        DEBUG_EXPECT_TRUE(out == "0");
    }
    old_cache.unset();

    scoped_env old_report(MYLIB_RHI_DEBUG_REPORT);
    old_report.unset();
    old_report.set("legacy-report.txt");
    {
        std::string out;
        DEBUG_EXPECT_TRUE(dswy::debug::env_on(DSWY_RHI_DEBUG_REPORT, out));
        DEBUG_EXPECT_TRUE(out == "legacy-report.txt");
    }
}

DEBUG_TEST(rhi_compat, abstract_queue_routing_defaults) {
    // 就繁原则：DX12 三队列路由能力在抽象 submitter 上声明；GL 等单队列后端为默认空桩
    rhi::gl_submitter sub;
    sub.set_default_queue(rhi::command_queue_type::copy);
    DEBUG_EXPECT_TRUE(sub.default_queue() == rhi::command_queue_type::graphics);
    DEBUG_EXPECT_EQ(sub.submit_count_to(rhi::command_queue_type::copy),
                    static_cast<uint64_t>(0));
    DEBUG_EXPECT_EQ(sub.submit_count_to(rhi::command_queue_type::compute),
                    static_cast<uint64_t>(0));
}

int main(int argc, char** argv) {
    ::debug::test::init(&argc, argv);
    return ::debug::test::run_all_tests();
}
