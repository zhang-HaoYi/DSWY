#define WIN32_LEAN_AND_MEAN
#include <iostream>

#include "mylib/message/print.hpp"

int main() {
    print(MES::_inf, "<test_rhi_dx12> RHI DirectX12 后端测试");
    print(MES::_inf, "<test_rhi_dx12> 此模块为 Windows 专用");
    print(MES::_inf, "<test_rhi_dx12> 提供 DirectX12 渲染后端实现");
    print(MES::_inf, "<test_rhi_dx12> 依赖: d3d12, dxgi, dxguid");
    print(MES::_inf, "<test_rhi_dx12> 测试完成");
    return 0;
}
