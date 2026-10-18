// ==============================================================================
// context_host.cpp — RHI 上下文宿主层实现（游戏引擎基建 r2）
//
// 对应声明：include/engine/core/context_host.h（模型与契约见该文件头注释）。
//
// 本 TU 是宿主全部状态的唯一居所（物理池、逻辑计数、GL 绑定声明、违规计数），
// 静态对象 + 函数内互斥锁守护；宿主类（hosted*）刻意留在本 TU 内部（匿名
// 命名空间）——对外只经 contextHost 门面与 rhi 工厂的 context_provider_slot
// 钩子暴露，任何调用方不需要（也拿不到）宿主类类型。
//
// 后端可用性与 rhi 全局存在性宏严格对齐（MYLIB_RHI_HAS_* 顶层 CMake 定义、
// USE_GLFW 与 mylib_rhi_opengl 同源，本目标按目标补定义）：
//   · OpenGL 宿主需 MYLIB_RHI_HAS_OPENGL + USE_GLFW（无 GLFW 无法建隐藏共享窗口）
//   · DX12 宿主需 MYLIB_RHI_HAS_DX12（WIN32）
//   · 均不可用时 activate() 仍成功（提供器回退 registry 旧路径，行为=未激活）
// ==============================================================================

#include "engine/core/context_host.h"

#include "message/print.hpp"

#include "rhi/backend_registry.h"
#include "rhi/context.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
// 顺序约束：GLEW 头先于其它 GL 头（glew_init.h 自带 <GL/glew.h>），
// 与 tests/rhi 探针同款；gl_context.h 随后带入 GLFW 与窗口附件类型。
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_context.h"
#include "rhi/opengl/gl_device.h"     // gl_context::get_device 定义（inline）
#endif

#if defined(MYLIB_RHI_HAS_DX12)
#include "rhi/directx12/dx12_context.h"
#include "rhi/directx12/dx12_device.h"   // dx12_context::get_device 定义（inline）
#endif

namespace engine::core {

namespace {

// ==============================================================================
// 宿主全局状态（全部经 g_host_mutex 串行化；查询面例外见各 getter）
// ==============================================================================

std::mutex g_host_mutex;                 // 宿主状态总锁（初始化/归还/声明登记）
size_t g_logical_count = 0;              // 已初始化的宿主逻辑上下文总数（跨后端）
uint64_t g_next_physical_id = 1;         // 物理条目 id 分发（GL/DX12 共用，跨后端不重号）
std::atomic<uint64_t> g_gl_violations{0}; // GL 线程独占违规累计（无锁读）
// P1-② 共存观测累计：宿主激活期观测到「未走宿主的 GL 上下文」创建的次数
// （钩子内 registry 直造 + 宿主 GL initialize 登记点的非宿主绑定检测；无锁读）
std::atomic<uint64_t> g_coexist_warnings{0};

/// 环境变量强制回滚：MYLIB_RHI_CONTEXT_HOST ∈ {0,off,false,no}（大小写不敏感）
bool env_forces_rollback() {
    const char* raw = std::getenv("MYLIB_RHI_CONTEXT_HOST");
    if (!raw || !*raw) return false;
    std::string v(raw);
    std::transform(v.begin(), v.end(), v.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return v == "0" || v == "off" || v == "false" || v == "no";
}

// ==============================================================================
// OpenGL 宿主：share group 物理池 + win::window 适配壳 + 逻辑上下文
// ==============================================================================
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)

/// 宿主窗口适配壳：把宿主自建的隐藏 GLFW 窗口适配到 gl_context 的附件初始化
/// 路径（window_attachment 走 win::window 虚接口，gl_context 内所有非虚方法
/// （make_current / done_current / get_glfw_window / set_vsync）在附件模式下
/// 全部无条件可用——不依赖各 TU 是否定义 USE_GLFW，跨 TU 行为一致）。
class hostWindowShim : public win::window {
public:
    explicit hostWindowShim(GLFWwindow* win) : m_window(win) {
        framework_type_ = win::window_framework_type::glfw;
        rendering_backend_ = win::backend_rendering::opengl;
        w = 1;   // 与 gl_context 隐藏窗口同形（1x1）
        h = 1;
    }

