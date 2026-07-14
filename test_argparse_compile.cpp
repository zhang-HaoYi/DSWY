// test_argparse_compile.cpp - argparse 编译验证
// 仅验证代码能编译通过，不运行

#include "include/parser/argparse/argparse.h"
#include "include/argparse/argparse.hpp"
#include <iostream>

int main() {
    // 测试 parser::argparse 命名空间
    parser::argparse::ArgumentParser parser1("test_prog");
    parser1.set_description("测试程序");
    
    // 测试位置参数
    parser1.add_argument("filename").set_required(true).set_help("输入文件");
    
    // 测试命名选项
    parser1.add_argument("--count", "-c").set_type<int>().set_default(1).set_help("计数");
    parser1.add_argument("--verbose", "-v").set_boolean();
    
    // 测试旧命名空间（向后兼容）
    argparse::ArgumentParser parser2("test_prog2");
    parser2.add_argument("input").set_help("输入");
    parser2.add_argument("--output", "-o").set_type<std::string>().set_default(std::string("out.txt")).set_help("输出");
    
    // 测试 parser 命名空间别名
    parser::ArgumentParser parser3("test_prog3");
    parser3.add_argument("--mode", "-m").set_type<std::string>().set_default(std::string("default"));
    
    std::cout << "argparse 编译验证通过\n";
    return 0;
}