/**
 * @file test_config.cpp
 * @brief config 模块测试程序（debug::test 框架）
 *
 * 覆盖配置加载、嵌套键查询、类型读取、错误处理、重载与语言管理。
 */

#include "debug/test.hpp"

#include "config/config.hpp"
#include "config/config_error.hpp"
#include "config/language.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

namespace sf = std::filesystem;

sf::path test_temp_dir() {
    return sf::temp_directory_path() / "dswy_config_test";
}

sf::path write_temp_file(const std::string& name, const std::string& content) {
    sf::path path = test_temp_dir() / name;
    sf::create_directories(path.parent_path());
    std::ofstream ofs(path, std::ios::binary);
    ofs << content;
    ofs.close();
    return path;
}

const char* kSampleJson = R"({
    "app_name": "DSWY Test",
    "debug": true,
    "max_connections": 100,
    "timeout_ms": 5000,
    "ratio": 1.5,
    "database": {
        "host": "localhost",
        "port": 3306
    },
    "servers": ["server1", "server2"],
    "ports": [8080, 8081]
})";

} // namespace

DEBUG_TEST(config, load_file_and_read_values) {
    auto& cfg = config::get_config();
    cfg.clear();

    const sf::path path = write_temp_file("config.json", kSampleJson);
    auto load_res = config::load_config(path.string());
    DEBUG_EXPECT_TRUE(load_res.ok());
    DEBUG_EXPECT_TRUE(cfg.is_loaded());
    DEBUG_EXPECT_STREQ(cfg.get_config_path().c_str(), path.string().c_str());

    DEBUG_EXPECT_TRUE(cfg.has("database").ok());
    DEBUG_EXPECT_TRUE(cfg.has("database").value());
    DEBUG_EXPECT_TRUE(cfg.has("missing_key").ok());
    DEBUG_EXPECT_FALSE(cfg.has("missing_key").value());

    DEBUG_EXPECT_STREQ(cfg.get_string("app_name").value_or("").c_str(), "DSWY Test");
    DEBUG_EXPECT_EQ(cfg.get_int("max_connections").value_or(0), 100);
    DEBUG_EXPECT_EQ(cfg.get_int64("timeout_ms").value_or(0), 5000LL);
    DEBUG_EXPECT_TRUE(cfg.get_double("ratio").value_or(0.0) > 1.4);
    DEBUG_EXPECT_TRUE(cfg.get_bool("debug").value_or(false));
    DEBUG_EXPECT_STREQ(cfg.get_string("database.host").value_or("").c_str(), "localhost");
    DEBUG_EXPECT_EQ(cfg.get_int("database.port").value_or(0), 3306);

    auto servers = cfg.get_string_array("servers").value_or(std::vector<std::string>{});
    DEBUG_EXPECT_EQ(servers.size(), 2u);
    DEBUG_EXPECT_STREQ(servers[0].c_str(), "server1");

    auto ports = cfg.get_int_array("ports").value_or(std::vector<int>{});
    DEBUG_EXPECT_EQ(ports.size(), 2u);
    DEBUG_EXPECT_EQ(ports[1], 8081);

    auto db = cfg.get_json("database");
    DEBUG_EXPECT_TRUE(db.ok());
    DEBUG_EXPECT_STREQ(db.value().at("host").get<std::string>().c_str(), "localhost");

    auto all = cfg.get_all();
    DEBUG_EXPECT_TRUE(all.ok());
    DEBUG_EXPECT_TRUE(all.value().contains("app_name"));

    cfg.clear();
}