    bool make_context_current() override {
        if (!m_window) return false;
        glfwMakeContextCurrent(m_window);
        return glfwGetCurrentContext() == m_window;
    }
    bool release_context() override {
        glfwMakeContextCurrent(nullptr);
        return true;
    }
    void swap_buffers() override {
        if (m_window) glfwSwapBuffers(m_window);
    }
    void* get_native_window_handle() override { return m_window; }
    void* get_native_context_handle() override { return glfwGetCurrentContext(); }
    void set_vsync(bool enabled) override { glfwSwapInterval(enabled ? 1 : 0); }

    GLFWwindow* window() const { return m_window; }

private:
    GLFWwindow* m_window = nullptr;
};

/// GL 物理共享组（r2 单组口径：同适配器单 GPU，首逻辑定组；
/// 多组/多适配器扩展点在此结构改 key 化即可）
struct glShareGroup {
    GLFWwindow* root = nullptr;          // 组根窗口（share 参数锚点，池持有至 ref==0）
    std::unique_ptr<hostWindowShim> root_shim; // 根窗口适配壳（首逻辑借用）
    size_t ref = 0;                      // 存活逻辑上下文引用计数
    uint64_t id = 0;                     // 物理条目 id
};

glShareGroup g_gl_group;
/// 每物理上下文（GLFWwindow*）的绑定声明：当前持有线程；无条目 = 未声明
std::map<GLFWwindow*, std::thread::id> g_gl_claims;

/// 按 gl_context::initialize 同款参数创建隐藏共享窗口（share=组根即加入共享组）
GLFWwindow* create_hidden_gl_window(GLFWwindow* share) {
    glfwSetErrorCallback(rhi::opengl::glfw_error_callback);
    rhi::opengl::glfw_last_error_code() = 0;
    rhi::opengl::glfw_last_error_desc().clear();

    if (!glfwInit()) {
        print(MES::_err, "<Engine_ContextHost> GLFW初始化失败");
        return nullptr;
    }

    // 与 gl_context::initialize 逐项对齐：4.6 Core + ForwardCompat + 隐藏窗口
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);

    GLFWwindow* w = glfwCreateWindow(1, 1, "OpenGL Context", nullptr, share);
    if (!w) {
        print(MES::_err, "<Engine_ContextHost> 创建共享组窗口失败");
        print(MES::_err, "<Engine_ContextHost> GLFW错误: code=" +
              std::to_string(rhi::opengl::glfw_last_error_code()) + " desc=" +
              (rhi::opengl::glfw_last_error_desc().empty() ? "<无>"
                                                           : rhi::opengl::glfw_last_error_desc()));
        // 与 gl_context 同款可定位提示：65542/65550 典型于远程/虚拟屏会话
        const int ec = rhi::opengl::glfw_last_error_code();
        if (ec == GLFW_API_UNAVAILABLE || ec == GLFW_PLATFORM_UNAVAILABLE) {
            print(MES::_err, "<Engine_ContextHost> 如为虚拟屏，请切换至物理显示器使用");
        }
    }
    return w;
}

/// GL 绑定声明（调用方须持 g_host_mutex）：登记/校验持有线程，违规不静默窃取
bool claim_gl_locked(GLFWwindow* w, std::thread::id tid) {
    auto it = g_gl_claims.find(w);
    if (it == g_gl_claims.end()) {
        g_gl_claims.emplace(w, tid);
        return true;
    }
    if (it->second == tid) return true;
    ++g_gl_violations;
    print(MES::_err, "<Engine_ContextHost> GL 上下文线程独占违规：他线程正持有本上下文，"
                     "拒绝切换（交接请先 release_gl_claim）");
    return false;
}

/// 宿主 GL 逻辑上下文（IS-A gl_context：既有 dynamic_cast / 非虚方法全兼容）
class hostedGlContext final : public rhi::opengl::gl_context {
public:
    hostedGlContext() = default;
    ~hostedGlContext() override {
        if (m_joined) shutdown();   // 防御：调用方未 shutdown 直接析构
        release_parked_window();    // P2-③：初始化失败路径停放的窗口/壳在此释放
                                    //（基类子对象随后同亡，读不到旧指针 ⇒ 无悬空）
    }

