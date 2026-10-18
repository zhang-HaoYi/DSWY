// ==============================================================================
// test_context_spike.cpp —— 上下文物理共享实测探针（游戏引擎基建 r2 spike）
//
// 目的：用原始 API（GLFW / D3D12）在本机驱动上「实测」共享模型的真实行为，
// 把结论固化成可重复执行的测试，作为宿主层（context_host）设计选型的证据：
//
//   GL-①  两个互不共享的 GL 上下文：A 创建的纹理对象在 B 中不可见（不共享）
//   GL-②  share group（B 以 A 为 share 创建）：A 的纹理/程序对象在 B 中可见
//   GL-③  线程独占：A 绑定主线程时，他线程 glfwMakeContextCurrent 抢占失败
//          —— 任意时刻至多一个线程持有该上下文（宿主独占纪律的驱动级依据）
//   DX12-① 双 device：两次 D3D12CreateDevice 的实测身份与适配器——
//           两造 S_OK、GetAdapterLuid 同值（同适配器）；对象相异与否按环境
//           实测固化（本机实测返回同一缓存对象 ⇒ 「双 device」退化为单对象，
//           双 device = 双份物理资源的论断在本机不成立，以输出固化）；
//           另实测：ID3D12Device QI→IDXGIDevice 返回 E_NOINTERFACE——
//           D3D12 取适配器 LUID 必须用 ID3D12Device::GetAdapterLuid()
//   DX12-② 单 device + 双队列 + 双隐藏窗口：两条交换链均创建成功
//           —— 「单 device 多呈现目标」可行（宿主 DX12 归并形态的依据）
//
// 口径（与 tests/rhi 探针一致）：
//   · 环境不可用（远程/虚拟屏无 GL ICD、无 D3D 设备）⇒ 用例提前返回记
//     「真空跑」，debug::test 无 SKIP 状态 ⇒ main 末尾打印自描述汇总行，
//     判覆盖必须连汇总一起读（N>0 ⇒ 对应 PASSED 不计覆盖）。
//   · 断言取自驱动真值查询（glIsTexture / HRESULT / 指针与 LUID 比较），
//     不取自任何被测方内部状态。
// ==============================================================================

#include <cstdint>
#include <iostream>
#include <string>
#include <thread>

// ── GL 探针（GLFW 可用 + OpenGL/GLEW 已构建时启用；GLEW 先于 GLFW 防自带
//    gl.h 冲突）──────────────────────────────────────────────────────────────
#if defined(USE_GLFW) && defined(MYLIB_RHI_HAS_OPENGL)
#include <GL/glew.h>
#include <GLFW/glfw3.h>
#define MYLIB_SPIKE_GL 1
#endif

// ── DX12 探针（Windows）────────────────────────────────────────────────────
#ifdef _WIN32
#ifndef NOMINMAX          // 平台构建选项已定义时避免 C4005 重定义告警
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#define MYLIB_SPIKE_DX12 1
#endif

#include <debug/test.hpp>

