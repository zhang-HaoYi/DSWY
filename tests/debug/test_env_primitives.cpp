// test_env_primitives.cpp - T3 输出原语统一测试
//
// 覆盖：统一 env 真值表 / 原始值与规范化读取 / DSWY_DEBUG_LOG_LEVEL 生效 /
// rhi::debug::debug_level 到 MES::print_type 映射（后两项仅调试层开启态编译）。

#include <debug/debug_config.hpp>
#include <debug/test.hpp>
#include <debug/env.hpp>
#include <rhi/debug/rhi_debug_config.h>

#include <cstdlib>
#include <string>

namespace {

void set_probe_env(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    if (value != nullptr && *value != '\0') {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

} // namespace

// 统一真值表：1/on/enable/true/yes 为真（大小写不敏感、去首尾空白），其余为假。
DEBUG_TEST(env_primitives, unified_truth_table) {
    const char* name = DSWY_DEBUG_ENV_TRUTH_PROBE;
    const char* truthy[] = {"1", "on", "ON", "enable", "true", "TRUE", "yes", "  YES  "};
    for (const char* value : truthy) {
        set_probe_env(name, value);
        DEBUG_EXPECT_TRUE(mylib::debug::env_on(name));
    }
    const char* falsy[] = {"0", "off", "disable", "false", "no", "10", "junk", ""};
    for (const char* value : falsy) {
        set_probe_env(name, value);
        DEBUG_EXPECT_FALSE(mylib::debug::env_on(name));
    }
    set_probe_env(name, "");
}

// 路径类 env 走原始值读取（不折叠大小写）；枚举类 env 走规范化读取。
DEBUG_TEST(env_primitives, raw_and_canonical_read) {
    const char* name = DSWY_DEBUG_ENV_RAW_PROBE;
    set_probe_env(name, "AbC  ");
    std::string raw;
    DEBUG_EXPECT_TRUE(mylib::debug::env_on(name, raw));
    DEBUG_EXPECT_STREQ(raw.c_str(), "AbC  ");
    DEBUG_EXPECT_STREQ(mylib::debug::env_canonical(name).c_str(), "abc");
    set_probe_env(name, "");
    DEBUG_EXPECT_FALSE(mylib::debug::env_on(name, raw));
}

#if RHI_DEBUG_ENABLE

// DSWY_DEBUG_LOG_LEVEL 生效：刷新后 get_debug_level 立即变化，非法值回退 info。
// 跨模块未迁移消费点 include/rhi/debug/rhi_debug_config.h 仍读 MYLIB_DEBUG_LOG_LEVEL，
// 故同时写入两侧键名，待该模块迁移后可移除旧键写入。
DEBUG_TEST(env_primitives, log_level_env_takes_effect) {
    const rhi::debug::debug_level restored = rhi::debug::get_debug_level();
    set_probe_env(DSWY_DEBUG_LOG_LEVEL, "verbose");
    set_probe_env("MYLIB_DEBUG_LOG_LEVEL", "verbose");
    DEBUG_EXPECT_TRUE(rhi::debug::refresh_debug_level_from_env() == rhi::debug::debug_level::verbose);
    DEBUG_EXPECT_TRUE(rhi::debug::get_debug_level() == rhi::debug::debug_level::verbose);
    set_probe_env(DSWY_DEBUG_LOG_LEVEL, "WARNING");
    set_probe_env("MYLIB_DEBUG_LOG_LEVEL", "WARNING");
    DEBUG_EXPECT_TRUE(rhi::debug::refresh_debug_level_from_env() == rhi::debug::debug_level::warning);
    set_probe_env(DSWY_DEBUG_LOG_LEVEL, "not-a-level");
    set_probe_env("MYLIB_DEBUG_LOG_LEVEL", "not-a-level");
    DEBUG_EXPECT_TRUE(rhi::debug::refresh_debug_level_from_env() == rhi::debug::debug_level::info);
    set_probe_env(DSWY_DEBUG_LOG_LEVEL, "");
    set_probe_env("MYLIB_DEBUG_LOG_LEVEL", "");
    rhi::debug::set_debug_level(restored);
}

// 级别映射表：RHI_TRACE 出口按级别携带类型，不再一律压平成 MES::_log。
DEBUG_TEST(env_primitives, level_to_print_type_mapping) {
    DEBUG_EXPECT_TRUE(rhi::debug::to_print_type(rhi::debug::debug_level::error) == MES::_err);
    DEBUG_EXPECT_TRUE(rhi::debug::to_print_type(rhi::debug::debug_level::warning) == MES::_war);
    DEBUG_EXPECT_TRUE(rhi::debug::to_print_type(rhi::debug::debug_level::info) == MES::_log);
    DEBUG_EXPECT_TRUE(rhi::debug::to_print_type(rhi::debug::debug_level::verbose) == MES::_inf);
}

#endif

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}