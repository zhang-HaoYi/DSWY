#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "message/print.hpp"

int main() {
    print(MES::_inf, "<test_rhi_opengl> RHI OpenGL 后端测试");
    print(MES::_inf, "<test_rhi_opengl> 此模块为跨平台支持");
    print(MES::_inf, "<test_rhi_opengl> 提供 OpenGL 渲染后端实现");
    print(MES::_inf, "<test_rhi_opengl> 依赖: OpenGL, GLFW, GLEW");
    print(MES::_inf, "<test_rhi_opengl> 测试完成");
    return 0;
}
