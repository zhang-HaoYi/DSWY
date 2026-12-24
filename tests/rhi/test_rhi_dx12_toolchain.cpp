// ==============================================================================
// test_rhi_dx12_toolchain.cpp
// T16 工具链静态准备测试：Agility SDK 1.621 导出/运行时 + DXC 1.10 + SM 6.10 静态编译
//
// 覆盖（全部纯 CPU / 文件层，不依赖驱动能力；动态 LinAlg 能力查询需 NVIDIA 驱动
// 635.05，属 driver-gated，不在本用例断言）：
//   1) 可执行文件导出 D3D12SDKVersion=621 与 D3D12SDKPath=".\\D3D12\\"，
//      exe 目录 D3D12/D3D12Core.dll、d3d12SDKLayers.dll 存在且版本 1.621；
//      D3D12Core.dll 可被 LoadLibrary 加载。
//   2) DXC 运行时从 exe 目录加载（dxcompiler.dll 版本 1.10.2611.19，dxil.dll 在位）。
//   3) 既有 cs_6_2 + -enable-16bit-types 编译保持成功；cs_6_10 + dx/linalg 最小
//      着色器经 compile_with_profile 编译成功；旧缺省入口仍为 cs_6_2。
//   4) probe_dx12_sm610_linalg 静态编译预检成功并写可用性缓存。
//   5) 选择层 SM 6.10 独立能力轴：缺省关闭逐位回退；开启且能力可用时 name 追加
//      _sm610 且与 fp32 / _fp16 / _fp16_native 组合不共名。
//   6) LinAlg 矩阵操作 EMULATED 标志分类纯函数。
// ==============================================================================

#include "debug/test.hpp"
#include "rhi/directx12/dx12_device.h"
#include "rhi/directx12/dx12_shader.h"
#include "AI/neural_network/gpu/shaders/fp16_select.h"

#include <windows.h>
#include <winver.h>

#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#pragma comment(lib, "version.lib")

namespace {

std::wstring exe_dir() {
    wchar_t buf[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path().wstring();
}

bool file_fixed_version(const std::wstring& path, DWORD& ms, DWORD& ls) {
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) return false;
    std::vector<unsigned char> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return false;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info) {
        return false;
    }
    ms = info->dwFileVersionMS;
    ls = info->dwFileVersionLS;
    return true;
}

bool contains_ascii(const std::vector<uint8_t>& bytes, const char* text) {
    const size_t n = std::strlen(text);
    if (bytes.size() < n) return false;
    for (size_t i = 0; i + n <= bytes.size(); ++i) {
        if (std::memcmp(bytes.data() + i, text, n) == 0) return true;
    }
    return false;
}

} // namespace

DEBUG_TEST(rhi_toolchain, toolchain_agility_export_and_runtime) {
#if defined(MYLIB_RHI_AGILITY_SDK)
    HMODULE self = GetModuleHandleW(nullptr);
    DEBUG_ASSERT_TRUE(self != nullptr);

    // 导出符号：D3D12SDKVersion = 621
    auto version_ptr = reinterpret_cast<const UINT*>(
        GetProcAddress(self, "D3D12SDKVersion"));
    DEBUG_ASSERT_TRUE(version_ptr != nullptr);
    if (version_ptr) {
        DEBUG_EXPECT_EQ(*version_ptr, static_cast<UINT>(621));
    }
    // 导出符号：D3D12SDKPath = ".\\D3D12\\"
    auto path_ptr = reinterpret_cast<const char* const*>(
        GetProcAddress(self, "D3D12SDKPath"));
    DEBUG_ASSERT_TRUE(path_ptr != nullptr);
    if (path_ptr) {
        DEBUG_EXPECT_TRUE(std::string(*path_ptr) == ".\\D3D12\\");
    }

    // 运行时文件与版本
    const std::wstring core = exe_dir() + L"\\D3D12\\D3D12Core.dll";
    const std::wstring layers = exe_dir() + L"\\D3D12\\d3d12SDKLayers.dll";
    DEBUG_EXPECT_TRUE(std::filesystem::exists(core));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(layers));
    DWORD ms = 0, ls = 0;
    if (file_fixed_version(core, ms, ls)) {
        // D3D12Core.dll 文件版本 = 1.621.x.x（HIWORD=主版本 1，LOWORD=次版本 621）
        DEBUG_EXPECT_EQ(HIWORD(ms), static_cast<WORD>(1));
        DEBUG_EXPECT_EQ(LOWORD(ms), static_cast<WORD>(621));
    } else {
        DEBUG_EXPECT_TRUE(false);
    }

    // D3D12Core.dll 可加载（不创建设备，避免触碰驱动门）
    HMODULE mod = LoadLibraryExW(core.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    DEBUG_EXPECT_TRUE(mod != nullptr);
    if (mod) {
        FreeLibrary(mod);
    }
#else
    DEBUG_EXPECT_TRUE(false);
#endif
}

