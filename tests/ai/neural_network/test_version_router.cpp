// test_version_router.cpp - 版本路由器单元测试
// 验证 VersionRouter、V1Handler、V2Handler 的功能
//
// 测试内容：
// - ParseVersion 从 JSON 文件解析版本号
// - ParseVersion 文件不存在时返回错误
// - ParseVersion 无效 JSON 时返回错误
// - ParseVersion 无版本字段时返回默认版本
// - RegisterAndGetHandler 注册并获取处理器
// - GetHandler 未注册版本返回错误
// - V2Handler convert_to 同版本转换
// - V2Handler convert_to 不支持的版本转换
// - ModelVersionLess 比较器

#include "debug/test.hpp"
#include "AI/neural_network/versioning/version_router.h"
#include "AI/neural_network/versioning/v1_handler.h"
#include "AI/neural_network/versioning/v2_handler.h"

#include <fstream>
#include <cstdio>
#include <string>

using namespace AI::neural_network;

// 辅助函数：判断两个 ModelVersion 是否相等
static bool version_eq(const ModelVersion& a, const ModelVersion& b) {
    return a.major == b.major && a.minor == b.minor && a.patch == b.patch;
}

// ==============================================================================
// 测试夹具
// ==============================================================================

class version_router_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// ==============================================================================
// ParseVersion 测试
// ==============================================================================

DEBUG_TEST_F(version_router_fixture, parse_version_valid) {
    // 创建临时模型文件
    std::string temp_file = "temp_model_version.json";
    {
        std::ofstream file(temp_file);
        file << R"({"metadata": {"version": "1.0.0"}})";
    }

    auto result = versioning::VersionRouter::parse_version(temp_file);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().major, 1);
    DEBUG_EXPECT_EQ(result.value().minor, 0);
    DEBUG_EXPECT_EQ(result.value().patch, 0);

    std::remove(temp_file.c_str());
}

DEBUG_TEST_F(version_router_fixture, parse_version_v2) {
    std::string temp_file = "temp_model_v2.json";
    {
        std::ofstream file(temp_file);
        file << R"({"metadata": {"version": "2.3.1"}})";
    }

    auto result = versioning::VersionRouter::parse_version(temp_file);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().major, 2);
    DEBUG_EXPECT_EQ(result.value().minor, 3);
    DEBUG_EXPECT_EQ(result.value().patch, 1);

    std::remove(temp_file.c_str());
}

DEBUG_TEST_F(version_router_fixture, parse_version_two_part) {
    std::string temp_file = "temp_model_twopart.json";
    {
        std::ofstream file(temp_file);
        file << R"({"metadata": {"version": "1.5"}})";
    }

    auto result = versioning::VersionRouter::parse_version(temp_file);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_EQ(result.value().major, 1);
    DEBUG_EXPECT_EQ(result.value().minor, 5);
    DEBUG_EXPECT_EQ(result.value().patch, 0);

    std::remove(temp_file.c_str());
}

DEBUG_TEST_F(version_router_fixture, parse_version_file_not_found) {
    auto result = versioning::VersionRouter::parse_version("nonexistent_file.json");
    DEBUG_EXPECT_TRUE(!result.ok());
    DEBUG_EXPECT_TRUE(result.error() == mylib::error_code::io_error);
}

DEBUG_TEST_F(version_router_fixture, parse_version_invalid_json) {
    std::string temp_file = "temp_model_bad.json";
    {
        std::ofstream file(temp_file);
        file << "not valid json {{{";
    }

    auto result = versioning::VersionRouter::parse_version(temp_file);
    DEBUG_EXPECT_TRUE(!result.ok());
    DEBUG_EXPECT_TRUE(result.error() == mylib::error_code::parse_error);

    std::remove(temp_file.c_str());
}

DEBUG_TEST_F(version_router_fixture, parse_version_no_version_field) {
    std::string temp_file = "temp_model_noversion.json";
    {
        std::ofstream file(temp_file);
        file << R"({"metadata": {"name": "test"}})";
    }

    auto result = versioning::VersionRouter::parse_version(temp_file);
    DEBUG_EXPECT_TRUE(result.ok());
    // 无版本字段时返回默认版本 {0, 0, 0}
    DEBUG_EXPECT_EQ(result.value().major, 0);
    DEBUG_EXPECT_EQ(result.value().minor, 0);
    DEBUG_EXPECT_EQ(result.value().patch, 0);

    std::remove(temp_file.c_str());
}