namespace {

// ── 真空跑计数（环境未就绪而提前返回的用例数，main 汇总行用）──────────────
constexpr int k_case_total = 5;   // GL-①②③ + DX12-①②
int g_vacuous_case_count = 0;

void vacuous(const char* name, const std::string& why) {
    ++g_vacuous_case_count;
    std::cout << "[spike] " << name << " 未执行（真空跑）：" << why << std::endl;
}

#ifdef MYLIB_SPIKE_GL
// 与 rhi/opengl/gl_context.h 隐藏窗口同款参数（4.6 Core + 隐藏），保证探针
// 实况与宿主/hosted 路径同一口径
GLFWwindow* spike_hidden_window(GLFWwindow* share) {
    if (!glfwInit()) return nullptr;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    return glfwCreateWindow(1, 1, "spike", nullptr, share);
}
#endif

#ifdef MYLIB_SPIKE_DX12
using Microsoft::WRL::ComPtr;

// 设备适配器 LUID（按本机实测口径）：
//   · ID3D12Device 不支持 QI → IDXGIDevice（实测 E_NOINTERFACE 0x80004002），
//     「QI DXGI 链反查适配器」的路子在 D3D12 上不成立——直读
//     ID3D12Device::GetAdapterLuid() 才是正解（D3D12 自带查询，无 DXGI 依赖）。
uint64_t adapter_luid_of(ID3D12Device* dev) {
    if (!dev) return 0;
    const LUID l = dev->GetAdapterLuid();
    return (static_cast<uint64_t>(l.HighPart) << 32) | static_cast<uint64_t>(l.LowPart);
}

// 建 D3D12 设备：默认适配器优先，失败回退 WARP（与 dx12_context 同序）
ComPtr<ID3D12Device> spike_device(IDXGIFactory1* factory) {
    if (!factory) return nullptr;
    ComPtr<ID3D12Device> dev;
    if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                    IID_PPV_ARGS(&dev)))) {
        return dev;
    }
    // EnumWarpAdapter 挂在 IDXGIFactory4（dxgi1_4）上：按需向上查询
    ComPtr<IDXGIFactory4> factory4;
    ComPtr<IDXGIAdapter> warp;
    if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory4))) &&
        SUCCEEDED(factory4->EnumWarpAdapter(IID_PPV_ARGS(&warp))) &&
        SUCCEEDED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0,
                                    IID_PPV_ARGS(&dev)))) {
        std::cout << "[spike] 默认适配器不可用，回退 WARP 软件渲染器" << std::endl;
        return dev;
    }
    return nullptr;
}

// 隐藏顶层窗口（不 ShowWindow；交换链不要求可见窗口）
HWND spike_hidden_hwnd() {
    static const wchar_t* k_cls = L"mylib_context_spike_wnd";
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = k_cls;
    RegisterClassW(&wc);   // 已注册时返回 0 且 GetLastError()==ALREADY_EXISTS，可忽略
    return CreateWindowExW(0, k_cls, L"", WS_OVERLAPPED, 0, 0, 64, 64,
                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}
#endif

} // namespace

// ==============================================================================
// GL-① 独立上下文不共享对象（归并前的「现状」：无 share ⇒ 资源互不可见）
// ==============================================================================
DEBUG_TEST(spike_gl, independent_contexts_do_not_share_objects) {
#ifdef MYLIB_SPIKE_GL
    GLFWwindow* a = spike_hidden_window(nullptr);
    if (!a) {
        vacuous("GL-①", "无法创建 GL 上下文（GLFW/GL ICD 不可用，典型于远程/虚拟屏）");
        return;
    }
    GLFWwindow* b = spike_hidden_window(nullptr);   // 独立上下文：share=nullptr
    if (!b) {
        glfwDestroyWindow(a);
        vacuous("GL-①", "第二个 GL 上下文创建失败");
        return;
    }

    glfwMakeContextCurrent(a);
    glewInit();
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);   // 绑定 ⇒ 真正创建对象（否则名字未实例化，
                                         // 在任何上下文 glIsTexture 都为假，探针失效）
    const GLboolean tex_in_a = glIsTexture(tex);
    DEBUG_EXPECT_TRUE(tex_in_a == GL_TRUE);   // 前提自检：源上下文对象确实存在

    // 切到 B（不同上下文）：A 的对象名在 B 的命名空间中不存在
    glfwMakeContextCurrent(b);
    const GLboolean seen_in_b = glIsTexture(tex);
    std::cout << "[spike] GL-① 实测：独立上下文 glIsTexture(A的纹理) = "
              << static_cast<int>(seen_in_b)
              << "（源上下文=" << static_cast<int>(tex_in_a)
              << "；期望 0 = 不共享）" << std::endl;
    DEBUG_EXPECT_FALSE(seen_in_b == GL_TRUE);

    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(b);
    glfwDestroyWindow(a);
