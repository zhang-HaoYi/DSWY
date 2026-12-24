// dx12_agility_exports.cpp - Agility SDK 1.621 运行时分发导出（T16）
//
// d3d12.dll 在 D3D12CreateDevice 时从可执行文件读取 D3D12SDKVersion /
// D3D12SDKPath 两个导出，据此加载 exe 目录下 D3D12 子目录里的 D3D12Core.dll。
// 本 TU 编进 mylib_rhi_agility_exports 静态库，由 mylib_rhi 的 INTERFACE
// /INCLUDE 链接选项强制拉入最终可执行文件（静态库未引用成员不会自动入链）。
// 版本 621 对应 Microsoft.Direct3D.D3D12 1.621.0，在本机驱动 621.40 验证；
// 驱动低于该版本时的运行时加载/回退行为未在本仓库验证，不作承诺。

#include <windows.h>

extern "C" {
__declspec(dllexport) extern const UINT D3D12SDKVersion = 621;
__declspec(dllexport) extern const char* D3D12SDKPath = ".\\D3D12\\";
}
