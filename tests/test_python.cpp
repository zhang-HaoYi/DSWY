/**
 * @file test_python.cpp
 * @brief Python 模块测试程序
 * @details 测试 Python 环境管理和虚拟环境功能
 */

#include "communication/python/python.hpp"
#include "communication/python/venv.hpp"
#include "communication/python/uv.hpp"
#include "communication/python/script_manager.hpp"
#include "message/print.hpp"
#include <iostream>

/**
 * @brief 测试 Python 环境检测
 */
void test_python_env() {
    print(MES::_inf, "========== Python 环境测试 ==========");
    
    // 检查系统 Python
    print(MES::_inf, "--- 检测系统 Python ---");
    if (auto r = python::set_python("python"); r.ok()) {
        print(MES::_inf, "系统 Python 可用");
        print(MES::_inf, "Python 路径: " + python::get_python_path().string());
    } else {
        print(MES::_war, "系统 Python 不可用: " + r.error_string());
    }
    
    print(MES::_inf, "========== Python 环境测试完成 ==========");
}

/**
 * @brief 测试 uv 包管理器
 */
void test_uv() {
    print(MES::_inf, "========== uv 包管理器测试 ==========");
    
    // 设置 uv 路径
    // 注意：需要将 uv 放在 PATH 中，或指定路径
    print(MES::_inf, "--- 设置 uv 路径 ---");
    if (auto r = python::set_uv_path("uv"); r.ok()) {
        print(MES::_inf, "uv 设置成功");
        
        // 执行 uv 命令
        print(MES::_inf, "--- 执行 uv --version ---");
        std::string version = python::uv("--version");
        print(MES::_log, "版本信息:\n" + version);
    } else {
        print(MES::_war, "uv 设置失败，请确保 uv 已安装: " + r.error_string());
        print(MES::_inf, "安装方法:");
        print(MES::_inf, "  Windows: pip install uv");
        print(MES::_inf, "  Linux: curl -LsSf https://astral.sh/uv/install.sh | sh");
    }
    
    print(MES::_inf, "========== uv 包管理器测试完成 ==========");
}

/**
 * @brief 测试虚拟环境管理
 */
void test_venv() {
    print(MES::_inf, "========== 虚拟环境测试 ==========");
    
    // 检查虚拟环境是否存在
    print(MES::_inf, "--- 检查虚拟环境 ---");
    if (python::venv_exist(".venv")) {
        print(MES::_inf, "虚拟环境已存在");
        print(MES::_inf, "虚拟环境路径: " + python::get_venv_path().string());
        print(MES::_inf, "Python 路径: " + python::get_venv_python_path().string());
    } else {
        print(MES::_inf, "虚拟环境不存在");
        
        // 创建虚拟环境（需要 uv）
        // print(MES::_inf, "--- 创建虚拟环境 ---");
        // if (python::set_venv(".venv")) {
        //     print(MES::_inf, "虚拟环境创建成功");
        // } else {
        //     print(MES::_err, "虚拟环境创建失败");
        // }
    }
    
    // 使用虚拟环境
    // if (python::set_venv_python()) {
    //     print(MES::_inf, "已切换到虚拟环境");
    // }
    
    print(MES::_inf, "========== 虚拟环境测试完成 ==========");
}

/**
 * @brief 测试脚本管理器
 */
void test_script_manager() {
    print(MES::_inf, "========== 脚本管理器测试 ==========");
    
    python::ScriptManager manager;
    
    // 初始化（扫描 scripts 目录）
    print(MES::_inf, "--- 初始化脚本管理器 ---");
    auto init_result = manager.initialize("scripts");
    if (!init_result.ok()) {
        print(MES::_err, "初始化失败: " + init_result.error_string());
        print(MES::_inf, "========== 脚本管理器测试完成 ==========");
        return;
    }
    
    // 获取所有脚本
    const auto& scripts = manager.get_all_scripts();
    print(MES::_inf, "找到 " + std::to_string(scripts.size()) + " 个脚本");
    
    for (const auto& [name, paths] : scripts) {
        print(MES::_log, "脚本: " + name);
        for (const auto& path : paths) {
            print(MES::_log, "  路径: " + path.string());
        }
    }
    
    // 查找特定脚本
    auto find_result = manager.find_script("main");
    if (find_result.ok() && !find_result.value().empty()) {
        print(MES::_inf, "找到 main.py: " + find_result.value()[0].string());
    }
    
    print(MES::_inf, "========== 脚本管理器测试完成 ==========");
}

/**
 * @brief 测试脚本执行
 */
void test_script_run() {
    print(MES::_inf, "========== 脚本执行测试 ==========");
    
    // 确保已设置 Python 环境
    if (python::get_python_path().empty()) {
        print(MES::_war, "未设置 Python 环境，跳过脚本执行测试");
        print(MES::_inf, "========== 脚本执行测试完成 ==========");
        return;
    }
    
    // 执行 Python 脚本
    // print(MES::_inf, "--- 执行测试脚本 ---");
    // std::string output = python::python_run("scripts/test.py");
    // print(MES::_log, "输出:\n" + output);
    
    print(MES::_inf, "========== 脚本执行测试完成 ==========");
}

int main() {
    print(MES::_inf, "Python 模块测试程序启动");
    
    // 测试 Python 环境
    test_python_env();
    
    // 测试 uv 包管理器
    test_uv();
    
    // 测试虚拟环境
    test_venv();
    
    // 测试脚本管理器
    test_script_manager();
    
    // 测试脚本执行
    test_script_run();
    
    print(MES::_inf, "Python 模块测试程序结束");
    return 0;
}
