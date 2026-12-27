#pragma once

// ==============================================================================
// 头文件声明区（DSWY_* 规范名）
// ==============================================================================


#include "../resources.h"
#include "../types.h"
#include "../fp16_env.h"  // P6-B R1：_fp16_native 标记 / name 提示 / 可用性缓存
#include "../sm610_env.h"  // T16：SM 6.10 LinAlg 轴开关 / 可用性缓存 / _sm610 标记
#include "../debug/rhi_debug_config.h"  // DSWY_RHI_DEBUG_ENABLE：谓词内调试日志的编译期门
#include "dx12_utils.h"
#include "dx12_shader_reflection.h"
#include "../../message/print.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <unordered_map>
#include <cstring>
#include <mutex>

#ifdef DSWY_RHI_FP16_HAS_DXC
#include <dxcapi.h>
#include <objbase.h>
#include <filesystem>
#include <algorithm>
#include <cstdint>
#endif

#pragma comment(lib, "d3dcompiler.lib")

// ==============================================================================
// 变量别名向后兼容区（旧名由 include/debug/debug_config.hpp 与 include/config.hpp
// 的别名区集中映射；本头无本地别名时此区为空）
// ==============================================================================

// ==============================================================================
// 正文要求合规区（仅使用 DSWY_* 规范名）
// ==============================================================================
namespace rhi {

#ifdef DSWY_RHI_FP16_HAS_DXC
namespace dxc {

// dxcompiler.dll 动态加载结果（进程级一次，函数局部静态 ⇒ C++11 线程安全初始化）。
// 无链接期硬依赖：缺席 ⇒ 探测 unavailable，fxc 路线 A 编译路径零影响。
struct runtime {
    HMODULE module = nullptr;
    DxcCreateInstanceProc create = nullptr;
    std::string error;
};

inline runtime& load() {
    static runtime r = []() {
        runtime rt;
        std::vector<std::wstring> candidates;
        // ① exe 目录
        wchar_t exe_path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
        const std::filesystem::path exe_dir =
            std::filesystem::path(exe_path).parent_path();
        candidates.push_back((exe_dir / L"dxcompiler.dll").wstring());
        // ③ Windows Kits bin 枚举（两棵常见安装树；目录名 10.0.x.x 字典序≈版本序，倒序取最新）
        for (const wchar_t* root :
             {LR"(C:\Program Files (x86)\Windows Kits\10\bin)",
              LR"(C:\Program Files\Windows Kits\10\bin)"}) {
            std::error_code ec;
            if (!std::filesystem::exists(root, ec)) continue;
            std::vector<std::filesystem::path> vers;
            for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
                if (e.is_directory(ec)) vers.push_back(e.path());
            }
            std::sort(vers.begin(), vers.end());
            for (auto it = vers.rbegin(); it != vers.rend(); ++it) {
                const auto dll = *it / L"x64" / L"dxcompiler.dll";
                if (std::filesystem::exists(dll, ec)) candidates.push_back(dll.wstring());
            }
        }
        // 全路径优先 LOAD_WITH_ALTERED_SEARCH_PATH（同目录 dxil.dll 依赖可解析），失败普通加载兜底
        for (const auto& c : candidates) {
            HMODULE m = LoadLibraryExW(c.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (!m) m = LoadLibraryW(c.c_str());
            if (m) {
                rt.module = m;
                break;
            }
        }
        // ② 标准搜索序兜底（exe 目录 → System32 → PATH；本机 System32 无 dxcompiler.dll）
        if (!rt.module) {
            rt.module = LoadLibraryW(L"dxcompiler.dll");
        }
        if (!rt.module) {
            rt.error =
                "dxcompiler.dll 加载失败（exe 目录 / System32 / Windows Kits bin 均未命中）";
            return rt;
        }
        auto proc = reinterpret_cast<DxcCreateInstanceProc>(
            GetProcAddress(rt.module, "DxcCreateInstance"));
        if (!proc) {
            rt.error = "DxcCreateInstance 符号未找到";
            FreeLibrary(rt.module);
            rt.module = nullptr;
            return rt;
        }
        rt.create = proc;
        return rt;
    }();
    return r;
}

// T16：dx/linalg.h 包含目录 = <exe_dir>/DXC/include（POST_BUILD 部署）。
// 目录存在才附加 -I；旧路径（无该目录）行为不变。
inline std::wstring include_dir() {
    wchar_t exe_path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe_path, MAX_PATH);
    const std::filesystem::path dir =
        std::filesystem::path(exe_path).parent_path() / L"DXC" / L"include";
    std::error_code ec;
    if (std::filesystem::exists(dir, ec)) {
        return dir.wstring();
    }
    return {};
}

// 编译一条 compute HLSL（UTF-8 源，entry 固定 main）到 DXIL 字节码。
// T16 profile 参数化：既有调用走 compile(...) 缺省 cs_6_2；新路径经
// compile_with_profile(..., L"cs_6_10", ...)（默认关闭，RHI_SM610_LINALG 门控）。
// 调用方负责按需附加 -enable-16bit-types。失败返回 false 并写 error（含 DXC 错误输出）。
inline bool compile_with_profile(const std::string& source_utf8,
                                 const wchar_t* profile,
                                 const std::vector<LPCWSTR>& extra_args,
                                 std::vector<uint8_t>& out_bytecode,
                                 std::string& error) {
    out_bytecode.clear();
    error.clear();
    runtime& rt = load();
    if (!rt.create) {
        error = rt.error.empty() ? "DXC 未加载" : rt.error;
        return false;
    }

    IDxcCompiler3* compiler = nullptr;
    HRESULT hr = rt.create(CLSID_DxcCompiler, IID_PPV_ARGS(&compiler));
    if (FAILED(hr) || !compiler) {
        error = "DxcCreateInstance(CLSID_DxcCompiler) 失败 hr=0x" +
                std::to_string(static_cast<unsigned long>(hr));
        return false;
    }

    DxcBuffer buffer{};
    buffer.Ptr = source_utf8.data();
    buffer.Size = source_utf8.size();
    buffer.Encoding = DXC_CP_UTF8;

    std::vector<LPCWSTR> args = {L"-T", profile ? profile : L"cs_6_2", L"-E", L"main"};
    const std::wstring inc_dir = include_dir();
    if (!inc_dir.empty()) {
        args.push_back(L"-I");
        args.push_back(inc_dir.c_str());
    }
    args.insert(args.end(), extra_args.begin(), extra_args.end());

    IDxcResult* result = nullptr;
    hr = compiler->Compile(&buffer, args.data(), static_cast<UINT32>(args.size()),
                           nullptr, IID_PPV_ARGS(&result));
    if (FAILED(hr) || !result) {
        error = "IDxcCompiler3::Compile 调用失败 hr=0x" +
                std::to_string(static_cast<unsigned long>(hr));
        if (result) result->Release();
        compiler->Release();
        return false;
    }

    HRESULT status = E_FAIL;
    result->GetStatus(&status);
    if (FAILED(status)) {
        IDxcBlobEncoding* errors = nullptr;
        if (SUCCEEDED(result->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&errors), nullptr)) &&
            errors) {
            error.assign(static_cast<const char*>(errors->GetBufferPointer()),
                         errors->GetBufferSize());
            errors->Release();
        }
        if (error.empty()) {
            error = "DXC 编译失败 hr=0x" + std::to_string(static_cast<unsigned long>(status));
        }
        result->Release();
        compiler->Release();
        return false;
    }

    IDxcBlob* blob = nullptr;
    hr = result->GetOutput(DXC_OUT_OBJECT, IID_PPV_ARGS(&blob), nullptr);
    if (FAILED(hr) || !blob) {
        error = "DXC 输出对象获取失败 hr=0x" +
                std::to_string(static_cast<unsigned long>(hr));
        result->Release();
        compiler->Release();
        return false;
    }
    const auto* p = static_cast<const uint8_t*>(blob->GetBufferPointer());
    out_bytecode.assign(p, p + blob->GetBufferSize());
    blob->Release();
    result->Release();
    compiler->Release();
    return true;
}