    bool initialize() override {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (m_joined) {
            print(MES::_war, "<Engine_ContextHost> GL 逻辑上下文已经初始化");
            return true;
        }

        const bool create_root = (g_gl_group.ref == 0);   // 首个逻辑 = 建组根
        GLFWwindow* share = create_root ? nullptr : g_gl_group.root;
        GLFWwindow* win = create_hidden_gl_window(share);
        if (!win) return false;

        // P1-② 共存观测（登记点可及范围）：本线程当前绑定若非宿主自有窗口
        // （组根 / 已登记成员），说明进程内存在绕开宿主的旧路径 GL 上下文——
        // 其析构 glfwTerminate 会连坐销毁宿主 share group 全部窗口 ⇒ 计数 +
        // WAR 告警（不阻断；约束与观测边界见 context_host.h【重要】段）。
        if (GLFWwindow* cur = glfwGetCurrentContext()) {
            const bool host_owned = (cur == g_gl_group.root) ||
                                    (g_gl_claims.find(cur) != g_gl_claims.end());
            if (!host_owned) {
                ++g_coexist_warnings;
                print(MES::_war, "<Engine_ContextHost> 宿主激活期检测到非宿主 GL 上下文"
                                 "正绑定于当前线程（旧路径直造）——其销毁将 glfwTerminate "
                                 "连坐宿主 share group；约束见 context_host.h【重要】段");
            }
        }

        auto shim = std::make_unique<hostWindowShim>(win);
        hostWindowShim* shim_ptr = shim.get();
        if (create_root) {
            g_gl_group.root = win;
            g_gl_group.root_shim = std::move(shim);
            g_gl_group.id = g_next_physical_id++;
        }

        // 复用既有附件初始化路径：GLEW 初始化、默认状态、绑定镜像清空、
        // 附件 make_current（本线程即成为绑定线程）全部与旧实现同源
        rhi::window_attachment att =
            rhi::window_attachment::from_window(shim_ptr);
        if (!initialize_with_attachment(att)) {
            // P2-③ 失败路径：基类已把 m_attachment/m_window 指向 win/shim
            // （gl_context.h 禁改、成员私有无法清空）⇒ 不能销毁（销毁即悬空，
            // get_glfw_window() 会 UAF），改为停放给本对象持有：指针在本对象
            // 生命周期内恒有效，由 release_parked_window（析构/重建）统一释放。
            release_parked_window();   // 释放早前停放（基类现指向本次 win，安全）
            if (create_root) {
                g_gl_group.root = nullptr;
                m_own_shim = std::move(g_gl_group.root_shim);   // 壳转由本对象停放
            } else {
                m_own_shim = std::move(shim);
            }
            m_own_window = win;
            if (glfwGetCurrentContext() == win) glfwMakeContextCurrent(nullptr);
            return false;
        }

        // P2-③：上次失败停放的窗口/壳（若有）——基类已改指新窗口，可安全释放
        release_parked_window();
        if (!create_root) {
            m_own_window = win;          // 非根逻辑：私有 share 成员窗口随自身存活
            m_own_shim = std::move(shim);
        }
        m_joined = true;
        m_physical_id = g_gl_group.id;
        ++g_gl_group.ref;
        ++g_logical_count;
        g_gl_claims[win] = std::this_thread::get_id();   // 初始化线程即持有者
        print(MES::_inf, "<Engine_ContextHost> GL 逻辑上下文加入共享组 id=" +
              std::to_string(m_physical_id.load()) + " ref=" + std::to_string(g_gl_group.ref));
        return true;
    }

