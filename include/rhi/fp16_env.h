// fp16_env.h - fp16/fp32 混合精度 RHI 环境开关与原生 half 可用性基建（P6 阶段 B R1）
//
// 职责（方案 §8.2 / §10 P6 / 交接 §5 T6）：
// - RHI_FP16_LEGACY_FP32 回退开关：进程启动读 env=1 即开（模式同
//   opengl/gl_command.h:23-32 gl_env_on）；开关开 ⇒ AI 着色器选择层绝不选
//   路线 B 原生 half 变体（强制回路线 A `_fp16` 变体 = fp32 计算 + fp16 存储）。
//   与 TrainConfig::autocast 正交（autocast=0 本就不进变体）。用于路线 B 上线后
//   真机故障的分钟级回退。
// - `_fp16_native` 着色器名标记识别（name 含标记 ⇒ DX12 compute 走 DXC cs_6_2）。
// - name 提示传递：set_shader 在 create_shader 前经 shader_name_hint_guard 写入
//   config.name，dx12_shader 构造时读取——不动 rhi::device 公有虚接口。
// - DX12 native fp16 可用性预检（一次性、线程安全缓存：dxcompiler 能加载 且 能用
//   DxcCreateInstance 编译一条最小 cs_6_2 half 测试 ⇒ available；失败 ⇒ unavailable，
//   后续 pick 永不选 native）。dxcompiler.dll 动态加载（LoadLibrary，无链接期硬依赖），
//   搜索序：exe 目录 → System32（标准搜索）→ Windows Kits bin（运行时枚举最新）。
// - GL native fp16 扩展可用性缓存位（真实扩展探测由 opengl/glew_init.h 的
//   glew_manager::probe_native_fp16_extensions 写入；缺省 false ⇒ pick 恒回退路线 A）。
//
// 分支隔离（C1 铁律）：本头全部缺省值不改变既有路径——fp16_legacy_fp32 缺省读 env
// （未设 ⇒ false）、gl 可用性缺省 false、dx12 可用性仅在显式查询时惰性探测；
// OFF 轨（autocast=0）不触达任何新增分支。

#ifndef MYLIB_RHI_FP16_ENV_H
#define MYLIB_RHI_FP16_ENV_H

#include <atomic>
#include <cstdlib>
#include <string>

namespace rhi {

// env 读取（模式同 opengl/gl_command.h:23-32 gl_env_on）
inline bool fp16_env_on(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] == '1';
}

// RHI_FP16_LEGACY_FP32：进程启动读 env；也可运行时直接赋值（诊断/A-B/单测，
// 模式同 gl_dispatch_debug_log 等 V1/V2/V3 开关）。
inline bool fp16_legacy_fp32 = fp16_env_on("RHI_FP16_LEGACY_FP32");

// name 标记：name 含 "_fp16_native" ⇒ 该变体走路线 B
// （DX12=DXC cs_6_2 -enable-16bit-types；GL=原生 half 扩展变体，R2 接线）
inline bool name_is_fp16_native(const std::string& name) {
    return name.find("_fp16_native") != std::string::npos;
}

// ===== name 提示（shader 创建链路小改：仅传 name 标记，不动公有虚接口）=====
// set_shader 在 create_shader 前写入 config.name，dx12_shader 构造时读取；
// 由 shader_name_hint_guard 保证异常路径也清空（不留跨着色器污染）。
// thread_local：多线程各自独立、无共享竞争。GL 路径忽略该提示。
inline std::string& pending_shader_name_hint() {
    static thread_local std::string hint;
    return hint;
}

struct shader_name_hint_guard {
    explicit shader_name_hint_guard(const std::string& name) {
        pending_shader_name_hint() = name;
    }
    ~shader_name_hint_guard() { pending_shader_name_hint().clear(); }
    shader_name_hint_guard(const shader_name_hint_guard&) = delete;
    shader_name_hint_guard& operator=(const shader_name_hint_guard&) = delete;
};

