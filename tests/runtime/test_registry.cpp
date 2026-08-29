// test_registry.cpp - registry 子模块单元测试
#include "debug/test.hpp"
#include "runtime/registry/registry.hpp"
#include "runtime/registry/type_registry.hpp"

#include <string>
#include <vector>

namespace reg = runtime::registry;

// 测试夹具
class registry_fixture : public debug::test::test_fixture {
protected:
    void set_up() override {}
    void tear_down() override {}
};

// 测试：RegistryValue 基本类型构造与类型判断
DEBUG_TEST_F(registry_fixture, registry_value_basic) {
    reg::RegistryValue null_v;
    DEBUG_EXPECT_TRUE(null_v.is_null());
    DEBUG_EXPECT_TRUE(null_v.type() == reg::value_type::null);

    reg::RegistryValue b(true);
    DEBUG_EXPECT_TRUE(b.type() == reg::value_type::boolean);
    auto bv = b.get_t<bool>();
    DEBUG_EXPECT_TRUE(bv.ok());
    DEBUG_EXPECT_EQ(bv.value(), true);

    reg::RegistryValue i(42LL);
    DEBUG_EXPECT_TRUE(i.type() == reg::value_type::integer);
    auto iv = i.get_t<int64_t>();
    DEBUG_EXPECT_TRUE(iv.ok());
    DEBUG_EXPECT_EQ(iv.value(), 42LL);

    reg::RegistryValue d(3.5);
    DEBUG_EXPECT_TRUE(d.type() == reg::value_type::number);
    auto dv = d.get_t<double>();
    DEBUG_EXPECT_TRUE(dv.ok());
    DEBUG_EXPECT_EQ(dv.value(), 3.5);

    reg::RegistryValue s(std::string("hello"));
    DEBUG_EXPECT_TRUE(s.type() == reg::value_type::string);
    auto sv = s.get_t<std::string>();
    DEBUG_EXPECT_TRUE(sv.ok());
    DEBUG_EXPECT_EQ(sv.value(), std::string("hello"));

    std::vector<uint8_t> blob{1, 2, 3};
    auto bv2 = reg::RegistryValue::from_blob(blob).get_t<std::vector<uint8_t>>();
    DEBUG_EXPECT_TRUE(bv2.ok());
    DEBUG_EXPECT_EQ(bv2.value().size(), static_cast<size_t>(3));
}

// 测试：RegistryValue 类型不匹配返回错误
DEBUG_TEST_F(registry_fixture, registry_value_type_mismatch) {
    reg::RegistryValue i(7LL);
    auto sv = i.get_t<std::string>();
    DEBUG_EXPECT_FALSE(sv.ok());
    DEBUG_EXPECT_TRUE(sv.error() == mylib::error_code::invalid_argument);
}

// 测试：键值注册表 set/get 基本类型
DEBUG_TEST_F(registry_fixture, key_value_set_get) {
    reg::KeyValueRegistry kv;
    DEBUG_EXPECT_TRUE(kv.set_int("count", 10).ok());
    DEBUG_EXPECT_TRUE(kv.set_double("pi", 3.14).ok());
    DEBUG_EXPECT_TRUE(kv.set_string("name", std::string("mylib")).ok());
    DEBUG_EXPECT_TRUE(kv.set_bool("flag", true).ok());
    DEBUG_EXPECT_TRUE(kv.set_blob("data", std::vector<uint8_t>{9, 9}).ok());

    auto count = kv.get<int64_t>("count");
    DEBUG_EXPECT_TRUE(count.ok());
    DEBUG_EXPECT_EQ(count.value(), 10LL);

    auto pi = kv.get<double>("pi");
    DEBUG_EXPECT_TRUE(pi.ok());
    DEBUG_EXPECT_EQ(pi.value(), 3.14);

    auto name = kv.get<std::string>("name");
    DEBUG_EXPECT_TRUE(name.ok());
    DEBUG_EXPECT_EQ(name.value(), std::string("mylib"));

    auto flag = kv.get<bool>("flag");
    DEBUG_EXPECT_TRUE(flag.ok());
    DEBUG_EXPECT_EQ(flag.value(), true);

    DEBUG_EXPECT_EQ(kv.size(), static_cast<size_t>(5));
}

// 测试：键不存在返回 not_found
DEBUG_TEST_F(registry_fixture, key_value_not_found) {
    reg::KeyValueRegistry kv;
    auto v = kv.get_value("missing");
    DEBUG_EXPECT_FALSE(v.ok());
    DEBUG_EXPECT_TRUE(v.error() == mylib::error_code::not_found);

    auto typed = kv.get<int64_t>("missing");
    DEBUG_EXPECT_FALSE(typed.ok());
    DEBUG_EXPECT_TRUE(typed.error() == mylib::error_code::not_found);
}

// 测试：类型不匹配返回 invalid_argument
DEBUG_TEST_F(registry_fixture, key_value_typed_mismatch) {
    reg::KeyValueRegistry kv;
    kv.set_int("n", 5);
    auto s = kv.get<std::string>("n");
    DEBUG_EXPECT_FALSE(s.ok());
    DEBUG_EXPECT_TRUE(s.error() == mylib::error_code::invalid_argument);
}