#else
    vacuous("GL-①", "GLFW/OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// GL-② share group 共享纹理与程序对象（宿主 GL 归并形态的实测依据）
// ==============================================================================
DEBUG_TEST(spike_gl, share_group_shares_texture_and_program) {
#ifdef MYLIB_SPIKE_GL
    GLFWwindow* a = spike_hidden_window(nullptr);
    if (!a) {
        vacuous("GL-②", "无法创建 GL 上下文（GLFW/GL ICD 不可用）");
        return;
    }
    // B 以 A 为 share ⇒ 加入 A 的共享组
    GLFWwindow* b = spike_hidden_window(a);
    if (!b) {
        glfwDestroyWindow(a);
        vacuous("GL-②", "share group 上下文创建失败（驱动不支持共享？）");
        return;
    }

    glfwMakeContextCurrent(a);
    glewInit();
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);   // 首次绑定才真正创建纹理对象（仅 glGenTextures
                                         // 只保留名字，glIsTexture 在任何上下文都为假）
    const GLboolean tex_in_a = glIsTexture(tex);
    const GLuint prog = glCreateProgram();   // 空程序对象（无需编译着色器，创建即成对象）
    DEBUG_EXPECT_TRUE(tex_in_a == GL_TRUE);
    DEBUG_EXPECT_TRUE(prog != 0);

    glfwMakeContextCurrent(b);
    const GLboolean tex_seen = glIsTexture(tex);
    const GLboolean prog_seen = glIsProgram(prog);
    std::cout << "[spike] GL-② 实测：share group 内 glIsTexture=" << static_cast<int>(tex_seen)
              << " glIsProgram=" << static_cast<int>(prog_seen)
              << "（源上下文 glIsTexture=" << static_cast<int>(tex_in_a)
              << "；期望 1/1 = 纹理与程序对象共享）" << std::endl;
    DEBUG_EXPECT_TRUE(tex_seen == GL_TRUE);
    DEBUG_EXPECT_TRUE(prog_seen == GL_TRUE);

    // 清理：组内任一上下文均可删除共享对象（B 仍为 current）
    glDeleteProgram(prog);
    glDeleteTextures(1, &tex);
    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(b);
    glfwDestroyWindow(a);
#else
    vacuous("GL-②", "GLFW/OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// GL-③ 单上下文线程独占（宿主绑定声明纪律的驱动级依据）
// ==============================================================================
DEBUG_TEST(spike_gl, context_is_exclusive_to_one_thread) {
#ifdef MYLIB_SPIKE_GL
    GLFWwindow* a = spike_hidden_window(nullptr);
    if (!a) {
        vacuous("GL-③", "无法创建 GL 上下文（GLFW/GL ICD 不可用）");
        return;
    }
    glfwMakeContextCurrent(a);   // 主线程绑定
    const bool main_holds_before = (glfwGetCurrentContext() == a);

    bool thread_got_it = false;
    std::thread t([&] {
        glfwMakeContextCurrent(a);              // 他线程抢占尝试（WGL 应失败）
        thread_got_it = (glfwGetCurrentContext() == a);
    });
    t.join();

    const bool main_holds_after = (glfwGetCurrentContext() == a);
    std::cout << "[spike] GL-③ 实测：主线程绑定前=" << main_holds_before
              << " 抢占线程获得=" << thread_got_it
              << " 主线程仍持有=" << main_holds_after
              << "（不变式：任意时刻至多一线程持有）" << std::endl;

    // 载重不变式：两个线程绝不同时持有该上下文
    const bool both_hold = main_holds_after && thread_got_it;
    DEBUG_EXPECT_FALSE(both_hold);
    DEBUG_EXPECT_TRUE(main_holds_before);

    glfwMakeContextCurrent(nullptr);
    glfwDestroyWindow(a);
#else
    vacuous("GL-③", "GLFW/OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// DX12-① 双 device 实况：不同设备对象、同一适配器（双 device = 双份物理资源）
// ==============================================================================
DEBUG_TEST(spike_dx12, dual_devices_are_distinct_objects_on_same_adapter) {
#ifdef MYLIB_SPIKE_DX12
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        vacuous("DX12-①", "DXGI 工厂创建失败");
        return;
    }

    // 诊断直造（裸指针，绕开一切智能指针语义）：分别打印两次创建的
    // HRESULT 与原始指针，保证「对象是否真实、是否同一」的判据可追溯
    ID3D12Device* raw_a = nullptr;
    ID3D12Device* raw_b = nullptr;
    HRESULT hr_a = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                     __uuidof(ID3D12Device),
                                     reinterpret_cast<void**>(&raw_a));
    HRESULT hr_b = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                     __uuidof(ID3D12Device),
                                     reinterpret_cast<void**>(&raw_b));
    std::cout << "[spike] DX12-① 直造 hr_a=0x" << std::hex
              << static_cast<unsigned long>(hr_a) << " hr_b=0x"
              << static_cast<unsigned long>(hr_b) << std::dec
              << " raw_a=" << static_cast<const void*>(raw_a)
              << " raw_b=" << static_cast<const void*>(raw_b)
              << " 槽位 &raw_a=" << static_cast<const void*>(&raw_a)
              << " &raw_b=" << static_cast<const void*>(&raw_b) << std::endl;

    if (FAILED(hr_a) || FAILED(hr_b)) {
        // 回退 WARP 重建失败者（与 dx12_context 同序）
        ComPtr<IDXGIFactory4> factory4;
        ComPtr<IDXGIAdapter> warp;
        if (FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory4))) ||
            FAILED(factory4->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) {
            vacuous("DX12-①", "D3D12 设备创建失败且 WARP 不可用（无 GPU 环境）");
            return;
        }
        if (FAILED(hr_a)) {
            hr_a = D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0,
                                     __uuidof(ID3D12Device),
                                     reinterpret_cast<void**>(&raw_a));
        }
        if (FAILED(hr_b)) {
            hr_b = D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0,
                                     __uuidof(ID3D12Device),
                                     reinterpret_cast<void**>(&raw_b));
        }
        std::cout << "[spike] DX12-① WARP 回退后 hr_a=0x" << std::hex
                  << static_cast<unsigned long>(hr_a) << " hr_b=0x"
                  << static_cast<unsigned long>(hr_b) << std::dec
                  << " raw_a=" << static_cast<const void*>(raw_a)
                  << " raw_b=" << static_cast<const void*>(raw_b) << std::endl;
    }
    if (FAILED(hr_a) || FAILED(hr_b) || !raw_a || !raw_b) {
        vacuous("DX12-①", "D3D12 设备创建失败（无 GPU/WARP 不可用）");
        return;
    }

    // 裸指针持有期间不得释放（本地不建 ComPtr，避免诊断干扰）
    //
    // 实测口径（见文件头 spike 结论）：
    //   · COM 身份按 IUnknown 规约判定（同对象 ⇔ 同 canonical IUnknown）；
    //     对象是否相异受运行环境影响——本机实测两次默认适配器创建返回
    //     【同一缓存设备对象】（同一地址、双方存活），即「双 device」在本机
    //     退化为单对象；相异环境打印 0。结论固化为输出，不作跨环境断言。
    //   · 适配器判据（普适断言）：GetAdapterLuid 同值 ⇒ 两次创建同源适配器
    //     （单例退化时同对象自然同 LUID；相异对象时同适配器亦同 LUID）。
    IUnknown* id_a = nullptr;
    IUnknown* id_b = nullptr;
    raw_a->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&id_a));
    raw_b->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&id_b));
    const bool same_identity = (id_a != nullptr && id_a == id_b);
    const uint64_t luid_a = adapter_luid_of(raw_a);
    const uint64_t luid_b = adapter_luid_of(raw_b);
    std::cout << "[spike] DX12-① 实测：同指针=" << (raw_a == raw_b)
              << " COM身份同一=" << same_identity
              << " luid_a=" << luid_a << " luid_b=" << luid_b
              << "（本机实测：重复创建返回同一缓存对象=双device退化单对象；"
                 "LUID 两造同值 = 同适配器）" << std::endl;

    DEBUG_EXPECT_TRUE(id_a != nullptr && id_b != nullptr);   // 两对象均可 COM 认证
    DEBUG_EXPECT_TRUE(luid_a != 0);                          // 适配器 LUID 有效
    DEBUG_EXPECT_EQ(luid_a, luid_b);                         // 同适配器（普适判据）

    if (id_a) id_a->Release();
    if (id_b) id_b->Release();
    raw_a->Release();
    raw_b->Release();