// ===== GL native fp16 扩展可用性（缓存位；真实探测见 opengl/glew_init.h）=====
// 缺省 false = 未探测/不可用 ⇒ pick_shader GL native 轴恒回退路线 A（安全方向）。
inline std::atomic<bool> g_gl_native_fp16_avail{false};
inline bool gl_native_fp16_available() {
    return g_gl_native_fp16_avail.load(std::memory_order_relaxed);
}

// ===== DX12 native fp16（DXC）可用性 =====
// 测试/反证覆写：-1=自动探测（缺省），0=强制不可用，1=强制可用（模式同
// rhi::desc_cache_force_hash_collision 进程级开关，但为进程内变量便于单测四象限）。
inline std::atomic<int> g_dx12_native_fp16_avail_override{-1};

// dxcapi.h 仅 Windows SDK 提供；MinGW 等无 SDK 头的 WIN32 工具链 ⇒ 恒 unavailable（不破编译）
#if defined(_WIN32) && defined(__has_include)
#if __has_include(<dxcapi.h>)
#define MYLIB_RHI_FP16_HAS_DXC 1
#endif
#endif

#ifdef MYLIB_RHI_FP16_HAS_DXC

// 公共头口径（同 CV/camera/camera_base.h）：外部使用方未定义时先行定义，
// 防 windows.h 宏污染（min/max）与全量头膨胀。
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <dxcapi.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <vector>

// 注意：本块已在外层 namespace rhi 内——只开 dxc 子命名空间（写 rhi::dxc 会嵌套成 rhi::rhi::dxc）
namespace dxc {

// dxcompiler.dll 动态加载结果（进程级一次，函数局部静态 ⇒ C++11 线程安全初始化）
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

// 编译一条 compute HLSL（UTF-8 源，entry 固定 main，profile 固定 cs_6_2——与
// dx12_shader fxc 路径的 entry 硬编码口径一致）到 DXIL 字节码。
// 调用方负责按需附加 -enable-16bit-types。失败返回 false 并写 error（含 DXC 错误输出）。
inline bool compile(const std::string& source_utf8,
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

    std::vector<LPCWSTR> args = {L"-T", L"cs_6_2", L"-E", L"main"};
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

} // namespace dxc

// 一次性、线程安全：dxcompiler 可加载 且 可编译一条最小 cs_6_2 native half 测试
// ⇒ available。失败/异常 ⇒ unavailable（缓存后不再重试）。惰性首查触发——
// OFF 轨与未接 native 源的 pick 调用零开销（不查询）。
inline bool dx12_native_fp16_available() {
    const int ov = g_dx12_native_fp16_avail_override.load(std::memory_order_relaxed);
    if (ov >= 0) return ov == 1;
    static const bool ok = []() {
        std::vector<uint8_t> bc;
        std::string err;
        // 最小 native half 测试：float16_t 需要 -enable-16bit-types + cs_6_2；
        // fxc（cs_5_1）编译此源必失败 ⇒ 正好区分「真 DXC native」与「fxc 误编」
        static const char* k_probe_src =
            "[numthreads(8, 1, 1)]\n"
            "void main(uint3 id : SV_DispatchThreadID) {\n"
            "    float16_t v = float16_t(id.x);\n"
            "    (void)v;\n"
            "}\n";
        const bool ok = rhi::dxc::compile(k_probe_src, {L"-enable-16bit-types"}, bc, err);
        return ok && !bc.empty();
    }();
    return ok;
}

#else // !MYLIB_RHI_FP16_HAS_DXC（非 WIN32，或 WIN32 但无 dxcapi.h——如 MinGW）

inline bool dx12_native_fp16_available() { return false; }

#endif // MYLIB_RHI_FP16_HAS_DXC

} // namespace rhi

#endif // MYLIB_RHI_FP16_ENV_H