DEBUG_TEST(config, load_from_string_and_error_codes) {
    auto& cfg = config::get_config();
    cfg.clear();

    auto load_res = cfg.load_from_string(kSampleJson);
    DEBUG_EXPECT_TRUE(load_res.ok());
    DEBUG_EXPECT_TRUE(cfg.is_loaded());

    auto missing = cfg.get_string("missing_key");
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_TRUE(missing.error() == config::error::key_not_found);

    auto mismatch = cfg.get_int("app_name");
    DEBUG_EXPECT_FALSE(mismatch.ok());
    DEBUG_EXPECT_TRUE(mismatch.error() == config::error::type_mismatch);

    auto bad_json = cfg.load_from_string("{invalid");
    DEBUG_EXPECT_FALSE(bad_json.ok());
    DEBUG_EXPECT_TRUE(bad_json.error() == config::error::parse_error);

    auto reload_str = cfg.reload();
    DEBUG_EXPECT_FALSE(reload_str.ok());
    DEBUG_EXPECT_TRUE(reload_str.error() == config::error::unsupported_operation);

    cfg.clear();
    auto not_loaded = cfg.get_string("app_name");
    DEBUG_EXPECT_FALSE(not_loaded.ok());
    DEBUG_EXPECT_TRUE(not_loaded.error() == config::error::not_loaded);

    auto missing_file = cfg.load("res/definitely_not_exists_dswy_config.json");
    DEBUG_EXPECT_FALSE(missing_file.ok());
    DEBUG_EXPECT_TRUE(missing_file.error() == config::error::file_not_found);
}

DEBUG_TEST(config, reload_from_file) {
    auto& cfg = config::get_config();
    cfg.clear();

    const sf::path path = write_temp_file("reload.json", kSampleJson);
    DEBUG_EXPECT_TRUE(cfg.load(path.string()).ok());
    DEBUG_EXPECT_STREQ(cfg.get_string("app_name").value_or("").c_str(), "DSWY Test");

    write_temp_file("reload.json", R"({"app_name": "Reloaded"})");
    DEBUG_EXPECT_TRUE(cfg.reload().ok());
    DEBUG_EXPECT_STREQ(cfg.get_string("app_name").value_or("").c_str(), "Reloaded");

    cfg.clear();
}

DEBUG_TEST(config, error_mapping) {
    DEBUG_EXPECT_STREQ(config::error_message(config::error::not_loaded).c_str(), "配置尚未加载");
    DEBUG_EXPECT_TRUE(config::to_dswy_error(config::error::file_not_found) == dswy::error_code::io_error);
    DEBUG_EXPECT_TRUE(config::to_dswy_error(config::error::success) == dswy::error_code::success);
    DEBUG_EXPECT_TRUE(config::to_mylib_error(config::error::parse_error) == dswy::error_code::parse_error);
}

DEBUG_TEST(config, language_manager) {
    auto& lang_mgr = config::LanguageManager::get_instance();
    lang_mgr.clear();

    DEBUG_EXPECT_TRUE(config::has_language("zh_CN"));
    DEBUG_EXPECT_FALSE(config::has_language("en_US"));

    const sf::path path = write_temp_file("en_US.json", R"({"世界": "World"})");
    auto load_res = config::load_language("en_US", path.string());
    DEBUG_EXPECT_TRUE(load_res.ok());
    DEBUG_EXPECT_TRUE(config::has_language("en_US"));

    DEBUG_EXPECT_TRUE(config::set_language("en_US").ok());
    DEBUG_EXPECT_STREQ(config::get_language().c_str(), "en_US");
    DEBUG_EXPECT_TRUE(config::has_translation("世界"));
    DEBUG_EXPECT_FALSE(config::has_translation("缺失"));
    DEBUG_EXPECT_STREQ(config::lang("世界").c_str(), "World");
    DEBUG_EXPECT_STREQ(config::lang_format("Hello [世界]").c_str(), "Hello World");

    auto languages = lang_mgr.get_loaded_languages();
    DEBUG_EXPECT_EQ(languages.size(), 2u);

    DEBUG_EXPECT_TRUE(lang_mgr.reload_language("en_US").ok());
    DEBUG_EXPECT_TRUE(config::set_language("zh_CN").ok());
    DEBUG_EXPECT_STREQ(config::lang("世界").c_str(), "世界");

    lang_mgr.clear();
    DEBUG_EXPECT_TRUE(lang_mgr.get_loaded_languages().size() == 1u);
}

int main(int argc, char** argv) {
    sf::path temp_root = test_temp_dir();
    if (sf::exists(temp_root)) {
        sf::remove_all(temp_root);
    }

    auto test_config = debug::test::init(&argc, argv);
    int result = debug::test::run_all_tests(test_config);

    if (sf::exists(temp_root)) {
        sf::remove_all(temp_root);
    }
    return result;
}