    void shutdown() override {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (!m_joined) return;

        GLFWwindow* w = get_glfw_window();   // 基类清附件前先取窗口（归属判定用）
        rhi::opengl::gl_context::shutdown(); // 附件解绑；m_owns_window=false ⇒ 不销毁/不 terminate
        m_joined = false;
        if (w) g_gl_claims.erase(w);

        // 归还组引用：根窗口/根壳由池持有，最后一个逻辑退出时才销毁
        if (g_gl_group.ref > 0 && --g_gl_group.ref == 0) {
            if (g_gl_group.root) glfwDestroyWindow(g_gl_group.root);
            g_gl_group.root = nullptr;
            g_gl_group.root_shim.reset();
        }
        // P2-④ 非根逻辑：私有 share 成员窗口与基类 m_window 同指——此刻销毁会让
        // 基类 m_window 悬空（gl_context 私有成员不可清空、gl_context.h 禁改，
        // 无法同步置空）⇒ 改为停放：仅解绑当前线程绑定（与原「销毁即自动解绑」
        // 同效），窗口由 release_parked_window 在析构/重建时释放，保证对象
        // 生命周期内 get_glfw_window() 恒不 UAF。
        if (m_own_window && glfwGetCurrentContext() == m_own_window) {
            glfwMakeContextCurrent(nullptr);
        }
        m_own_shim.reset();   // 基类 shutdown 已清 m_attachment，壳可即刻释放
        m_physical_id = 0;
        if (g_logical_count > 0) --g_logical_count;
    }

    // GL 线程亲和入口：登记式独占（他线程抢占 ⇒ false + 违规计数，不窃取）。
    // 登记通过但驱动侧绑定失败（存在绕开宿主的物理持有者）⇒ 回滚本次登记，
    // 同样计违规并返回 false——登记面与驱动面双重自洽。
    bool make_current_on_thread() override {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (!m_joined) return false;
        GLFWwindow* w = get_glfw_window();
        if (!w) return false;

        const std::thread::id tid = std::this_thread::get_id();
        const auto it = g_gl_claims.find(w);
        const bool already_owner = (it != g_gl_claims.end() && it->second == tid);
        if (!claim_gl_locked(w, tid)) return false;   // 登记面拒绝（已计违规）

        glfwMakeContextCurrent(w);
        if (glfwGetCurrentContext() != w) {
            if (!already_owner) g_gl_claims.erase(w);   // 登记回滚（保持登记面自洽）
            ++g_gl_violations;
            print(MES::_err, "<Engine_ContextHost> GL 上下文绑定失败：驱动侧仍有"
                             "他线程持有当前绑定（绕开宿主的物理持有或未解绑交接）");
            return false;
        }
        return true;
    }

    // 查询面（contextHost 门面使用；宿主类 TU 内可见，不外泄）
    bool joined() const { return m_joined; }
    uint64_t physical_id() const { return m_physical_id; }

private:
    // P2-⑨：查询面（physical_id_of/is_hosted）在无锁侧读取 ⇒ 改原子，写侧仍由
    // g_host_mutex 串行化（避免 physical_id_of 被 ref_count_of 持锁调用的再加锁死锁）
    std::atomic<bool> m_joined = false;        // 已加入物理池（初始化成功）
    std::atomic<uint64_t> m_physical_id = 0;   // 所在物理条目 id
    GLFWwindow* m_own_window = nullptr;       // 私有 share 成员窗口（成功=非根自用；
                                              // 失败=停放，见 P2-③/P2-④）
    std::unique_ptr<hostWindowShim> m_own_shim; // 私有窗口的附件适配壳（随窗口同生命周期）

