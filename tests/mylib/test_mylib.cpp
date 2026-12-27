/**
 * @file test_mylib.cpp
 * @brief mylib 基础模块测试程序（dswy::result 规范体与 mylib 兼容别名）
 *
 * 覆盖：
 * - dswy::error_code 枚举约定、error_message、to_error_string、is_success
 * - dswy::result<T> 成功与失败、value / value_or / error / message / error_string
 * - dswy::result<void> 成功与失败、自定义错误枚举 E
 * - 旧路径转发头 mylib/result.hpp 可包含，mylib:: 别名可编译可用
 */

#include <debug/test.hpp>

#include "mylib/result.hpp"  // 旧路径转发头置前，验证其自身可独立解析到 dswy/result.hpp
#include "dswy/result.hpp"

#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace {

enum class SampleError {
    success = 0,
    bad_input,
    internal
};

// 失败结果取值抛 bad_optional_access（异常断言宏要求无捕获函数指针）
void expect_throw_on_failed_value() {
    dswy::result<int> failed = dswy::result<int>::failure(dswy::error_code::io_error);
    (void)failed.value();
}

} // namespace

// 错误码约定：首项 0 为成功，默认文字描述与自定义枚举回退
DEBUG_TEST(result, error_code_basic) {
    DEBUG_EXPECT_EQ(static_cast<int>(dswy::error_code::success), 0);
    DEBUG_EXPECT_TRUE(dswy::is_success(dswy::error_code::success));
    DEBUG_EXPECT_FALSE(dswy::is_success(dswy::error_code::unknown));
    DEBUG_EXPECT_FALSE(dswy::is_success(dswy::error_code::internal_error));

    DEBUG_EXPECT_TRUE(dswy::is_success(SampleError::success));
    DEBUG_EXPECT_FALSE(dswy::is_success(SampleError::bad_input));

    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::success).c_str(), "成功");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::invalid_argument).c_str(), "无效参数");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::null_pointer).c_str(), "空指针");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::not_found).c_str(), "未找到");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::already_exists).c_str(), "已存在");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::not_initialized).c_str(), "未初始化");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::out_of_range).c_str(), "越界");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::io_error).c_str(), "IO 错误");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::parse_error).c_str(), "解析错误");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::serialization_error).c_str(), "序列化错误");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::unsupported).c_str(), "不支持");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::unavailable).c_str(), "不可用");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::timeout).c_str(), "超时");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::cancelled).c_str(), "已取消");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::internal_error).c_str(), "内部错误");
    DEBUG_EXPECT_STREQ(dswy::error_message(dswy::error_code::unknown).c_str(), "未知错误");

    // 自定义枚举走通用回退：错误码(底层值)
    DEBUG_EXPECT_STREQ(dswy::error_message(SampleError::bad_input).c_str(), "错误码(1)");
    DEBUG_EXPECT_STREQ(dswy::to_error_string(-7).c_str(), "-7");
    DEBUG_EXPECT_STREQ(dswy::to_error_string(42).c_str(), "42");
}

// result<T> 成功路径：ok / has_value / value / value_or / error_string
DEBUG_TEST(result, value_success) {
    dswy::result<int> value = dswy::result<int>::success(42);

    DEBUG_EXPECT_TRUE(value.ok());
    DEBUG_EXPECT_TRUE(value.has_value());
    DEBUG_EXPECT_TRUE(static_cast<bool>(value));
    DEBUG_EXPECT_EQ(value.value(), 42);
    DEBUG_EXPECT_EQ(value.value_or(7), 42);
    DEBUG_EXPECT_TRUE(value.error() == dswy::error_code::success);
    DEBUG_EXPECT_STREQ(value.message().c_str(), "");
    DEBUG_EXPECT_STREQ(value.error_string().c_str(), "OK");

    dswy::result<std::string> text = dswy::result<std::string>::success("payload");
    DEBUG_EXPECT_TRUE(text.ok());
    DEBUG_EXPECT_STREQ(text.value().c_str(), "payload");
    DEBUG_EXPECT_STREQ(text.value_or("fallback").c_str(), "payload");

    // 默认构造：错误码为 0（成功态），但无值
    dswy::result<int> empty;
    DEBUG_EXPECT_TRUE(empty.ok());
    DEBUG_EXPECT_FALSE(empty.has_value());
}

// result<T> 失败路径：错误码、消息、error_string 回退与取值异常
DEBUG_TEST(result, value_failure) {
    dswy::result<int> failed = dswy::result<int>::failure(dswy::error_code::not_found);

    DEBUG_EXPECT_FALSE(failed.ok());
    DEBUG_EXPECT_FALSE(failed.has_value());
    DEBUG_EXPECT_FALSE(static_cast<bool>(failed));
    DEBUG_EXPECT_TRUE(failed.error() == dswy::error_code::not_found);
    DEBUG_EXPECT_STREQ(failed.message().c_str(), "");
    DEBUG_EXPECT_STREQ(failed.error_string().c_str(), "未找到");
    DEBUG_EXPECT_EQ(failed.value_or(9), 9);

    dswy::result<int> with_message =
        dswy::result<int>::failure(dswy::error_code::io_error, "读取失败");
    DEBUG_EXPECT_FALSE(with_message.ok());
    DEBUG_EXPECT_TRUE(with_message.error() == dswy::error_code::io_error);
    DEBUG_EXPECT_STREQ(with_message.message().c_str(), "读取失败");
    DEBUG_EXPECT_STREQ(with_message.error_string().c_str(), "读取失败");
    DEBUG_EXPECT_EQ(with_message.value_or(11), 11);

    DEBUG_EXPECT_THROW(expect_throw_on_failed_value(), bad_optional_access);
}

