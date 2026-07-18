/**
 * @file test_config.cpp
 * @brief 配置模块测试
 * 
 * 测试配置模块的基本功能：
 * - 配置加载
 * - 配置读取
 */

#include "config/config.hpp"
#include "message/print.hpp"
#include <iostream>
#include <fstream>

// 创建测试配置文件
void create_test_config() {
    print(MES::_inf, "创建测试配置文件...");
    
    std::filesystem::create_directories("res");
    
    std::ofstream file("res/config.json");
    file << R"({
    "app_name": "MyLib Test",
    "version": "1.0.0",
    "debug": true,
    "max_connections": 100,
    "timeout_ms": 5000,
    "database": {
        "host": "localhost",
        "port": 3306,
        "name": "test_db"
    },
    "servers": ["server1", "server2", "server3"]
})";
    file.close();
    
    print(MES::_inf, "测试配置文件已创建: res/config.json");
}

void test_config() {
    print(MES::_inf, "\n----- 测试配置管理器 -----");
    
    auto& config = config::get_config();
    
    // 加载配置
    if (auto load_result = config.load("res/config.json"); load_result.ok()) {
        print(MES::_inf, "配置加载成功");

        // 读取字符串
        std::string app_name = config.get_string("app_name").value_or("Unknown");
        print(MES::_inf, "应用名称: " + app_name);

        // 读取整数
        int max_conn = config.get_int("max_connections").value_or(10);
        print(MES::_inf, "最大连接数: " + std::to_string(max_conn));

        // 读取布尔值
        bool debug = config.get_bool("debug").value_or(false);
        print(MES::_inf, "调试模式: " + std::string(debug ? "开启" : "关闭"));

        // 读取嵌套配置
        std::string db_host = config.get_string("database.host").value_or("127.0.0.1");
        int db_port = config.get_int("database.port").value_or(3306);
        print(MES::_inf, "数据库: " + db_host + ":" + std::to_string(db_port));

        // 读取数组
        auto servers = config.get_string_array("servers").value_or(std::vector<std::string>{});
        print(MES::_inf, "服务器列表:");
        for (size_t i = 0; i < servers.size(); ++i) {
            print(MES::_log, "  - " + servers[i]);
        }

        // 测试缺失键
        auto missing_result = config.get_string("missing_key");
        if (!missing_result.ok()) {
            print(MES::_inf, "缺失键错误信息: " + missing_result.error_string());
        }
    } else {
        print(MES::_err, "配置加载失败: " + load_result.error_string());
    }
}

int main() {
    MES::get_console().set_console_utf8();
    
    print(MES::_inf, "========== 配置模块测试 ==========");
    
    create_test_config();
    test_config();
    
    print(MES::_inf, "\n========== 测试完成 ==========");
    return 0;
}