    // P2-③/P2-④：释放停放的私有窗口与适配壳。仅允许两个时机调用——
    //   ①initialize 失败后再次尝试且成功（基类已改指新窗口）
    //   ②对象析构（基类子对象随后销毁，旧指针不再可读）
    // 其余时机销毁会让基类 m_attachment/m_window 悬空（gl_context 私有成员
    // 不可清空且 gl_context.h 禁改），故一律保持停放，确保 get_glfw_window()
    // 在对象生命周期内恒不 UAF。
    void release_parked_window() {
        if (!m_own_window && !m_own_shim) return;
        if (m_own_window && glfwGetCurrentContext() == m_own_window) {
            glfwMakeContextCurrent(nullptr);   // 释放前解绑（与原销毁时 GLFW 自动解绑同效）
        }
        if (m_own_window) glfwDestroyWindow(m_own_window);
        m_own_window = nullptr;
        m_own_shim.reset();
    }
};

#endif // MYLIB_RHI_HAS_OPENGL && USE_GLFW

// ==============================================================================
// DirectX12 宿主：单 device 物理池（按适配器 LUID 记账）+ 逻辑上下文
// ==============================================================================
#if defined(MYLIB_RHI_HAS_DX12)

/// DX12 物理条目（r2 单池口径：首逻辑初始化的适配器即归并目标；
/// 多适配器扩展点在此结构改 key=LUID 的 map）
struct dx12Physical {
    Microsoft::WRL::ComPtr<ID3D12Device> device; // 共享设备（池持强引用至 ref==0）
    uint64_t adapter_luid = 0;                   // 归并适配器 LUID（诊断/测试判据）
    uint64_t id = 0;                             // 物理条目 id
    size_t ref = 0;                              // 存活逻辑上下文引用计数
};

dx12Physical g_dx12;

/// 设备适配器 LUID（诊断/测试判据）。
/// 口径来自 r2 spike 实测：ID3D12Device 不支持 QI → IDXGIDevice（E_NOINTERFACE），
/// 「QI DXGI 链反查适配器」在 D3D12 上不成立——直读 ID3D12Device::GetAdapterLuid()。
uint64_t query_adapter_luid(ID3D12Device* dev) {
    if (!dev) return 0;
    const LUID l = dev->GetAdapterLuid();
    return (static_cast<uint64_t>(l.HighPart) << 32) | static_cast<uint64_t>(l.LowPart);
}

/// 宿主 DX12 逻辑上下文（IS-A dx12_context：dynamic_cast / get_dx12_device 兼容）
class hostedDx12Context final : public rhi::directx12::dx12_context {
public:
    hostedDx12Context() = default;
    ~hostedDx12Context() override {
        if (m_joined) shutdown();   // 防御：调用方未 shutdown 直接析构
    }

    bool initialize() override {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (m_joined) {
            print(MES::_war, "<Engine_ContextHost> DX12 逻辑上下文已经初始化");
            return true;
        }

        if (g_dx12.ref > 0) {
            // 归并：加入共享设备（该路径自建独立三队列 + fence = 逻辑隔离的
            // 提交通道与同步边界；设备本体物理共享）
            if (!initialize_with_device(g_dx12.device)) {
                print(MES::_err, "<Engine_ContextHost> DX12 逻辑上下文加入共享设备失败");
                return false;
            }
            m_joined = true;
            m_physical_id = g_dx12.id;
            ++g_dx12.ref;
            ++g_logical_count;
            print(MES::_inf, "<Engine_ContextHost> DX12 逻辑上下文加入共享设备 id=" +
                  std::to_string(m_physical_id.load()) + " ref=" + std::to_string(g_dx12.ref));
            return true;
        }

        // 首个逻辑：走旧路径初始化（GPU 选择 + 设备 + 三队列），其设备即为池设备
        if (!rhi::directx12::dx12_context::initialize()) return false;
        ID3D12Device* raw = get_dx12_device();
        if (!raw) {
            rhi::directx12::dx12_context::shutdown();
            return false;
        }
        g_dx12.device = raw;   // ComPtr=裸指针 → AddRef（池自持强引用）
        g_dx12.adapter_luid = query_adapter_luid(raw);
        g_dx12.id = g_next_physical_id++;
        g_dx12.ref = 1;
        m_joined = true;
        m_physical_id = g_dx12.id;
        ++g_logical_count;
        print(MES::_inf, "<Engine_ContextHost> DX12 共享设备就绪 id=" +
              std::to_string(m_physical_id.load()) + " luid=" + std::to_string(g_dx12.adapter_luid));
        return true;
    }

    void shutdown() override {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (!m_joined) return;

        // 逻辑侧队列/fence/交换链/设备引用全部归还；池设备引用独立计数，
        // 不因本逻辑 shutdown 释放（最后一个逻辑退出才真正销毁）
        rhi::directx12::dx12_context::shutdown();
        m_joined = false;
        if (g_dx12.ref > 0 && --g_dx12.ref == 0) {
            g_dx12.device.Reset();
            g_dx12.adapter_luid = 0;
            g_dx12.id = 0;
        }
        m_physical_id = 0;
        if (g_logical_count > 0) --g_logical_count;
    }