// result<T, 自定义 E>：领域错误枚举可作 E 参数
DEBUG_TEST(result, custom_error_type) {
    dswy::result<int, SampleError> ok_value =
        dswy::result<int, SampleError>::success(5);
    DEBUG_EXPECT_TRUE(ok_value.ok());
    DEBUG_EXPECT_EQ(ok_value.value(), 5);
    DEBUG_EXPECT_TRUE(ok_value.error() == SampleError::success);

    dswy::result<int, SampleError> bad_value =
        dswy::result<int, SampleError>::failure(SampleError::bad_input, "参数非法");
    DEBUG_EXPECT_FALSE(bad_value.ok());
    DEBUG_EXPECT_TRUE(bad_value.error() == SampleError::bad_input);
    DEBUG_EXPECT_STREQ(bad_value.error_string().c_str(), "参数非法");

    dswy::result<int, SampleError> plain_bad =
        dswy::result<int, SampleError>::failure(SampleError::internal);
    DEBUG_EXPECT_STREQ(plain_bad.error_string().c_str(), "错误码(2)");
    DEBUG_EXPECT_EQ(plain_bad.value_or(3), 3);
}

// result<void> 成功与失败路径
DEBUG_TEST(result, void_success_and_failure) {
    dswy::result<void> ok_result = dswy::result<void>::success();
    DEBUG_EXPECT_TRUE(ok_result.ok());
    DEBUG_EXPECT_TRUE(static_cast<bool>(ok_result));
    DEBUG_EXPECT_TRUE(ok_result.error() == dswy::error_code::success);
    DEBUG_EXPECT_STREQ(ok_result.message().c_str(), "");
    DEBUG_EXPECT_STREQ(ok_result.error_string().c_str(), "OK");

    dswy::result<void> failed = dswy::result<void>::failure(dswy::error_code::timeout);
    DEBUG_EXPECT_FALSE(failed.ok());
    DEBUG_EXPECT_FALSE(static_cast<bool>(failed));
    DEBUG_EXPECT_TRUE(failed.error() == dswy::error_code::timeout);
    DEBUG_EXPECT_STREQ(failed.message().c_str(), "");
    DEBUG_EXPECT_STREQ(failed.error_string().c_str(), "超时");

    dswy::result<void> with_message =
        dswy::result<void>::failure(dswy::error_code::cancelled, "用户取消");
    DEBUG_EXPECT_FALSE(with_message.ok());
    DEBUG_EXPECT_STREQ(with_message.message().c_str(), "用户取消");
    DEBUG_EXPECT_STREQ(with_message.error_string().c_str(), "用户取消");

    dswy::result<void, SampleError> custom =
        dswy::result<void, SampleError>::failure(SampleError::internal);
    DEBUG_EXPECT_FALSE(custom.ok());
    DEBUG_EXPECT_TRUE(custom.error() == SampleError::internal);
    DEBUG_EXPECT_STREQ(custom.error_string().c_str(), "错误码(2)");

    dswy::result<void, SampleError> custom_ok = dswy::result<void, SampleError>::success();
    DEBUG_EXPECT_TRUE(custom_ok.ok());
    DEBUG_EXPECT_TRUE(custom_ok.error() == SampleError::success);
    DEBUG_EXPECT_STREQ(custom_ok.error_string().c_str(), "OK");
}

// 旧路径 mylib/result.hpp 兼容：mylib:: 别名与 dswy:: 规范名同型同语义
DEBUG_TEST(result, mylib_alias_compatible) {
    static_assert(std::is_same_v<mylib::result<int>, dswy::result<int>>);
    static_assert(std::is_same_v<mylib::result<void>, dswy::result<void>>);
    static_assert(std::is_same_v<mylib::error_code, dswy::error_code>);

    mylib::result<int> value = mylib::result<int>::success(5);
    DEBUG_EXPECT_TRUE(value.ok());
    DEBUG_EXPECT_EQ(value.value(), 5);
    DEBUG_EXPECT_STREQ(value.error_string().c_str(), "OK");

    mylib::result<void> failed =
        mylib::result<void>::failure(mylib::error_code::unavailable, "不可用");
    DEBUG_EXPECT_FALSE(failed.ok());
    DEBUG_EXPECT_TRUE(failed.error() == mylib::error_code::unavailable);
    DEBUG_EXPECT_STREQ(failed.error_string().c_str(), "不可用");

    DEBUG_EXPECT_STREQ(mylib::error_message(mylib::error_code::unavailable).c_str(), "不可用");
    DEBUG_EXPECT_TRUE(mylib::is_success(mylib::error_code::success));
    DEBUG_EXPECT_FALSE(mylib::is_success(mylib::error_code::unavailable));
    DEBUG_EXPECT_STREQ(mylib::to_error_string(12).c_str(), "12");
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