DEBUG_TEST(rhi_toolchain, toolchain_dxc_runtime_version) {
#if defined(MYLIB_RHI_FP16_HAS_DXC) && defined(MYLIB_RHI_DXC_1_10)
    auto& rt = rhi::dxc::load();
    DEBUG_ASSERT_TRUE(rt.create != nullptr);
    DEBUG_ASSERT_TRUE(rt.module != nullptr);
    if (!rt.module) return;

    wchar_t mod_path[MAX_PATH] = {};
    GetModuleFileNameW(rt.module, mod_path, MAX_PATH);
    std::wstring actual = mod_path;
    std::wstring expected = exe_dir() + L"\\dxcompiler.dll";
    DEBUG_EXPECT_TRUE(_wcsicmp(actual.c_str(), expected.c_str()) == 0);

    DWORD ms = 0, ls = 0;
    DEBUG_ASSERT_TRUE(file_fixed_version(expected, ms, ls));
    // 1.10.2611.19
    DEBUG_EXPECT_EQ(HIWORD(ms), static_cast<WORD>(1));
    DEBUG_EXPECT_EQ(LOWORD(ms), static_cast<WORD>(10));
    DEBUG_EXPECT_EQ(HIWORD(ls), static_cast<WORD>(2611));
    DEBUG_EXPECT_EQ(LOWORD(ls), static_cast<WORD>(19));
    DEBUG_EXPECT_TRUE(std::filesystem::exists(exe_dir() + L"\\dxil.dll"));
#else
    DEBUG_EXPECT_TRUE(false);
#endif
}

DEBUG_TEST(rhi_toolchain, toolchain_dxc_profiles_cs62_and_cs610_linalg) {
#if defined(MYLIB_RHI_FP16_HAS_DXC) && defined(MYLIB_RHI_DXC_1_10)
    // 既有路径：cs_6_2 + -enable-16bit-types（legacy 4 参入口）
    static const char* k_cs62 =
        "[numthreads(8, 1, 1)]\n"
        "void main(uint3 id : SV_DispatchThreadID) {\n"
        "    float16_t v = float16_t(id.x);\n"
        "    (void)v;\n"
        "}\n";
    std::vector<uint8_t> bc62;
    std::string err62;
    const bool ok62 = rhi::dxc::compile(k_cs62, {L"-enable-16bit-types"}, bc62, err62);
    DEBUG_EXPECT_TRUE(ok62);
    DEBUG_EXPECT_TRUE(contains_ascii(bc62, "DXIL"));

    // 新路径：cs_6_10 + -enable-16bit-types + dx/linalg.h
    static const char* k_cs610 =
        "#include <dx/linalg.h>\n"
        "using namespace dx::linalg;\n"
        "[numthreads(32, 1, 1)]\n"
        "void main() {\n"
        "    using MatA = Matrix<ComponentType::F16, 3, 4, MatrixUse::A, MatrixScope::Wave>;\n"
        "    using MatB = Matrix<ComponentType::F16, 4, 5, MatrixUse::B, MatrixScope::Wave>;\n"
        "    using MatC = Matrix<ComponentType::F32, 3, 5, MatrixUse::Accumulator, MatrixScope::Wave>;\n"
        "    MatA a = MatA::Splat(1.0f);\n"
        "    MatB b = MatB::Splat(2.0f);\n"
        "    MatC c = Multiply<ComponentType::F32>(a, b);\n"
        "    (void)c;\n"
        "}\n";
    std::vector<uint8_t> bc610;
    std::string err610;
    const bool ok610 = rhi::dxc::compile_with_profile(
        k_cs610, L"cs_6_10", {L"-enable-16bit-types"}, bc610, err610);
    DEBUG_EXPECT_TRUE(ok610);
    DEBUG_EXPECT_TRUE(bc610.size() > 0);
    DEBUG_EXPECT_TRUE(contains_ascii(bc610, "DXIL"));
    if (!ok610) {
        std::cout << "[toolchain] cs_6_10 compile error: " << err610 << std::endl;
    }

    // profile 参数化生效：同一 dx/linalg 源走 legacy cs_6_2 入口应失败
    std::vector<uint8_t> bc_legacy;
    std::string err_legacy;
    const bool ok_legacy = rhi::dxc::compile(
        k_cs610, {L"-enable-16bit-types"}, bc_legacy, err_legacy);
    DEBUG_EXPECT_FALSE(ok_legacy);
#else
    DEBUG_EXPECT_TRUE(false);
#endif
}