// 既有缺省入口：profile 固定 cs_6_2（行为与 T16 前逐位一致）。
inline bool compile(const std::string& source_utf8,
                    const std::vector<LPCWSTR>& extra_args,
                    std::vector<uint8_t>& out_bytecode,
                    std::string& error) {
    return compile_with_profile(source_utf8, L"cs_6_2", extra_args, out_bytecode, error);
}

} // namespace dxc

// 【P6-B R1】DX12 native fp16 可用性一次性探测：dxcompiler 可加载 且 可编译一条
// 最小 cs_6_2 native half 测试 ⇒ 缓存 1；失败/异常 ⇒ 缓存 0（此后不再重试）。
// 结果写入 rhi::g_dx12_native_fp16_avail_cache，rhi::dx12_native_fp16_available()
// 读取（AI pick 层消费）。探针测试 / R2 接线显式调用；重复调用幂等。
// 返回值 = available。
inline bool probe_dx12_native_fp16() {
    if (g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed) >= 0) {
        return g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed) == 1;
    }
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, []() {
        try {
            std::vector<uint8_t> bc;
            std::string err;
            // 最小 native half 测试：float16_t 需要 -enable-16bit-types + cs_6_2；
            // fxc（cs_5_1）编译此源必失败 ⇒ 区分「真 DXC native」与「fxc 误编」
            static const char* k_probe_src =
                "[numthreads(8, 1, 1)]\n"
                "void main(uint3 id : SV_DispatchThreadID) {\n"
                "    float16_t v = float16_t(id.x);\n"
                "    (void)v;\n"
                "}\n";
            ok = rhi::dxc::compile(k_probe_src, {L"-enable-16bit-types"}, bc, err) && !bc.empty();
        } catch (...) {
            ok = false;
        }
        g_dx12_native_fp16_avail_cache.store(ok ? 1 : 0, std::memory_order_relaxed);
    });
    return ok;
}

#ifdef DSWY_RHI_DXC_1_10
// 【T16】SM 6.10 + dx/linalg 静态编译预检（仅编译，不触碰设备/驱动；动态 LinAlg
// 仍需 NVIDIA 驱动 635.05）。成功写缓存 1；失败/异常写 0（此后不再重试）。
inline bool probe_dx12_sm610_linalg() {
    const int ov = g_dx12_sm610_linalg_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) {
        return ov == 1;
    }
    static std::once_flag once;
    static bool ok = false;
    std::call_once(once, []() {
        try {
            std::vector<uint8_t> bc;
            std::string err;
            static const char* k_probe_src =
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
            ok = rhi::dxc::compile_with_profile(k_probe_src, L"cs_6_10",
                                                {L"-enable-16bit-types"}, bc, err) &&
                 !bc.empty();
        } catch (...) {
            ok = false;
        }
        g_dx12_sm610_linalg_avail_cache.store(ok ? 1 : 0, std::memory_order_relaxed);
    });
    return ok;
}
#endif // DSWY_RHI_DXC_1_10

#else
// 无 dxcapi.h（MinGW/非 SDK 工具链）：探测直接写 0，available 恒 false
inline bool probe_dx12_native_fp16() {
    g_dx12_native_fp16_avail_cache.store(0, std::memory_order_relaxed);
    return false;
}
inline bool probe_dx12_sm610_linalg() {
    g_dx12_sm610_linalg_avail_cache.store(0, std::memory_order_relaxed);
    return false;
}
#endif // DSWY_RHI_FP16_HAS_DXC

