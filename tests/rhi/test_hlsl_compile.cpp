// 测试 HLSL 编译的最小程序
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <iostream>
#include <fstream>
#include <string>

#pragma comment(lib, "d3dcompiler.lib")

using Microsoft::WRL::ComPtr;

int main() {
    // 读取 HLSL 文件
    std::ifstream file("log/test_shader.hlsl");
    if (!file.is_open()) {
        std::cerr << "无法打开 test_shader.hlsl" << std::endl;
        return 1;
    }
    std::string source((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    file.close();

    std::cout << "=== HLSL Source (" << source.size() << " bytes) ===" << std::endl;
    std::cout << source << std::endl;
    std::cout << "=== End ===" << std::endl;

    // 逐字节检查前100字节
    std::cout << "=== First 100 bytes (hex) ===" << std::endl;
    for (size_t i = 0; i < 100 && i < source.size(); ++i) {
        printf("%02x ", (unsigned char)source[i]);
        if ((i + 1) % 16 == 0) printf("\n");
    }
    std::cout << std::endl;

    ComPtr<ID3DBlob> shader_blob;
    ComPtr<ID3DBlob> error_blob;

    HRESULT hr = D3DCompile(
        source.c_str(),
        source.size(),
        nullptr,
        nullptr,
        nullptr,
        "main",
        "cs_5_1",
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION,
        0,
        &shader_blob,
        &error_blob
    );

    if (FAILED(hr)) {
        std::cerr << "编译失败! HR=0x" << std::hex << hr << std::dec << std::endl;
        if (error_blob) {
            std::cerr << "错误信息:\n" << (const char*)error_blob->GetBufferPointer() << std::endl;
        }
        return 1;
    }

    std::cout << "编译成功!" << std::endl;
    return 0;
}