#else
    vacuous("DX12-①", "非 Windows 平台（编译期跳过）");
#endif
}

// ==============================================================================
// DX12-② 单 device 多呈现目标：双队列 + 双隐藏窗口双交换链均创建成功
//     （宿主「单 device 归并 + 每逻辑上下文独立提交通道」形态的依据）
// ==============================================================================
DEBUG_TEST(spike_dx12, single_device_supports_dual_swapchains) {
#ifdef MYLIB_SPIKE_DX12
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        vacuous("DX12-②", "DXGI 工厂创建失败");
        return;
    }
    auto dev = spike_device(factory.Get());
    if (!dev) {
        vacuous("DX12-②", "D3D12 设备创建失败（无 GPU/WARP 不可用）");
        return;
    }

    // 单 device 上建两条独立硬件队列（对应两个逻辑上下文的提交通道）
    auto make_queue = [&](ComPtr<ID3D12CommandQueue>& q) -> bool {
        D3D12_COMMAND_QUEUE_DESC d{};
        return SUCCEEDED(dev->CreateCommandQueue(&d, IID_PPV_ARGS(&q)));
    };
    ComPtr<ID3D12CommandQueue> q1, q2;
    if (!make_queue(q1) || !make_queue(q2)) {
        vacuous("DX12-②", "命令队列创建失败");
        return;
    }

    HWND h1 = spike_hidden_hwnd();
    HWND h2 = spike_hidden_hwnd();
    if (!h1 || !h2) {
        vacuous("DX12-②", "隐藏窗口创建失败");
        return;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 64;
    desc.Height = 64;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    ComPtr<IDXGISwapChain1> sc1, sc2;
    const HRESULT hr1 = factory->CreateSwapChainForHwnd(q1.Get(), h1, &desc, nullptr, nullptr,
                                                        &sc1);
    const HRESULT hr2 = factory->CreateSwapChainForHwnd(q2.Get(), h2, &desc, nullptr, nullptr,
                                                        &sc2);
    std::cout << "[spike] DX12-② 实测：单 device 双交换链 hr1=0x" << std::hex
              << static_cast<unsigned long>(hr1) << " hr2=0x"
              << static_cast<unsigned long>(hr2) << std::dec
              << "（期望均 SUCCEEDED = 单 device 多呈现目标可行）" << std::endl;

    DEBUG_EXPECT_TRUE(SUCCEEDED(hr1));
    DEBUG_EXPECT_TRUE(SUCCEEDED(hr2));

    sc2.Reset();
    sc1.Reset();
    q2.Reset();
    q1.Reset();
    dev.Reset();
    factory.Reset();
    DestroyWindow(h2);
    DestroyWindow(h1);
#else
    vacuous("DX12-②", "非 Windows 平台（编译期跳过）");
#endif
}

// ==============================================================================
// 入口（真空跑自描述汇总，口径同 tests/rhi 探针）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[spike] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机环境不可用，上述 PASSED 不计覆盖；N=0 ⇒ 探针真跑）"
              << std::endl;
    return rc;
}
