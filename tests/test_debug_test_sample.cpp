#include <debug/test.hpp>

#include <stdexcept>
#include <string>

// ── 基础断言测试 ──
DEBUG_TEST(math_suite, addition) {
    DEBUG_EXPECT_EQ(1 + 1, 2);
    DEBUG_EXPECT_TRUE(2 > 1);
    DEBUG_EXPECT_FALSE(1 > 2);
}

DEBUG_TEST(math_suite, float_compare) {
    DEBUG_EXPECT_FLOAT_EQ(0.1 + 0.2, 0.3, 1e-9);
}

DEBUG_TEST(string_suite, equal) {
    const char* s1 = "hello";
    const char* s2 = "hello";
    DEBUG_EXPECT_STREQ(s1, s2);
}

// ── 夹具测试 ──
class sample_fixture : public debug::test::test_fixture {
protected:
    void set_up() override { value_ = 42; }
    int value_ = 0;
};

DEBUG_TEST_F(sample_fixture, shared_data) {
    DEBUG_ASSERT_GT(value_, 0);
    DEBUG_EXPECT_EQ(value_, 42);
}

// ── 异常测试 ──
DEBUG_TEST(exception_suite, expect_throw) {
    DEBUG_EXPECT_THROW(throw std::runtime_error("boom"), runtime_error);
}

DEBUG_TEST(exception_suite, expect_no_throw) {
    DEBUG_EXPECT_NO_THROW(int x = 1 + 1; (void)x);
}

// ── 死亡测试 ──
DEBUG_TEST(death_suite, assertion_death) {
    DEBUG_EXPECT_DEATH(DEBUG_ASSERT(false, "forced failure"), "failure");
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