DEBUG_TEST(rhi_toolchain, toolchain_probe_sm610_static) {
#if defined(MYLIB_RHI_FP16_HAS_DXC) && defined(MYLIB_RHI_DXC_1_10)
    rhi::g_dx12_sm610_linalg_avail_override.store(-1, std::memory_order_relaxed);
    const bool ok = rhi::probe_dx12_sm610_linalg();
    DEBUG_EXPECT_TRUE(ok);
    DEBUG_EXPECT_EQ(rhi::g_dx12_sm610_linalg_avail_cache.load(std::memory_order_relaxed), 1);
    rhi::g_dx12_sm610_linalg_avail_override.store(0, std::memory_order_relaxed);
    DEBUG_EXPECT_FALSE(rhi::probe_dx12_sm610_linalg());
    rhi::g_dx12_sm610_linalg_avail_override.store(-1, std::memory_order_relaxed);
#else
    DEBUG_EXPECT_TRUE(false);
#endif
}

DEBUG_TEST(rhi_toolchain, toolchain_selection_capability_axis_unique_names) {
    namespace sh = AI::neural_network::gpu::shaders;
    const char* g32 = "glsl32";
    const char* g16 = "glsl16";
    const char* h32 = "hlsl32";
    const char* h16 = "hlsl16";
    const char* h61 = "hlsl610";

    const bool save_enabled = rhi::sm610_linalg_enabled;
    const int save_override = rhi::g_dx12_sm610_linalg_avail_override.load();
    const int save_fp16_override = rhi::g_dx12_native_fp16_avail_override.load();
    const bool save_legacy = rhi::fp16_legacy_fp32;

    rhi::fp16_legacy_fp32 = false;
    rhi::g_dx12_native_fp16_avail_override.store(0, std::memory_order_relaxed);

    // 开关关闭：逐位回退（即便能力覆写为可用）
    rhi::sm610_linalg_enabled = false;
    rhi::g_dx12_sm610_linalg_avail_override.store(1, std::memory_order_relaxed);
    auto off = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, false);
    DEBUG_EXPECT_TRUE(off.name == "base");
    DEBUG_EXPECT_TRUE(std::string(off.source) == "hlsl32");

    // 开关开启但能力不可用：回退
    rhi::sm610_linalg_enabled = true;
    rhi::g_dx12_sm610_linalg_avail_override.store(0, std::memory_order_relaxed);
    auto unavailable = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, false);
    DEBUG_EXPECT_TRUE(unavailable.name == "base");

    // 开启且能力可用：独立能力轴命中，name 唯一
    rhi::g_dx12_sm610_linalg_avail_override.store(1, std::memory_order_relaxed);
    auto fp32 = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, false);
    DEBUG_EXPECT_TRUE(fp32.name == "base_sm610");
    DEBUG_EXPECT_TRUE(std::string(fp32.source) == "hlsl610");
    auto fp16 = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, true);
    DEBUG_EXPECT_TRUE(fp16.name == "base_fp16_sm610");
    DEBUG_EXPECT_TRUE(std::string(fp16.source) == "hlsl610");
    DEBUG_EXPECT_TRUE(fp32.name != fp16.name);

    // 既有轴语义不变：sm610 源为空 / GL 后端 / 关闭开关时与 pick_shader 一致
    auto legacy = sh::pick_shader(g32, g16, h32, h16, "base", true, false);
    auto null_src = sh::pick_shader_sm610(g32, g16, h32, h16, nullptr, "base", true, false);
    DEBUG_EXPECT_TRUE(null_src.name == legacy.name);
    DEBUG_EXPECT_TRUE(null_src.source == legacy.source);
    auto pc_legacy = sh::pick_shader(g32, g16, h32, h16, "base", true, true);
    auto pc_sm610 = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, true);
    DEBUG_EXPECT_TRUE(pc_legacy.name != pc_sm610.name);
    auto gl = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", false, false);
    DEBUG_EXPECT_TRUE(gl.name == "base");

    // native fp16 轴 + sm610：name 组合唯一
    rhi::g_dx12_native_fp16_avail_override.store(1, std::memory_order_relaxed);
    auto native_sm610 = sh::pick_shader_sm610(g32, g16, h32, h16, h61, "base", true, true, nullptr, h16);
    DEBUG_EXPECT_TRUE(native_sm610.name == "base_fp16_native_sm610");
    DEBUG_EXPECT_TRUE(std::string(native_sm610.source) == "hlsl610");
    auto native_only = sh::pick_shader_sm610(g32, g16, h32, h16, nullptr, "base", true, true, nullptr, h16);
    DEBUG_EXPECT_TRUE(native_only.name == "base_fp16_native");

    rhi::sm610_linalg_enabled = save_enabled;
    rhi::g_dx12_sm610_linalg_avail_override.store(save_override, std::memory_order_relaxed);
    rhi::g_dx12_native_fp16_avail_override.store(save_fp16_override, std::memory_order_relaxed);
    rhi::fp16_legacy_fp32 = save_legacy;
}