// 测试：has/remove/clear/keys
DEBUG_TEST_F(registry_fixture, key_value_manage) {
    reg::KeyValueRegistry kv;
    kv.set_string("a", std::string("1"));
    kv.set_string("b", std::string("2"));
    kv.set_string("c", std::string("3"));

    DEBUG_EXPECT_TRUE(kv.has_key("a"));
    DEBUG_EXPECT_TRUE(kv.contains("b"));
    DEBUG_EXPECT_FALSE(kv.has_key("z"));

    DEBUG_EXPECT_EQ(kv.keys().size(), static_cast<size_t>(3));

    DEBUG_EXPECT_TRUE(kv.remove("a"));
    DEBUG_EXPECT_FALSE(kv.remove("a"));
    DEBUG_EXPECT_EQ(kv.size(), static_cast<size_t>(2));

    kv.clear();
    DEBUG_EXPECT_EQ(kv.size(), static_cast<size_t>(0));
    DEBUG_EXPECT_TRUE(kv.dump().empty());
}

// 测试：dump 序列化输出
DEBUG_TEST_F(registry_fixture, key_value_dump) {
    reg::KeyValueRegistry kv;
    kv.set_int("level.x", 1);
    kv.set_string("level.name", std::string("root"));
    std::string dump = kv.dump();
    DEBUG_EXPECT_FALSE(dump.empty());
    // 键内点分层级原样保留
    DEBUG_EXPECT_TRUE(dump.find("level.x") != std::string::npos);
    DEBUG_EXPECT_TRUE(dump.find("level.name") != std::string::npos);
}

// 测试：全局默认注册表 registry(pattern)
DEBUG_TEST_F(registry_fixture, global_registry) {
    auto& g = reg::registry();
    g.set_string("key", std::string("default"));
    auto& same = reg::registry();
    // 先取出 result 到具名局部变量再取值，
    // 避免把临时 result 内部的子对象引用直接传进断言宏造成悬垂
    auto got = same.get<std::string>("key");
    DEBUG_EXPECT_TRUE(got.ok());
    DEBUG_EXPECT_EQ(got.value(), std::string("default"));

    auto& other = reg::registry("named");
    DEBUG_EXPECT_FALSE(other.has_key("key"));
}

// 测试：线程局部注册表 thread_registry
DEBUG_TEST_F(registry_fixture, thread_registry_test) {
    auto& tr = reg::thread_registry();
    tr.set_int("tid", 1);
    DEBUG_EXPECT_TRUE(tr.has_key("tid"));
    DEBUG_EXPECT_EQ(tr.get<int64_t>("tid").value(), 1LL);
}

// 测试：类型注册与创建
DEBUG_TEST_F(registry_fixture, type_register_and_create) {
    struct Demo {
        int value = 0;
    };
    reg::TypeRegistry tr;
    DEBUG_EXPECT_TRUE(tr.register_type<Demo>("demo").ok());
    DEBUG_EXPECT_TRUE(tr.has("demo"));

    auto obj = tr.create_typed<Demo>("demo");
    DEBUG_EXPECT_TRUE(obj.ok());
    DEBUG_EXPECT_TRUE(obj.value() != nullptr);
    DEBUG_EXPECT_EQ(obj.value()->value, 0);

    auto any = tr.create("demo");
    DEBUG_EXPECT_TRUE(any.ok());
    DEBUG_EXPECT_TRUE(any.value() != nullptr);

    DEBUG_EXPECT_EQ(tr.size(), static_cast<size_t>(1));
    DEBUG_EXPECT_EQ(tr.names().size(), static_cast<size_t>(1));
}

// 测试：重复注册返回 already_exists，overwrite 可覆盖
DEBUG_TEST_F(registry_fixture, type_register_duplicate) {
    reg::TypeRegistry tr;
    DEBUG_EXPECT_TRUE(tr.register_type<std::string>("str").ok());
    auto dup = tr.register_type<std::string>("str");
    DEBUG_EXPECT_FALSE(dup.ok());
    DEBUG_EXPECT_TRUE(dup.error() == mylib::error_code::already_exists);

    // overwrite 后可覆盖
    DEBUG_EXPECT_TRUE(tr.register_type<std::string>("str", true).ok());
    DEBUG_EXPECT_EQ(tr.size(), static_cast<size_t>(1));

    // 创建未知类型返回 not_found
    auto miss = tr.create("nope");
    DEBUG_EXPECT_FALSE(miss.ok());
    DEBUG_EXPECT_TRUE(miss.error() == mylib::error_code::not_found);

    // 注销
    DEBUG_EXPECT_TRUE(tr.unregister("str"));
    DEBUG_EXPECT_FALSE(tr.unregister("str"));
    DEBUG_EXPECT_EQ(tr.size(), static_cast<size_t>(0));
}

// 测试：全局类型注册表单例
DEBUG_TEST_F(registry_fixture, global_type_registry_index) {
    auto& tr = reg::type_registry_index();
    DEBUG_EXPECT_TRUE(tr.register_type<std::string>("global-string").ok());
    auto obj = tr.create_typed<std::string>("global-string");
    DEBUG_EXPECT_TRUE(obj.ok());
}

int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    return debug::test::run_all_tests();
}