// ==============================================================================
// VersionRouter 注册与获取测试
// ==============================================================================

DEBUG_TEST_F(version_router_fixture, register_and_get_handler) {
    versioning::VersionRouter router;
    ModelVersion version{1, 0, 0};

    router.register_handler(version, [](const ModelVersion& v) {
        return std::make_unique<versioning::V1Handler>(v);
    });

    auto result = router.get_handler(version);
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
}

DEBUG_TEST_F(version_router_fixture, get_handler_not_found) {
    versioning::VersionRouter router;
    ModelVersion version{1, 0, 0};

    auto result = router.get_handler(version);
    DEBUG_EXPECT_TRUE(!result.ok());
    DEBUG_EXPECT_TRUE(result.error() == mylib::error_code::not_found);
}

DEBUG_TEST_F(version_router_fixture, register_multiple_versions) {
    versioning::VersionRouter router;
    ModelVersion v1{1, 0, 0};
    ModelVersion v2{2, 0, 0};

    router.register_handler(v1, [](const ModelVersion& v) {
        return std::make_unique<versioning::V1Handler>(v);
    });
    router.register_handler(v2, [](const ModelVersion& v) {
        return std::make_unique<versioning::V2Handler>(v);
    });

    auto result1 = router.get_handler(v1);
    DEBUG_EXPECT_TRUE(result1.ok());

    auto result2 = router.get_handler(v2);
    DEBUG_EXPECT_TRUE(result2.ok());
}

DEBUG_TEST_F(version_router_fixture, register_overwrite_handler) {
    versioning::VersionRouter router;
    ModelVersion version{1, 0, 0};

    router.register_handler(version, [](const ModelVersion& v) {
        return std::make_unique<versioning::V1Handler>(v);
    });
    // 用相同版本覆盖注册
    router.register_handler(version, [](const ModelVersion& v) {
        return std::make_unique<versioning::V2Handler>(v);
    });

    auto result = router.get_handler(version);
    DEBUG_EXPECT_TRUE(result.ok());
}

// ==============================================================================
// V2Handler convert_to 测试
// ==============================================================================

DEBUG_TEST_F(version_router_fixture, v2_handler_convert_to_same_version) {
    ModelVersion v2{2, 1, 0};
    versioning::V2Handler handler(v2);

    auto result = handler.convert_to(ModelVersion{2, 0, 0});
    DEBUG_EXPECT_TRUE(result.ok());
    DEBUG_EXPECT_TRUE(result.value() != nullptr);
}

DEBUG_TEST_F(version_router_fixture, v2_handler_convert_to_unsupported) {
    ModelVersion v2{2, 0, 0};
    versioning::V2Handler handler(v2);

    auto result = handler.convert_to(ModelVersion{3, 0, 0});
    DEBUG_EXPECT_TRUE(!result.ok());
}

// ==============================================================================
// ModelVersionLess 比较器测试
// ==============================================================================

DEBUG_TEST_F(version_router_fixture, model_version_less_than) {
    versioning::ModelVersionLess less;
    ModelVersion a{1, 0, 0};
    ModelVersion b{2, 0, 0};
    DEBUG_EXPECT_TRUE(less(a, b));

    ModelVersion c{1, 1, 0};
    DEBUG_EXPECT_TRUE(less(a, c));

    ModelVersion d{1, 0, 1};
    DEBUG_EXPECT_TRUE(less(a, d));
}

DEBUG_TEST_F(version_router_fixture, model_version_equal) {
    versioning::ModelVersionLess less;
    ModelVersion a{1, 2, 3};
    ModelVersion b{1, 2, 3};
    DEBUG_EXPECT_TRUE(!less(a, b));
    DEBUG_EXPECT_TRUE(!less(b, a));
    DEBUG_EXPECT_TRUE(version_eq(a, b));
}

// ==============================================================================
// main 入口
// ==============================================================================

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}