namespace directx12 {

    class dx12_shader : public shader {
    public:
        dx12_shader(const std::string& shader_code, [[maybe_unused]] const std::string& entry_point)
            : m_vertex_shader(nullptr), m_pixel_shader(nullptr), m_geometry_shader(nullptr),
              m_compute_shader(nullptr), m_is_valid(false) {

            print(MES::_log, "<DX12_Shader> 开始编译着色器...");

            // 【P6-B R1】name 标记经 set_shader 写入的 thread_local 提示送达
            // （create_shader 公有虚接口不含 name，不动接口的前提下最小传递）；
            // 含 _fp16_native ⇒ compute 阶段走 DXC（cs_6_2 -enable-16bit-types），
            // 其余一切照旧 D3DCompile/fxc（分支隔离 C1）。提示读后即清（本实例一次性消费）。
            const std::string shader_name = rhi::pending_shader_name_hint();
            m_native_fp16 = rhi::name_is_fp16_native(shader_name);
            // T16：_sm610 标记且 RHI_SM610_LINALG 开 ⇒ 新 cs_6_10 路径；
            // 开关关闭时 m_sm610=false，保持既有 cs_5_1 / cs_6_2 行为（回退）。
            m_sm610 = rhi::name_is_sm610(shader_name) && rhi::sm610_linalg_enabled;
            rhi::pending_shader_name_hint().clear();
            if (m_native_fp16) {
                print(MES::_log, "<DX12_Shader> 检测到 _fp16_native 标记，compute 阶段将走 DXC cs_6_2");
            }
            if (m_sm610) {
                print(MES::_log, "<DX12_Shader> 检测到 _sm610 标记且 DSWY_RHI_SM610_LINALG 开启，compute 阶段将走 DXC cs_6_10");
            }

            std::vector<std::pair<shader_stage, std::string>> shader_sources = parse_shader_code(shader_code);

            if (shader_sources.empty()) {
                throw rhi_error("未找到有效的着色器代码");
            }

            for (const auto& [stage, source] : shader_sources) {
                compile_shader(stage, source);
            }

            m_is_valid = true;
            print(MES::_log, "<DX12_Shader> 着色器编译成功");
        }

        ~dx12_shader() override {
            print(MES::_log, "<DX12_Shader> 销毁着色器");
        }

        // T4 反哺：抽象 shader 接口实现
        // DX12 无 glGetUniformLocation：按 b0 根常量布局反射成员偏移（单位 = 32 位浮点）。
        int get_uniform_location(const std::string& name) const override {
            const auto refl = get_reflection();
            for (const auto& ub : refl.uniform_buffers) {
                if (ub.binding != 0) continue;
                for (const auto& m : ub.members) {
                    if (m.name == name) return static_cast<int>(m.offset / 4u);
                }
            }
            return -1;
        }

        std::string get_compile_log() const override {
            return m_compile_log;
        }

        D3D12_SHADER_BYTECODE get_vertex_bytecode() const {
            D3D12_SHADER_BYTECODE bytecode = {};
            if (m_vertex_shader) {
                bytecode.pShaderBytecode = m_vertex_shader->GetBufferPointer();
                bytecode.BytecodeLength = m_vertex_shader->GetBufferSize();
            }
            return bytecode;
        }

        D3D12_SHADER_BYTECODE get_pixel_bytecode() const {
            D3D12_SHADER_BYTECODE bytecode = {};
            if (m_pixel_shader) {
                bytecode.pShaderBytecode = m_pixel_shader->GetBufferPointer();
                bytecode.BytecodeLength = m_pixel_shader->GetBufferSize();
            }
            return bytecode;
        }

        D3D12_SHADER_BYTECODE get_geometry_bytecode() const {
            D3D12_SHADER_BYTECODE bytecode = {};
            if (m_geometry_shader) {
                bytecode.pShaderBytecode = m_geometry_shader->GetBufferPointer();
                bytecode.BytecodeLength = m_geometry_shader->GetBufferSize();
            }
            return bytecode;
        }

        D3D12_SHADER_BYTECODE get_compute_bytecode() const {
            D3D12_SHADER_BYTECODE bytecode = {};
            if (m_compute_shader) {
                bytecode.pShaderBytecode = m_compute_shader->GetBufferPointer();
                bytecode.BytecodeLength = m_compute_shader->GetBufferSize();
            }
            return bytecode;
        }

        // 以下 4 个 has_ 谓词是热路径（dx12_pipeline 每次建管线都调用），
        // 日志包在 DSWY_RHI_DEBUG_ENABLE 内：关闭态整段不进 obj，开启态输出与旧实现
        // 逐字一致（仍走 print(MES::_log, ...)，未加追踪前缀）。返回值与日志无关，
        // 两态都只看成员指针。
        bool has_vertex_shader() const { 
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<DX12_Shader> [DEBUG] has_vertex_shader=" + 
                  std::to_string(m_vertex_shader != nullptr));
#endif
            return m_vertex_shader != nullptr; 
        }
        bool has_pixel_shader() const { 
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<DX12_Shader> [DEBUG] has_pixel_shader=" + 
                  std::to_string(m_pixel_shader != nullptr));
#endif
            return m_pixel_shader != nullptr; 
        }
        bool has_geometry_shader() const { 
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<DX12_Shader> [DEBUG] has_geometry_shader=" + 
                  std::to_string(m_geometry_shader != nullptr));