    bool joined() const { return m_joined; }
    uint64_t physical_id() const { return m_physical_id; }

private:
    // P2-⑨：查询面（physical_id_of/is_hosted）在无锁侧读取 ⇒ 改原子，写侧由
    // g_host_mutex 串行化（与 GL 宿主同款，避免持锁再加锁死锁）
    std::atomic<bool> m_joined = false;
    std::atomic<uint64_t> m_physical_id = 0;
};

#endif // MYLIB_RHI_HAS_DX12

// ==============================================================================
// 提供器：context_factory::create 透明接入点（activate 安装 / deactivate 卸载）
// ==============================================================================
std::unique_ptr<rhi::context> host_provide(rhi::backend_type type) {
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (type == rhi::backend_type::opengl) {
        return std::make_unique<hostedGlContext>();
    }
#else
    if (type == rhi::backend_type::opengl) {
        // P1-② 可观测面（钩子内唯一可见的 GL registry 直造入口）：宿主激活但
        // 本构建未接管 GL ⇒ 经工厂的 GL 创建退回旧路径直造 ⇒ 计数 + WAR 告警。
        // （本分支下宿主无 GL share group；更广的共存约束与观测边界见
        //  context_host.h【重要】段与 coexist_warning_count()。）
        ++g_coexist_warnings;
        print(MES::_war, "<Engine_ContextHost> 宿主激活期检测到 GL 经工厂走旧路径"
                         "直造（本构建宿主未接管 GL，registry 直造）——未走宿主的"
                         "GL 上下文共存约束见 context_host.h【重要】段");
        return rhi::backend_registry::instance().create_context(type);
    }
#endif
#if defined(MYLIB_RHI_HAS_DX12)
    if (type == rhi::backend_type::directx12) {
        return std::make_unique<hostedDx12Context>();
    }
#endif
    // 宿主不接管的后端（vulkan/webui/未构建后端等）：等价旧路径直造，
    // 保证「激活 ≠ 改变不相关后端的行为」
    return rhi::backend_registry::instance().create_context(type);
}

} // namespace

// ==============================================================================
// contextHost 门面实现
// ==============================================================================

mylib::result<void> contextHost::activate() {
    if (env_forces_rollback()) {
        print(MES::_war, "<Engine_ContextHost> 环境变量 MYLIB_RHI_CONTEXT_HOST 强制回滚，"
                         "拒绝激活（保持旧行为）");
        return mylib::result<void>::failure(
            mylib::error_code::unavailable,
            "MYLIB_RHI_CONTEXT_HOST 强制回滚，宿主未激活");
    }
    // P1-② 一次性共存约束提示（每进程至多打印一次）
    static std::once_flag g_coexist_notice;
    std::call_once(g_coexist_notice, [] {
        print(MES::_war, "<Engine_ContextHost> 【重要】宿主激活期间禁止创建/销毁未走宿主的"
                         "无窗口 GL 上下文（旧路径 gl_context 析构会 glfwTerminate 连坐销毁"
                         "宿主 share group 全部窗口）——此类操作须整体落在 activate 之前或 "
                         "deactivate 之后，详见 context_host.h【重要】段");
    });
    std::lock_guard<std::mutex> lock(g_host_mutex);
    rhi::set_context_provider(&host_provide);
    print(MES::_inf, "<Engine_ContextHost> 上下文宿主已激活：后续 rhi::create_context / "
                     "context_factory::create 透明归并（deactivate 可回滚）");
    return mylib::result<void>::success();
}

mylib::result<void> contextHost::deactivate() {
    std::lock_guard<std::mutex> lock(g_host_mutex);
    rhi::set_context_provider(rhi::context_provider{});
    print(MES::_inf, "<Engine_ContextHost> 上下文宿主已去激活：后续创建回旧路径"
                     "（已创建的宿主逻辑上下文不受影响）");
    return mylib::result<void>::success();
}

bool contextHost::is_active() {
    return static_cast<bool>(rhi::get_context_provider());   // P1-① 原子快照读
}

size_t contextHost::logical_count() {
    std::lock_guard<std::mutex> lock(g_host_mutex);
    return g_logical_count;
}