DEBUG_TEST(rhi_toolchain, toolchain_linear_algebra_flag_classification) {
    using rhi::directx12::dx12_device_detail::classify_linear_algebra_matrix_support;
    auto none = classify_linear_algebra_matrix_support(0u);
    DEBUG_EXPECT_FALSE(none.supported);
    DEBUG_EXPECT_FALSE(none.emulated_inputs);
    DEBUG_EXPECT_FALSE(none.emulated_outputs);

    auto supported = classify_linear_algebra_matrix_support(1u);
    DEBUG_EXPECT_TRUE(supported.supported);
    DEBUG_EXPECT_FALSE(supported.emulated_inputs);
    DEBUG_EXPECT_FALSE(supported.emulated_outputs);

    auto emu_in = classify_linear_algebra_matrix_support(2u);
    DEBUG_EXPECT_FALSE(emu_in.supported);
    DEBUG_EXPECT_TRUE(emu_in.emulated_inputs);
    DEBUG_EXPECT_FALSE(emu_in.emulated_outputs);

    auto emu_out = classify_linear_algebra_matrix_support(4u);
    DEBUG_EXPECT_FALSE(emu_out.supported);
    DEBUG_EXPECT_FALSE(emu_out.emulated_inputs);
    DEBUG_EXPECT_TRUE(emu_out.emulated_outputs);

    auto all = classify_linear_algebra_matrix_support(1u | 2u | 4u);
    DEBUG_EXPECT_TRUE(all.supported);
    DEBUG_EXPECT_TRUE(all.emulated_inputs);
    DEBUG_EXPECT_TRUE(all.emulated_outputs);
    DEBUG_EXPECT_EQ(all.support_flags, 7u);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