#endif
            return m_geometry_shader != nullptr; 
        }
        bool has_compute_shader() const { 
#if DSWY_RHI_DEBUG_ENABLE
            print(MES::_log, "<DX12_Shader> [DEBUG] has_compute_shader=" + 
                  std::to_string(m_compute_shader != nullptr));
#endif
            return m_compute_shader != nullptr; 
        }

        // ===== 着色器反射（对齐 gl_shader::get_reflection，跨后端统一接口）=====
        // 反射所有已编译阶段的字节码，合并为统一 shader_reflection_data。
        // 返回空结构表示未编译任何阶段（无反射内容）。
        shader_reflection_data get_reflection() const {
            shader_reflection_data data;
            if (m_vertex_shader) {
                dx12_shader_reflector::reflect_into(get_vertex_bytecode(), data);
            }
            if (m_pixel_shader) {
                dx12_shader_reflector::reflect_into(get_pixel_bytecode(), data);
            }
            if (m_compute_shader) {
                dx12_shader_reflector::reflect_into(get_compute_bytecode(), data);
            }
            return data;
        }

        // 便捷：仅反射计算着色器阶段（DX12 计算路径常用）
        shader_reflection_data get_compute_reflection() const {
            shader_reflection_data data;
            if (m_compute_shader) {
                data = dx12_shader_reflector::reflect(get_compute_bytecode());
            }
            return data;
        }

    private:
        std::vector<std::pair<shader_stage, std::string>> parse_shader_code(const std::string& code) {
            std::vector<std::pair<shader_stage, std::string>> result;

            bool is_hlsl = (code.find("#version") == std::string::npos) &&
                          (code.find("register(") != std::string::npos ||
                           code.find("cbuffer") != std::string::npos ||
                           code.find("RWByteAddressBuffer") != std::string::npos ||
                           code.find("RWStructuredBuffer") != std::string::npos ||
                           code.find("[numthreads(") != std::string::npos ||
                           code.find("SV_POSITION") != std::string::npos ||
                           code.find("SV_Target") != std::string::npos ||
                           code.find("SV_TARGET") != std::string::npos ||
                           code.find("SV_DispatchThreadID") != std::string::npos);

            if (is_hlsl) {
                print(MES::_log, "<DX12_Shader> 检测到HLSL代码，直接编译");

                // 阶段探测顺序至关重要：
                //   1) compute：[numthreads( 是计算着色器独有特征，最先判定；
                //   2) fragment：FS 必然输出 SV_Target，而 VS 不会——用 SV_Target 区分 FS；
                //   3) vertex：VS 输出 SV_Position。
                // 注意：FS 的输入结构（PSInput）通常也带 SV_Position，故必须先于 vertex 判定，
                // 否则 FS 会被误判为 VS（旧顺序即此 bug：先查 SV_Position 导致 FS→cs_5_1→X3084）。
                // 语义大小写：HLSL 语义大小写不敏感，此处同时匹配 SV_Position / SV_POSITION。
                const bool has_position =
                    (code.find("SV_Position") != std::string::npos ||
                     code.find("SV_POSITION") != std::string::npos);
                const bool has_target =
                    (code.find("SV_Target") != std::string::npos ||
                     code.find("SV_TARGET") != std::string::npos);

                shader_stage stage = shader_stage::compute;
                if (code.find("[numthreads(") != std::string::npos) {
                    stage = shader_stage::compute;
                } else if (has_target) {
                    stage = shader_stage::fragment;
                } else if (has_position) {
                    stage = shader_stage::vertex;
                }

                result.push_back({stage, code});
                return result;
            }

            std::string version_directive;
            size_t version_pos = code.find("#version");
            if (version_pos != std::string::npos) {
                size_t version_end = code.find('\n', version_pos);
                if (version_end != std::string::npos) {
                    version_directive = code.substr(version_pos, version_end - version_pos + 1);
                }
            }

            size_t pos = 0;
            shader_stage current_stage = shader_stage::vertex;
            if (code.find("layout(local_size_x") != std::string::npos ||
                code.find("gl_GlobalInvocationID") != std::string::npos) {
                current_stage = shader_stage::compute;
            }
            std::string current_code;

            if (!version_directive.empty()) {
                pos = code.find('\n', version_pos) + 1;
            }

            while (pos < code.size()) {
                size_t next_pragma = code.find("#pragma", pos);
                size_t next_stage = std::string::npos;
                
                for (const auto& marker : {"#vertex", "#fragment", "#geometry", "#compute", "#pixel"}) {
                    size_t found = code.find(marker, pos);
                    if (found != std::string::npos && (next_stage == std::string::npos || found < next_stage)) {
                        next_stage = found;
                    }
                }
                
                size_t next_marker = std::string::npos;
                bool is_pragma = false;
                if (next_pragma != std::string::npos && (next_stage == std::string::npos || next_pragma <= next_stage)) {
                    next_marker = next_pragma;
                    is_pragma = true;
                } else if (next_stage != std::string::npos) {
                    next_marker = next_stage;
                    is_pragma = false;
                }
                
                if (next_marker == std::string::npos) {
                    current_code += code.substr(pos);
                    break;
                }

                current_code += code.substr(pos, next_marker - pos);

                size_t line_end = code.find('\n', next_marker);
                if (line_end == std::string::npos) {
                    line_end = code.size();
                }

                std::string marker_line = code.substr(next_marker, line_end - next_marker);

                shader_stage detected_stage = current_stage;
                if (marker_line.find("vertex") != std::string::npos) {
                    detected_stage = shader_stage::vertex;
                } else if (marker_line.find("fragment") != std::string::npos || 
                          marker_line.find("pixel") != std::string::npos) {
                    detected_stage = shader_stage::fragment;
                } else if (marker_line.find("geometry") != std::string::npos) {
                    detected_stage = shader_stage::geometry;
                } else if (marker_line.find("compute") != std::string::npos) {
                    detected_stage = shader_stage::compute;
                }

                if (!current_code.empty() && detected_stage != current_stage) {
                    std::string converted = convert_glsl_to_hlsl(current_code, current_stage);
                    result.push_back({current_stage, converted});
                    current_code.clear();
                }
                current_stage = detected_stage;

                pos = line_end + 1;
            }

            if (!current_code.empty()) {
                std::string converted = convert_glsl_to_hlsl(current_code, current_stage);
                result.push_back({current_stage, converted});
            }

            if (result.empty() && !code.empty()) {
                std::string converted = convert_glsl_to_hlsl(code, shader_stage::vertex);
                result.push_back({shader_stage::vertex, converted});
            }

            return result;
        }

        std::string convert_glsl_to_hlsl(const std::string& glsl_code, shader_stage stage) {
            std::string hlsl = glsl_code;

            size_t version_pos = hlsl.find("#version");
            while (version_pos != std::string::npos) {
                size_t line_end = hlsl.find('\n', version_pos);
                if (line_end != std::string::npos) {
                    hlsl.erase(version_pos, line_end - version_pos + 1);
                } else {
                    hlsl.erase(version_pos);
                }
                version_pos = hlsl.find("#version");
            }

            size_t pos;
            while ((pos = hlsl.find("layout(location = ")) != std::string::npos) {
                size_t end_paren = hlsl.find(')', pos);
                size_t eq_pos = hlsl.find('=', pos);
                if (end_paren != std::string::npos && eq_pos != std::string::npos) {
                    std::string loc_num = hlsl.substr(eq_pos + 2, end_paren - eq_pos - 2);
                    hlsl.replace(pos, end_paren - pos + 1, "");
                }
            }

            while ((pos = hlsl.find("in vec")) != std::string::npos) {
                hlsl.replace(pos, 6, "float");
                size_t space_pos = hlsl.find(' ', pos + 6);
                if (space_pos != std::string::npos) {
                    std::string type = hlsl.substr(pos + 6, space_pos - pos - 6);
                    if (type == "3") hlsl.replace(pos, 7, "float3");
                    else if (type == "4") hlsl.replace(pos, 7, "float4");
                    else if (type == "2") hlsl.replace(pos, 7, "float2");
                }
            }

            while ((pos = hlsl.find("out vec")) != std::string::npos) {
                hlsl.replace(pos, 6, "float");
                size_t space_pos = hlsl.find(' ', pos + 6);
                if (space_pos != std::string::npos) {
                    std::string type = hlsl.substr(pos + 6, space_pos - pos - 6);
                    if (type == "3") hlsl.replace(pos, 7, "float3");
                    else if (type == "4") hlsl.replace(pos, 7, "float4");
                    else if (type == "2") hlsl.replace(pos, 7, "float2");
                }
            }

            while ((pos = hlsl.find("vec3 ")) != std::string::npos) {
                hlsl.replace(pos, 5, "float3 ");
            }
            while ((pos = hlsl.find("vec4 ")) != std::string::npos) {
                hlsl.replace(pos, 5, "float4 ");
            }
            while ((pos = hlsl.find("vec2 ")) != std::string::npos) {
                hlsl.replace(pos, 5, "float2 ");
            }
            while ((pos = hlsl.find("ivec2 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "int2 ");
            }
            while ((pos = hlsl.find("ivec3 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "int3 ");
            }
            while ((pos = hlsl.find("ivec4 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "int4 ");
            }
            while ((pos = hlsl.find("uvec2 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "uint2 ");
            }
            while ((pos = hlsl.find("uvec3 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "uint3 ");
            }
            while ((pos = hlsl.find("uvec4 ")) != std::string::npos) {
                hlsl.replace(pos, 6, "uint4 ");
            }

            while ((pos = hlsl.find("gl_GlobalInvocationID")) != std::string::npos) {
                hlsl.replace(pos, 21, "DTid");
            }
            while ((pos = hlsl.find("gl_LocalInvocationID")) != std::string::npos) {
                hlsl.replace(pos, 20, "GTid");
            }
            while ((pos = hlsl.find("gl_WorkGroupID")) != std::string::npos) {
                hlsl.replace(pos, 14, "WGid");
            }
            while ((pos = hlsl.find("gl_LocalInvocationIndex")) != std::string::npos) {
                hlsl.replace(pos, 23, "GIindex");
            }

            while ((pos = hlsl.find("layout(local_size_x = ")) != std::string::npos) {
                // 解析 local_size_x, local_size_y, local_size_z
                uint32_t lx = 256, ly = 1, lz = 1;
                size_t eq_pos = pos + 21; // "layout(local_size_x = " 的长度
                lx = static_cast<uint32_t>(std::stoul(hlsl.substr(eq_pos)));
                
                size_t comma_pos = hlsl.find(',', pos);
                if (comma_pos != std::string::npos && comma_pos < hlsl.find(')', pos)) {
                    size_t ly_start = hlsl.find("local_size_y", comma_pos);
                    if (ly_start != std::string::npos && ly_start < hlsl.find(')', pos)) {
                        size_t ly_eq = hlsl.find('=', ly_start);
                        ly = static_cast<uint32_t>(std::stoul(hlsl.substr(ly_eq + 1)));
                    }
                    size_t lz_comma = hlsl.find(',', ly_start != std::string::npos ? ly_start : comma_pos);
                    if (lz_comma != std::string::npos && lz_comma < hlsl.find(')', pos)) {
                        size_t lz_start = hlsl.find("local_size_z", lz_comma);
                        if (lz_start != std::string::npos && lz_start < hlsl.find(')', pos)) {
                            size_t lz_eq = hlsl.find('=', lz_start);
                            lz = static_cast<uint32_t>(std::stoul(hlsl.substr(lz_eq + 1)));
                        }
                    }
                }

                size_t end_paren = hlsl.find(')', pos);
                if (end_paren != std::string::npos) {
                    std::string numthreads = "[numthreads(" + std::to_string(lx) + ", " + 
                                             std::to_string(ly) + ", " + std::to_string(lz) + ")]";
                    hlsl.replace(pos, end_paren - pos + 1, numthreads);
                    // 清除 GLSL 布局声明尾随的 " in;" 或 " in"
                    // 可能有换行符、空格等空白字符在 numthreads 和 in 之间
                    size_t after = pos + numthreads.size();
                    // 跳过所有空白字符（空格、\t、\n、\r）
                    size_t ws_end = hlsl.find_first_not_of(" \t\n\r", after);
                    if (ws_end != std::string::npos && hlsl.compare(ws_end, 3, "in;") == 0) {
                        hlsl.erase(after, ws_end - after + 3);
                    } else if (ws_end != std::string::npos && hlsl.compare(ws_end, 2, "in") == 0 &&
                               (ws_end + 2 >= hlsl.size() || !std::isalnum(hlsl[ws_end + 2]))) {
                        hlsl.erase(after, ws_end - after + 2);
                    }
                }
            }

            while ((pos = hlsl.find("layout(std430, binding = ")) != std::string::npos) {
                size_t end_brace = hlsl.find('}', pos);
                size_t end_paren = hlsl.find(')', pos);
                size_t eq_pos = hlsl.find('=', pos);
                
                if (end_paren != std::string::npos && eq_pos != std::string::npos) {
                    std::string binding_num = hlsl.substr(eq_pos + 2, end_paren - eq_pos - 2);
                    
                    size_t buffer_pos = hlsl.find("buffer", end_paren);
                    if (buffer_pos != std::string::npos && buffer_pos < end_brace) {
                        size_t name_start = hlsl.find_first_not_of(" \t", buffer_pos + 6);
                        size_t name_end = hlsl.find_first_of(" \t{", name_start);
                        std::string buffer_name = hlsl.substr(name_start, name_end - name_start);
                        
                        size_t brace_start = hlsl.find('{', name_end);
                        size_t brace_end = hlsl.find('}', brace_start);
                        std::string content = hlsl.substr(brace_start + 1, brace_end - brace_start - 1);
                        
                        std::string replacement = "RWStructuredBuffer<float> " + buffer_name + " : register(u" + binding_num + ");";
                        // brace_end 指向 '}'，其后还有一个 ';' 需要一起移除
                        // replacement 已包含 ';'，所以替换到 brace_end + 1（含 ';'）
                        hlsl.replace(pos, brace_end - pos + 2, replacement);
                    }
                }
            }

            while ((pos = hlsl.find("layout(rgba8, binding = ")) != std::string::npos) {
                size_t end_paren = hlsl.find(')', pos);
                size_t eq_pos = hlsl.find('=', pos);
                
                if (end_paren != std::string::npos && eq_pos != std::string::npos) {
                    std::string binding_num = hlsl.substr(eq_pos + 2, end_paren - eq_pos - 2);
                    
                    size_t uniform_pos = hlsl.find("uniform", end_paren);
                    size_t semicolon_pos = hlsl.find(';', uniform_pos);
                    
                    if (uniform_pos != std::string::npos && semicolon_pos != std::string::npos) {
                        size_t image_pos = hlsl.find("image2D", uniform_pos);
                        if (image_pos != std::string::npos && image_pos < semicolon_pos) {
                            size_t name_start = hlsl.find_first_not_of(" \t", image_pos + 7);
                            size_t name_end = hlsl.find_first_of(" \t;", name_start);
                            std::string image_name = hlsl.substr(name_start, name_end - name_start);
                            
                            std::string qualifier;
                            if (hlsl.substr(uniform_pos, 15) == "uniform readonly") {
                                qualifier = "Texture2D";
                            } else if (hlsl.substr(uniform_pos, 16) == "uniform writeonly") {
                                qualifier = "RWTexture2D<float4>";
                            } else {
                                qualifier = "RWTexture2D<float4>";
                            }
                            
                            std::string replacement = qualifier + " " + image_name + " : register(t" + binding_num + ");";
                            hlsl.replace(pos, semicolon_pos - pos + 1, replacement);
                        }
                    }
                }
            }

            while ((pos = hlsl.find("layout(rgba16f, binding = ")) != std::string::npos) {
                size_t end_paren = hlsl.find(')', pos);
                size_t eq_pos = hlsl.find('=', pos);
                
                if (end_paren != std::string::npos && eq_pos != std::string::npos) {
                    std::string binding_num = hlsl.substr(eq_pos + 2, end_paren - eq_pos - 2);
                    
                    size_t uniform_pos = hlsl.find("uniform", end_paren);
                    size_t semicolon_pos = hlsl.find(';', uniform_pos);
                    
                    if (uniform_pos != std::string::npos && semicolon_pos != std::string::npos) {
                        size_t image_pos = hlsl.find("image2D", uniform_pos);
                        if (image_pos != std::string::npos && image_pos < semicolon_pos) {
                            size_t name_start = hlsl.find_first_not_of(" \t", image_pos + 7);
                            size_t name_end = hlsl.find_first_of(" \t;", name_start);
                            std::string image_name = hlsl.substr(name_start, name_end - name_start);
                            
                            std::string qualifier;
                            if (hlsl.substr(uniform_pos, 15) == "uniform readonly") {
                                qualifier = "Texture2D<float4>";
                            } else if (hlsl.substr(uniform_pos, 16) == "uniform writeonly") {
                                qualifier = "RWTexture2D<float4>";
                            } else {
                                qualifier = "RWTexture2D<float4>";
                            }
                            
                            std::string replacement = qualifier + " " + image_name + " : register(t" + binding_num + ");";
                            hlsl.replace(pos, semicolon_pos - pos + 1, replacement);
                        }
                    }
                }
            }

            {
                // 收集所有 uniform 成员，合并为单个 cbuffer
                std::vector<std::string> uniform_members;
                std::vector<std::pair<size_t, size_t>> uniform_ranges;
                pos = 0;
                while ((pos = hlsl.find("uniform ", pos)) != std::string::npos) {
                    size_t semicolon_pos = hlsl.find(';', pos);
                    if (semicolon_pos == std::string::npos) break;
                    std::string uniform_line = hlsl.substr(pos, semicolon_pos - pos + 1);
                    if (uniform_line.find("image2D") != std::string::npos ||
                        uniform_line.find("buffer") != std::string::npos ||
                        uniform_line.find("readonly") != std::string::npos ||
                        uniform_line.find("writeonly") != std::string::npos) {
                        pos = semicolon_pos + 1;
                        continue;
                    }
                    size_t type_start = pos + 8;
                    size_t type_end = hlsl.find_first_of(" \t", type_start);
                    std::string type = hlsl.substr(type_start, type_end - type_start);
                    size_t name_start = hlsl.find_first_not_of(" \t", type_end);
                    size_t name_end = hlsl.find_first_of(" \t;=", name_start);
                    std::string name = hlsl.substr(name_start, name_end - name_start);
                    std::string hlsl_type = type;
                    if (type == "vec2") hlsl_type = "float2";
                    else if (type == "vec3") hlsl_type = "float3";
                    else if (type == "vec4") hlsl_type = "float4";
                    else if (type == "mat4") hlsl_type = "float4x4";
                    else if (type == "mat3") hlsl_type = "float3x3";
                    else if (type == "uint") hlsl_type = "uint";
                    else if (type == "int") hlsl_type = "int";
                    else if (type == "float") hlsl_type = "float";
                    uniform_members.push_back(hlsl_type + " " + name);
                    uniform_ranges.push_back({pos, semicolon_pos - pos + 1});
                    pos = semicolon_pos + 1;
                }
                // 从后往前删除 uniform 声明（避免位置偏移）
                for (auto it = uniform_ranges.rbegin(); it != uniform_ranges.rend(); ++it) {
                    hlsl.erase(it->first, it->second);
                }
                // 在 void main() 之前插入 cbuffer（HLSL 要求声明在使用前）
                if (!uniform_members.empty()) {
                    std::string cbuffer_decl = "\ncbuffer Constants {\n";
                    for (const auto& member : uniform_members) {
                        cbuffer_decl += "    " + member + ";\n";
                    }
                    cbuffer_decl += "}\n\n";

                    size_t main_pos = hlsl.find("void main");
                    if (main_pos != std::string::npos) {
                        hlsl.insert(main_pos, cbuffer_decl);
                    } else {
                        hlsl += cbuffer_decl;
                    }
                }
            }

            while ((pos = hlsl.find("imageLoad(")) != std::string::npos) {
                size_t paren_end = hlsl.find(')', pos);
                if (paren_end != std::string::npos) {
                    std::string args = hlsl.substr(pos + 10, paren_end - pos - 10);
                    size_t comma_pos = args.find(',');
                    if (comma_pos != std::string::npos) {
                        std::string image_name = args.substr(0, comma_pos);
                        std::string coord = args.substr(comma_pos + 1);
                        std::string replacement = image_name + ".Load(" + coord + ")";
                        hlsl.replace(pos, paren_end - pos + 1, replacement);
                    }
                }
            }

            while ((pos = hlsl.find("imageStore(")) != std::string::npos) {
                size_t paren_end = hlsl.find(')', pos);
                if (paren_end != std::string::npos) {
                    std::string args = hlsl.substr(pos + 11, paren_end - pos - 11);
                    size_t comma1 = args.find(',');
                    if (comma1 != std::string::npos) {
                        std::string image_name = args.substr(0, comma1);
                        std::string rest = args.substr(comma1 + 1);
                        size_t comma2 = rest.find(',');
                        if (comma2 != std::string::npos) {
                            std::string coord = rest.substr(0, comma2);
                            std::string value = rest.substr(comma2 + 1);
                            std::string replacement = image_name + "[" + coord + "] = " + value;
                            hlsl.replace(pos, paren_end - pos + 1, replacement);
                        }
                    }
                }
            }

            while ((pos = hlsl.find("gl_Position")) != std::string::npos) {
                size_t assign_pos = hlsl.find('=', pos);
                if (assign_pos != std::string::npos) {
                    size_t semicolon_pos = hlsl.find(';', assign_pos);
                    if (semicolon_pos != std::string::npos) {
                        std::string value = hlsl.substr(assign_pos + 1, semicolon_pos - assign_pos - 1);
                        std::string replacement = "VSOutput output; output.position = " + value + ";";
                        hlsl.replace(pos, semicolon_pos - pos + 1, replacement);
                    }
                }
            }

            if (stage == shader_stage::vertex) {
                if (hlsl.find("struct VSOutput") == std::string::npos) {
                    hlsl = "struct VSOutput { float4 position : SV_POSITION; };\n" + hlsl;
                }
            }

            if (stage == shader_stage::compute) {
                if (hlsl.find("[numthreads(") == std::string::npos) {
                    hlsl = "[numthreads(256, 1, 1)]\n" + hlsl;
                }
            }

            return hlsl;
        }

        void compile_shader(shader_stage stage, const std::string& source) {
            // 【P6-B R1】_fp16_native 标记分支：仅 compute 阶段走 DXC（cs_6_2 +
            // -enable-16bit-types，原生 float16_t 计算）。DXC 缺席/编译失败 ⇒
            // 明确抛错，不静默回 fxc 半吊子（是否尝试 native 由 AI 层
            // dx12_native_fp16_available 预检决定，RHI 只忠实执行）。
            // 非 native（含全部既有 name）照旧 D3DCompile/fxc cs_5_1——零变化。
            if (m_native_fp16 || m_sm610) {
                if (stage != shader_stage::compute) {
                    throw rhi_error("_fp16_native / _sm610 标记着色器仅支持 compute 阶段");
                }
                compile_shader_dxc_native(source);
                return;
            }

            const char* target = nullptr;
            const char* entry = "main";

            switch (stage) {
                case shader_stage::vertex:
                    target = "vs_5_1";
                    break;
                case shader_stage::fragment:
                    target = "ps_5_1";
                    break;
                case shader_stage::geometry:
                    target = "gs_5_1";
                    break;
                case shader_stage::compute:
                    target = "cs_5_1";
                    break;
                default:
                    throw rhi_error("不支持的着色器阶段");
            }

            UINT flags = 0;
#ifdef _DEBUG
            flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#endif

            ComPtr<ID3DBlob> shader_blob;
            ComPtr<ID3DBlob> error_blob;

            print(MES::_log, "<DX12_Shader> HLSL 源码:\n" + source);

            HRESULT hr = D3DCompile(
                source.c_str(),
                source.size(),
                nullptr,
                nullptr,
                nullptr,
                entry,
                target,
                flags,
                0,
                &shader_blob,
                &error_blob
            );

            if (FAILED(hr)) {
                std::string error_msg;
                if (error_blob) {
                    error_msg = static_cast<const char*>(error_blob->GetBufferPointer());
                }
                m_compile_log += error_msg + "\n";
                throw rhi_error("着色器编译失败: " + error_msg);
            }

            switch (stage) {
                case shader_stage::vertex:
                    shader_blob.CopyTo(&m_vertex_shader);
                    print(MES::_log, "<DX12_Shader> 顶点着色器编译成功");
                    break;
                case shader_stage::fragment:
                    shader_blob.CopyTo(&m_pixel_shader);
                    print(MES::_log, "<DX12_Shader> 像素着色器编译成功");
                    break;
                case shader_stage::geometry:
                    shader_blob.CopyTo(&m_geometry_shader);
                    print(MES::_log, "<DX12_Shader> 几何着色器编译成功");
                    break;
                case shader_stage::compute:
                    shader_blob.CopyTo(&m_compute_shader);
                    print(MES::_log, "<DX12_Shader> 计算着色器编译成功");
                    break;
                default:
                    break;
            }
        }

        // 【P6-B R1】DXC 原生 half 编译（cs_6_2 -enable-16bit-types）。
        // dxcompiler 经 rhi::dxc 动态加载（无链接期硬依赖）；失败抛明确 rhi_error。
        // 产物 IDxcBlob 拷入 D3DCreateBlob 的 ID3DBlob（成员类型不变，下游
        // get_compute_bytecode / CreateComputePipelineState 消费面零变化）。
        void compile_shader_dxc_native(const std::string& source) {
#ifndef DSWY_RHI_FP16_HAS_DXC
            (void)source;
            throw rhi_error("着色器 DXC 编译失败（native fp16）: 本构建无 dxcapi.h（MinGW/无 SDK），DXC 不可用");
#else
            const wchar_t* profile = m_sm610 ? L"cs_6_10" : L"cs_6_2";
            print(MES::_log, std::string("<DX12_Shader> HLSL 源码（DXC ") +
                  (m_sm610 ? "cs_6_10 SM 6.10" : "cs_6_2 native fp16") + "）:\n" + source);

            std::vector<uint8_t> bytecode;
            std::string error;
            if (!rhi::dxc::compile_with_profile(source, profile, {L"-enable-16bit-types"},
                                                bytecode, error)) {
                throw rhi_error(std::string("着色器 DXC 编译失败（") +
                                (m_sm610 ? "SM 6.10 cs_6_10" : "native fp16, cs_6_2") +
                                "）: " + error);
            }

            ComPtr<ID3DBlob> blob;
            HRESULT hr = D3DCreateBlob(bytecode.size(), &blob);
            if (FAILED(hr) || !blob) {
                throw rhi_error("DXC native fp16 字节码封装失败（D3DCreateBlob hr=0x" +
                                std::to_string(static_cast<unsigned long>(hr)) + "）");
            }
            std::memcpy(blob->GetBufferPointer(), bytecode.data(), bytecode.size());
            blob.CopyTo(&m_compute_shader);
            print(MES::_log, std::string("<DX12_Shader> 计算着色器 DXC 编译成功（") +
                  (m_sm610 ? "cs_6_10 SM 6.10" : "cs_6_2 native fp16") + ", " +
                  std::to_string(bytecode.size()) + " 字节）");
#endif
        }

        ComPtr<ID3DBlob> m_vertex_shader;
        ComPtr<ID3DBlob> m_pixel_shader;
        ComPtr<ID3DBlob> m_geometry_shader;
        ComPtr<ID3DBlob> m_compute_shader;
        bool m_is_valid;
        // 【P6-B R1】name 含 _fp16_native ⇒ compute 走 DXC；由构造时 name 提示置位
        bool m_native_fp16 = false;
        // 【T16】name 含 _sm610 且 RHI_SM610_LINALG 开 ⇒ compute 走 DXC cs_6_10
        bool m_sm610 = false;
        std::string m_compile_log;
    };

}
}
