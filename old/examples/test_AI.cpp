#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "mylib/message/print.hpp"

int main() {
    print(MES::_inf, "<test_AI> AI 模块测试");
    print(MES::_inf, "<test_AI> AI 模块当前为 header-only 模式");
    print(MES::_inf, "<test_AI> 依赖: nlohmann_json, httplib, OpenCV");
    print(MES::_inf, "<test_AI> 包含: LLM 客户端, 神经网络模块");
    print(MES::_inf, "<test_AI> 测试完成");
    return 0;
}