size_t contextHost::physical_count() {
    std::lock_guard<std::mutex> lock(g_host_mutex);
    size_t n = 0;
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (g_gl_group.ref > 0) ++n;
#endif
#if defined(MYLIB_RHI_HAS_DX12)
    if (g_dx12.ref > 0) ++n;
#endif
    return n;
}

uint64_t contextHost::physical_id_of(const rhi::context* logical) {
    if (!logical) return 0;
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (auto* gl = dynamic_cast<const hostedGlContext*>(logical)) {
        return gl->joined() ? gl->physical_id() : 0;
    }
#endif
#if defined(MYLIB_RHI_HAS_DX12)
    if (auto* dx = dynamic_cast<const hostedDx12Context*>(logical)) {
        return dx->joined() ? dx->physical_id() : 0;
    }
#endif
    return 0;   // 非宿主对象（旧路径创建 / 其它上下文实现）
}

bool contextHost::is_hosted(const rhi::context* logical) {
    if (!logical) return false;
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (dynamic_cast<const hostedGlContext*>(logical)) return true;
#endif
#if defined(MYLIB_RHI_HAS_DX12)
    if (dynamic_cast<const hostedDx12Context*>(logical)) return true;
#endif
    return false;
}

size_t contextHost::ref_count_of(const rhi::context* logical) {
    if (!logical) return 0;
    std::lock_guard<std::mutex> lock(g_host_mutex);
    const uint64_t want = physical_id_of(logical);
    if (want == 0) return 0;
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (g_gl_group.ref > 0 && g_gl_group.id == want) return g_gl_group.ref;
#endif
#if defined(MYLIB_RHI_HAS_DX12)
    if (g_dx12.ref > 0 && g_dx12.id == want) return g_dx12.ref;
#endif
    return 0;
}

bool contextHost::is_thread_owner(const rhi::context* logical) {
    if (!logical) return false;
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (auto* gl = dynamic_cast<const hostedGlContext*>(logical)) {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (!gl->joined()) return false;
        GLFWwindow* w = gl->get_glfw_window();   // 基类方法 const 可用
        if (!w) return false;
        auto it = g_gl_claims.find(w);
        return it != g_gl_claims.end() && it->second == std::this_thread::get_id();
    }
#endif
    return false;   // DX12 无上下文亲和约束 / 非宿主对象
}

uint64_t contextHost::gl_thread_violation_count() {
    return g_gl_violations.load(std::memory_order_relaxed);
}

uint64_t contextHost::coexist_warning_count() {
    // P1-②：宿主激活期观测到「未走宿主的 GL 上下文」的累计（无锁读；
    // 观测能力边界见 context_host.h【重要】段）
    return g_coexist_warnings.load(std::memory_order_relaxed);
}

mylib::result<void> contextHost::release_gl_claim(const rhi::context* logical) {
    if (!logical) {
        return mylib::result<void>::failure(mylib::error_code::null_pointer,
                                            "逻辑上下文为空");
    }
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    if (auto* gl = dynamic_cast<const hostedGlContext*>(logical)) {
        std::lock_guard<std::mutex> lock(g_host_mutex);
        if (!gl->joined()) {
            return mylib::result<void>::failure(mylib::error_code::not_initialized,
                                                "逻辑上下文未初始化（无绑定声明）");
        }
        GLFWwindow* w = gl->get_glfw_window();   // 基类方法 const 可用
        if (!w) {
            return mylib::result<void>::failure(mylib::error_code::not_found,
                                                "逻辑上下文无物理窗口（未初始化）");
        }
        auto it = g_gl_claims.find(w);
        if (it == g_gl_claims.end()) {
            return mylib::result<void>::failure(mylib::error_code::not_found,
                                                "当前无绑定声明可释放");
        }
        if (it->second != std::this_thread::get_id()) {
            return mylib::result<void>::failure(
                mylib::error_code::unavailable, "绑定声明由其他线程持有，仅持有线程可释放");
        }
        g_gl_claims.erase(it);
        return mylib::result<void>::success();
    }
#endif
    return mylib::result<void>::failure(mylib::error_code::unsupported,
                                        "仅 GL 宿主逻辑上下文具有线程绑定声明");
}

} // namespace engine::core
