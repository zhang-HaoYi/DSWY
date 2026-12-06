/// @file test_lingshu_job_object.cpp
/// @brief T11 Job Object 兜底单元测试（debug::test 框架）
///
/// 覆盖：Windows 下创建带 JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 的 Job Object
///       成功、error 为空；assign 空句柄失败但只记错误、不抛异常、不终止进程；
///       重复 create 与析构安全。强杀收割本身无法在单测里安全模拟
///       （Stop-Process -Force 会杀测试进程），靠人工验收 + 代码审查。
///       非 Windows 平台退化为「create 返回 false 且报错」，同样安全。

#include <debug/test.hpp>

#include <string>

#include "roles/job_object_guard.h"

DEBUG_TEST(lingshu_job_object, create_and_flags) {
    lingshu::JobObjectGuard guard;
    DEBUG_EXPECT_FALSE(guard.valid());
#ifdef _WIN32
    DEBUG_EXPECT_TRUE(guard.create());
    DEBUG_EXPECT_TRUE(guard.valid());
    DEBUG_EXPECT_TRUE(guard.error().empty());
    // 真回读内核 Job 对象的 LimitFlags，验证 KILL_ON_JOB_CLOSE 确实置位
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION info = {};
    DEBUG_EXPECT_TRUE(::QueryInformationJobObject(
        guard.native_handle(), JobObjectExtendedLimitInformation,
        &info, sizeof(info), nullptr));
    DEBUG_EXPECT_TRUE(
        (info.BasicLimitInformation.LimitFlags &
         JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE) != 0);
#else
    DEBUG_EXPECT_FALSE(guard.create());
    DEBUG_EXPECT_FALSE(guard.valid());
    DEBUG_EXPECT_TRUE(!guard.error().empty());
#endif
    // 析构 / reset 多次都安全
    guard.reset();
    DEBUG_EXPECT_FALSE(guard.valid());
    guard.reset();
}

DEBUG_TEST(lingshu_job_object, assign_invalid_handle_fails_safely) {
    lingshu::JobObjectGuard guard;
#ifdef _WIN32
    DEBUG_EXPECT_TRUE(guard.create());
    std::string error;
    // 空句柄必须失败但绝不抛异常、绝不终止任何进程（C6：不碰外部实例）
    DEBUG_EXPECT_FALSE(guard.assign(nullptr, &error));
    DEBUG_EXPECT_TRUE(!error.empty());
#endif
    DEBUG_EXPECT_FALSE(guard.assign(nullptr));  // 空 error 指针同样安全
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
