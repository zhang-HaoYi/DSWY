#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "message/print.hpp"

int main() {
    print(MES::_inf, "<test_rhi> RHI 模块测试");
    print(MES::_inf, "<test_rhi> RHI 模块当前为 header-only 模式");
    print(MES::_inf, "<test_rhi> 依赖: DirectX12, OpenGL, GLFW");
    print(MES::_inf, "<test_rhi> 包含: 渲染硬件接口抽象层");
    print(MES::_inf, "<test_rhi> 后端: DirectX12, OpenGL");
    print(MES::_inf, "<test_rhi> 测试完成");
    return 0;
}
