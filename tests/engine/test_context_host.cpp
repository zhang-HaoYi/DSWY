// ==============================================================================
// test_context_host.cpp —— RHI 上下文宿主层功能测试（游戏引擎基建 r2）
//
// 覆盖验收项（对照 r2 交付物 4）：
//   ① host_merge/dx12_two_logicals_share_one_device
//      激活后既有 rhi::context_factory::create 两次调用归并到同一物理设备
//      （逻辑句柄不同、ID3D12Device 同指针、动态_cast<dx12_context*> 透明）
//   ② host_refcount/dynamic_growth_and_destruction_order
//      引用计数动态增减（中途退出/再加入）与乱序析构安全（未 shutdown 直接
//      析构走宿主防御路径）
//   ③ host_submit/multithreaded_concurrent_submit_stress
//      激活态下双逻辑上下文并存 + 4 线程并发提交压测与逻辑隔离（提交通道 =
//      gl_submitter 软通道，不绑定上下文；经宿主硬件队列通道的变体见⑨）
//   ④ host_rollback/inactive_matches_legacy_and_runtime_switch
//      未激活 = 旧行为（非宿主对象）；激活后创建即宿主对象；运行时
//      deactivate 回滚（已创建者不受影响）；环境变量强制回滚拒绝激活
//   ⑤ host_gl_thread/exclusivity_violation_detected
//      GL 单上下文线程独占：他线程抢占被拒 + 违规计数；显式交接（释放声明 +
//      解绑）后他线程可绑定；无声明释放走失败分支
//   ⑥ host_merge/gl_two_logicals_share_group_objects
//      激活后两次 create(opengl) 归并到同一 share group（物理 id 相同），
//      逻辑上下文 2 上下得同一纹理对象（glIsTexture 实证共享）
//   ⑦ host_slot/concurrent_provider_toggle_and_create_safe（P1-① 槽竞态回归）
//      多线程并发 set/清空提供器 × 并发 context_factory::create：无崩溃且
//      每个产物行为可判定（后端类型一致、宿主判别与归并记账自洽、收尾归零）
//   ⑧ host_merge/dx12_second_logical_swapchain_via_factory_backfill（P2-⑤）
//      宿主激活下第二逻辑上下文（initialize_with_device 加入共享设备、无 DXGI
//      工厂）建交换链真跑：create_swap_chain 必经 r2「按需补齐工厂」防御分支，
//      双隐藏窗口双交换链走通（触达方式见用例注释）
//   ⑨ host_submit/hosted_dx12_hw_channel_multithreaded_batch_stress（P2-⑥）
//      经宿主提供的提交通道压测：通道 = 宿主两条 DX12 逻辑上下文自建三硬件
//      队列（dx12_submitter 直绑宿主上下文），4 线程 × 200 批 = 800 批——
//      与 ③ 的 gl_submitter 软通道（不绑定上下文）路径互补，路径见各用例注释
//
// 口径（与 tests/rhi 探针一致）：
//   · 环境不可用（无 D3D12 设备 / 无 GL ICD）⇒ 用例提前清理返回记「真空跑」，
//     main 末尾打印自描述汇总行（N>0 ⇒ 相应 PASSED 不计覆盖）。
//   · 每条用例自带 activate/deactivate 生命周期，结束态恒为：宿主未激活、
//     物理池排空、逻辑计数归零（用例间互不串扰）。
// ==============================================================================

#include <engine/core/context_host.h>

#include <rhi/command_queue.h>
#include <rhi/context.h>
#include <rhi/resources.h>

#include <debug/test.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#if defined(MYLIB_RHI_HAS_DX12)
#include <rhi/directx12/dx12_context.h>
#include <rhi/directx12/dx12_command_queue.h>   // dx12_submitter：宿主通道压测（用例⑨）
#endif

#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
// 顺序约束：GLEW 先于其它 GL 头（同 tests/rhi 探针）
#include "rhi/opengl/glew_init.h"
#include "rhi/opengl/gl_device.h"    // gl_context / gl_device / texture 实现
#endif

#include <stdlib.h>   // _putenv_s（_WIN32）/ setenv·unsetenv（POSIX）——环境变量回滚用例

namespace {

using engine::core::contextHost;

constexpr int k_case_total = 9;
int g_vacuous_case_count = 0;

void vacuous(const char* name, const std::string& why) {
    ++g_vacuous_case_count;
    std::cout << "[host] " << name << " 未执行（真空跑）：" << why << std::endl;
}

// 优先可用后端（DX12 → OpenGL）；未注册任何后端返回 none
rhi::backend_type pick_registered_backend() {
    const auto types = rhi::backend_registry::instance().get_registered_types();
#if defined(MYLIB_RHI_HAS_DX12)
    for (auto t : types) {
        if (t == rhi::backend_type::directx12) return t;
    }
#endif
    for (auto t : types) {
        if (t == rhi::backend_type::opengl) return t;
    }
    return rhi::backend_type::none;
}

#if defined(MYLIB_RHI_HAS_DX12)
// 隐藏顶层窗口（不 ShowWindow；交换链不要求可见窗口，同 spike DX12-② 先例）
HWND make_hidden_hwnd() {
    static const wchar_t* k_cls = L"mylib_test_context_host_wnd";
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = k_cls;
    RegisterClassW(&wc);   // 已注册返回 0 且 GetLastError()==ALREADY_EXISTS，可忽略
    return CreateWindowExW(0, k_cls, L"", WS_OVERLAPPED, 0, 0, 64, 64,
                           nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
}
#endif

} // namespace

// ==============================================================================
// ① 激活后双 DX12 逻辑上下文归并到同一物理设备（逻辑句柄不同）
// ==============================================================================
DEBUG_TEST(host_merge, dx12_two_logicals_share_one_device) {
#if defined(MYLIB_RHI_HAS_DX12)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    // 既有创建路径（调用方零改动）；宿主激活 ⇒ 返回宿主逻辑上下文
    auto c1 = rhi::context_factory::create(rhi::backend_type::directx12);
    auto c2 = rhi::context_factory::create(rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(c1 != nullptr && c2 != nullptr);
    if (!c1 || !c2) {
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_TRUE(c1.get() != c2.get());                    // 逻辑句柄不同
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c1.get()));        // 对象级判别（免 GPU）
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c2.get()));

    const bool ok1 = c1->initialize();
    const bool ok2 = c2->initialize();
    if (!ok1 || !ok2) {
        vacuous("host_merge/dx12", "DX12 上下文初始化失败（无可用 D3D12 设备）");
        if (ok1) c1->shutdown();
        if (ok2) c2->shutdown();
        contextHost::deactivate();
        return;
    }

    // 透明性：外部调用者的 dynamic_cast 依旧成立（宿主类 IS-A dx12_context）
    auto* d1 = dynamic_cast<rhi::directx12::dx12_context*>(c1.get());
    auto* d2 = dynamic_cast<rhi::directx12::dx12_context*>(c2.get());
    DEBUG_EXPECT_TRUE(d1 != nullptr && d2 != nullptr);
    if (!d1 || !d2) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }

    // 物理共享：同一 ID3D12Device（单 device 归并的载重判据）
    DEBUG_EXPECT_TRUE(d1->get_dx12_device() != nullptr);
    DEBUG_EXPECT_TRUE(d1->get_dx12_device() == d2->get_dx12_device());
    // 归并记账：同物理条目、引用计数 2、池内仅一条
    DEBUG_EXPECT_EQ(contextHost::physical_id_of(c1.get()),
                    contextHost::physical_id_of(c2.get()));
    DEBUG_EXPECT_NE(contextHost::physical_id_of(c1.get()), uint64_t{0});
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{2});
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{1});
    // 逻辑隔离：各自独立的硬件命令队列（提交通道与同步边界不共享）
    DEBUG_EXPECT_TRUE(d1->get_command_queue() != d2->get_command_queue());
    DEBUG_EXPECT_TRUE(d1->get_command_queue() != nullptr);
    // 每逻辑上下文仍可独立取得设备包装（资源创建入口不受归并影响）
    auto dev1 = c1->get_device();
    DEBUG_EXPECT_TRUE(dev1 != nullptr);

    // 引用计数归还：c2 退出后 c1 仍有效、物理条目留存
    dev1.reset();
    c2->shutdown();
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{1});
    DEBUG_EXPECT_TRUE(c1->is_valid());
    c1->shutdown();
    DEBUG_EXPECT_FALSE(c1->is_valid());
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});

    contextHost::deactivate();
#else
    vacuous("host_merge/dx12", "DX12 后端未构建（非 Windows）");
#endif
}

// ==============================================================================
// ② 引用计数动态增减 + 乱序析构安全
// ==============================================================================
DEBUG_TEST(host_refcount, dynamic_growth_and_destruction_order) {
#if defined(MYLIB_RHI_HAS_DX12)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    auto c1 = rhi::context_factory::create(rhi::backend_type::directx12);
    auto c2 = rhi::context_factory::create(rhi::backend_type::directx12);
    auto c3 = rhi::context_factory::create(rhi::backend_type::directx12);
    bool i1 = c1 && c1->initialize();
    bool i2 = c2 && c2->initialize();
    bool i3 = c3 && c3->initialize();
    if (!i1 || !i2 || !i3) {
        vacuous("host_refcount", "DX12 上下文初始化失败（无可用 D3D12 设备）");
        if (i1) c1->shutdown();
        if (i2) c2->shutdown();
        if (i3) c3->shutdown();
        contextHost::deactivate();
        return;
    }
    const uint64_t shared_id = contextHost::physical_id_of(c1.get());
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{3});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{3});
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{1});

    // 中间退出：引用计数减一，其余逻辑上下文不受影响
    c2->shutdown();
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{2});
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c3.get()), size_t{2});
    DEBUG_EXPECT_TRUE(c1->is_valid() && c3->is_valid());

    // 动态增长：新逻辑上下文加入同一条目
    auto c4 = rhi::context_factory::create(rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(c4 && c4->initialize());
    if (!c4 || !c4->is_valid()) {
        if (c1) c1->shutdown();
        if (c3) c3->shutdown();
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_EQ(contextHost::physical_id_of(c4.get()), shared_id);   // 归并到原条目
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c4.get()), size_t{3});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{3});

    // 乱序析构（未显式 shutdown）：宿主析构防御路径归还引用，不产生悬空
    c1.reset();
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c4.get()), size_t{2});
    DEBUG_EXPECT_TRUE(c3->is_valid() && c4->is_valid());
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{1});

    // 尽头：全部归还 ⇒ 池空、逻辑计数归零
    c4->shutdown();
    c3->shutdown();
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});

    contextHost::deactivate();
#else
    vacuous("host_refcount", "DX12 后端未构建（非 Windows）");
#endif
}

// ==============================================================================
// ③ 多线程并发提交压测（路径：gl_submitter 软通道——rhi::command_queue 默认
//    构造、不绑定任何上下文的后端无关通道；宿主激活态下双逻辑上下文并存，
//    上下文侧归并记账在本用例断言，通道侧压测独立执行。
//    经宿主提供的 DX12 硬件队列通道（dx12_submitter 直绑宿主逻辑上下文）的
//    压测见用例⑨ host_submit/hosted_dx12_hw_channel_multithreaded_batch_stress）
// ==============================================================================
DEBUG_TEST(host_submit, multithreaded_concurrent_submit_stress) {
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    // —— 上下文部分：尽力建两个宿主逻辑上下文（GPU 不可用则该部分记真空，
    //    队列压测仍完整执行）——
    std::unique_ptr<rhi::context> c1;
    std::unique_ptr<rhi::context> c2;
    bool ctx_ready = false;
    const rhi::backend_type bt = pick_registered_backend();
    if (bt != rhi::backend_type::none) {
        c1 = rhi::context_factory::create(bt);
        c2 = rhi::context_factory::create(bt);
        if (c1 && c2) {
            ctx_ready = c1->initialize() && c2->initialize();
        }
        if (!ctx_ready) {
            vacuous("host_submit(上下文部分)", "首选后端上下文初始化失败，"
                                               "本用例仅执行队列压测部分");
            if (c1) c1->shutdown();
            if (c2) c2->shutdown();
            c1.reset();
            c2.reset();
        }
    } else {
        vacuous("host_submit(上下文部分)", "无已注册后端，仅执行队列压测部分");
    }
    if (ctx_ready) {
        DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{2});
        DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{1});   // 双逻辑一物理
    }

    // —— 队列压测（gl_submitter 软通道路径）：4 线程 × 200 批 = 800 批，交替
    //    写入两条 gl_submitter 软通道（command_queue 默认构造，不绑定上下文；
    //    宿主硬件队列通道变体见用例⑨）——
    // 容量口径：gl_submitter 默认 max_pending=64，满载即按既有语义丢弃
    // （submit 返回 false）——压测目标是并发提交的线程安全与通道隔离，
    // 不是容量上限，故按 4×200/2 的满载需求显式放大容量。
    constexpr int k_threads = 4;
    constexpr int k_per_thread = 200;
    rhi::command_queue q1(1024);   // gl_submitter 软通道 1（不绑定上下文；线程安全）
    rhi::command_queue q2(1024);   // gl_submitter 软通道 2（互相隔离的计数与队列）
    std::atomic<int> submitted{0};

    std::vector<std::thread> workers;
    workers.reserve(k_threads);
    for (int t = 0; t < k_threads; ++t) {
        workers.emplace_back([t, &q1, &q2, &submitted] {
            for (int i = 0; i < k_per_thread; ++i) {
                rhi::command_recorder rec;
                rec.begin();
                rec.record_dispatch(1, 1, 1);
                rec.end();
                rhi::command_queue& target = ((t + i) % 2 == 0) ? q1 : q2;
                if (target.submit_recorder(rec, "mt_batch")) {
                    submitted.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    const auto s1 = q1.get_statistics();
    const auto s2 = q2.get_statistics();
    const int expect_total = k_threads * k_per_thread;
    DEBUG_EXPECT_EQ(submitted.load(), expect_total);
    DEBUG_EXPECT_EQ(static_cast<int>(s1.total_submitted + s2.total_submitted), expect_total);
    // 逻辑隔离：两条通道各自持有自己的批次（计数互不污染、均非空）
    DEBUG_EXPECT_GT(s1.total_submitted, uint64_t{0});
    DEBUG_EXPECT_GT(s2.total_submitted, uint64_t{0});

    // 消费：各自通道清空各自的待处理批次（互不串扰）
    uint64_t drained1 = 0;
    while (q1.try_dequeue()) ++drained1;
    uint64_t drained2 = 0;
    while (q2.try_dequeue()) ++drained2;
    DEBUG_EXPECT_EQ(drained1, s1.total_submitted);
    DEBUG_EXPECT_EQ(drained2, s2.total_submitted);
    DEBUG_EXPECT_EQ(q1.get_pending_count(), size_t{0});
    DEBUG_EXPECT_EQ(q2.get_pending_count(), size_t{0});

    // 宿主清理（上下文就绪时验证压测期间归并态稳定）
    if (ctx_ready) {
        c2->shutdown();
        DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{1});
        c1->shutdown();
        DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
        DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});
    }
    contextHost::deactivate();
}

// ==============================================================================
// ④ 未激活 = 旧行为；激活透明接入；运行时回滚与环境变量强制回滚
// ==============================================================================
DEBUG_TEST(host_rollback, inactive_matches_legacy_and_runtime_switch) {
    // 防御性去激活（幂等）⇒ 断言默认关闭态
    DEBUG_EXPECT_TRUE(contextHost::deactivate().ok());
    DEBUG_EXPECT_FALSE(contextHost::is_active());

    const rhi::backend_type bt = pick_registered_backend();
    if (bt == rhi::backend_type::none) {
        vacuous("host_rollback", "无已注册后端，无法创建上下文");
        return;
    }

    // —— 未激活：旧路径对象（非宿主）+ 创建/初始化/关闭冒烟与现状一致 ——
    auto legacy = rhi::context_factory::create(bt);
    DEBUG_EXPECT_TRUE(legacy != nullptr);
    if (!legacy) return;
    DEBUG_EXPECT_FALSE(contextHost::is_hosted(legacy.get()));
    DEBUG_EXPECT_EQ(contextHost::physical_id_of(legacy.get()), uint64_t{0});
    if (legacy->initialize()) {
        DEBUG_EXPECT_TRUE(legacy->is_valid());
        legacy->shutdown();
        DEBUG_EXPECT_FALSE(legacy->is_valid());
    } else {
        vacuous("host_rollback(GPU 冒烟)", "首选后端初始化失败（无可用 GPU 设备）");
    }
    legacy.reset();

    // —— 激活：此后创建即宿主对象（既有调用路径零改动获得归并红利）——
    DEBUG_EXPECT_TRUE(contextHost::activate().ok());
    DEBUG_EXPECT_TRUE(contextHost::is_active());
    auto hosted1 = rhi::context_factory::create(bt);
    DEBUG_EXPECT_TRUE(hosted1 != nullptr);
    if (!hosted1) {
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(hosted1.get()));

    // —— 运行时回滚：deactivate 后新创建回旧对象；已创建宿主对象不受影响 ——
    DEBUG_EXPECT_TRUE(contextHost::deactivate().ok());
    DEBUG_EXPECT_FALSE(contextHost::is_active());
    auto legacy2 = rhi::context_factory::create(bt);
    DEBUG_EXPECT_TRUE(legacy2 != nullptr);
    if (legacy2) DEBUG_EXPECT_FALSE(contextHost::is_hosted(legacy2.get()));
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(hosted1.get()));
    hosted1.reset();
    if (legacy2) legacy2.reset();

    // —— 环境变量强制回滚（部署级开关，无需改代码；_WIN32/POSIX 同一断言路径）——
#ifdef _WIN32
    _putenv_s("MYLIB_RHI_CONTEXT_HOST", "0");
#else
    ::setenv("MYLIB_RHI_CONTEXT_HOST", "0", 1);
#endif
    auto blocked = contextHost::activate();
    DEBUG_EXPECT_FALSE(blocked.ok());          // 拒绝激活并给出原因
    DEBUG_EXPECT_FALSE(contextHost::is_active());
    DEBUG_EXPECT_FALSE(blocked.message().empty());
#ifdef _WIN32
    _putenv_s("MYLIB_RHI_CONTEXT_HOST", "");   // 空值 = 移除变量
#else
    ::unsetenv("MYLIB_RHI_CONTEXT_HOST");      // 移除变量
#endif
    auto reactivated = contextHost::activate();
    DEBUG_EXPECT_TRUE(reactivated.ok());
    DEBUG_EXPECT_TRUE(contextHost::is_active());
    DEBUG_EXPECT_TRUE(contextHost::deactivate().ok());
}

// ==============================================================================
// ⑤ GL 线程独占：抢占被拒 + 违规计数；显式交接后他线程可绑定
// ==============================================================================
DEBUG_TEST(host_gl_thread, exclusivity_violation_detected) {
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    auto c = rhi::context_factory::create(rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(c != nullptr);
    if (!c) {
        contextHost::deactivate();
        return;
    }
    // 初始化线程（主线程）即为声明持有者
    if (!c->initialize()) {
        vacuous("host_gl_thread", "GL 上下文初始化失败（GLFW/GL ICD 不可用）");
        contextHost::deactivate();
        return;
    }
    // 透明性：非虚 done_current 经 dynamic_cast 照常可用（外部调用者零改动）
    auto* g = dynamic_cast<rhi::opengl::gl_context*>(c.get());
    DEBUG_EXPECT_TRUE(g != nullptr);
    if (!g) {
        c->shutdown();
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_TRUE(contextHost::is_thread_owner(c.get()));
    const uint64_t violations_before = contextHost::gl_thread_violation_count();

    // 他线程抢占：登记面直接拒绝（不窃取、不实际绑定）+ 违规计数 +1
    std::atomic<bool> steal_ok{true};
    std::atomic<bool> steal_owner{true};
    std::thread thief([&] {
        steal_ok = c->make_current_on_thread();
        steal_owner = contextHost::is_thread_owner(c.get());
    });
    thief.join();
    DEBUG_EXPECT_FALSE(steal_ok.load());
    DEBUG_EXPECT_FALSE(steal_owner.load());
    DEBUG_EXPECT_EQ(contextHost::gl_thread_violation_count(), violations_before + 1);
    // 主线程持有未受影响
    DEBUG_EXPECT_TRUE(contextHost::is_thread_owner(c.get()));

    // 显式交接：持有线程释放声明 + 解绑 → 他线程方可绑定
    DEBUG_EXPECT_TRUE(contextHost::release_gl_claim(c.get()).ok());
    DEBUG_EXPECT_FALSE(contextHost::is_thread_owner(c.get()));
    g->done_current();   // 既有 gl_context 解绑（附件路径），驱动面同步交出

    std::atomic<bool> handoff_ok{false};
    std::atomic<bool> handoff_owner{false};
    std::thread worker([&] {
        handoff_ok = c->make_current_on_thread();
        handoff_owner = contextHost::is_thread_owner(c.get());
        if (handoff_ok) {
            contextHost::release_gl_claim(c.get()).ok();   // 用完归还（本线程持有 ⇒ 成功）
            g->done_current();
        }
    });
    worker.join();
    DEBUG_EXPECT_TRUE(handoff_ok.load());
    DEBUG_EXPECT_TRUE(handoff_owner.load());
    DEBUG_EXPECT_FALSE(contextHost::is_thread_owner(c.get()));   // 已归还

    // 错误路径：无声明可释放 ⇒ 失败返回（非静默成功）
    auto rel = contextHost::release_gl_claim(c.get());
    DEBUG_EXPECT_FALSE(rel.ok());
    DEBUG_EXPECT_FALSE(rel.message().empty());

    c->shutdown();
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    contextHost::deactivate();
#else
    vacuous("host_gl_thread", "GLFW/OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// ⑥ 激活后双 GL 逻辑上下文归并同一 share group（对象共享实证）
// ==============================================================================
DEBUG_TEST(host_merge, gl_two_logicals_share_group_objects) {
#if defined(MYLIB_RHI_HAS_OPENGL) && defined(USE_GLFW)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    auto c1 = rhi::context_factory::create(rhi::backend_type::opengl);
    auto c2 = rhi::context_factory::create(rhi::backend_type::opengl);
    DEBUG_EXPECT_TRUE(c1 != nullptr && c2 != nullptr);
    if (!c1 || !c2) {
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_TRUE(c1.get() != c2.get());
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c1.get()));
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c2.get()));

    const bool i1 = c1->initialize();
    const bool i2 = c2->initialize();
    if (!i1 || !i2) {
        vacuous("host_merge/gl", "GL 上下文初始化失败（GLFW/GL ICD 不可用，"
                                 "典型于远程/虚拟屏）");
        if (i1) c1->shutdown();
        if (i2) c2->shutdown();
        contextHost::deactivate();
        return;
    }

    // 透明性：dynamic_cast<gl_context*> 与非虚方法照常可用
    auto* g1 = dynamic_cast<rhi::opengl::gl_context*>(c1.get());
    auto* g2 = dynamic_cast<rhi::opengl::gl_context*>(c2.get());
    DEBUG_EXPECT_TRUE(g1 != nullptr && g2 != nullptr);
    if (!g1 || !g2) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }

    // 归并记账：同一 share group 物理条目、引用计数 2、池内一条
    DEBUG_EXPECT_EQ(contextHost::physical_id_of(c1.get()),
                    contextHost::physical_id_of(c2.get()));
    DEBUG_EXPECT_NE(contextHost::physical_id_of(c1.get()), uint64_t{0});
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{2});
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{1});
    // 两逻辑窗口不同（各自独立上下文成员），但同属一个 share group
    DEBUG_EXPECT_TRUE(g1->get_glfw_window() != g2->get_glfw_window());
    DEBUG_EXPECT_TRUE(g1->get_glfw_window() != nullptr);

    // 对象共享实证：逻辑 1 创建纹理 → 逻辑 2 上下文可见
    DEBUG_EXPECT_TRUE(c1->make_current_on_thread());    // 主线程已持有（初始化时登记）
    auto dev1 = c1->get_device();
    DEBUG_EXPECT_TRUE(dev1 != nullptr);
    if (!dev1) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }
    auto tex = dev1->create_texture(
        rhi::texture_type::texture_2d, rhi::texture_format::r8g8b8a8_unorm,
        rhi::extents3d{8, 8, 1}, 1, 1,
        rhi::texture_usage::sampled | rhi::texture_usage::transfer_dst);
    DEBUG_EXPECT_TRUE(tex != nullptr);
    if (!tex) {
        dev1.reset();
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }
    const auto tex_id = static_cast<GLuint>(
        reinterpret_cast<uintptr_t>(tex->get_native_handle()));
    DEBUG_EXPECT_TRUE(tex_id != 0);

    DEBUG_EXPECT_TRUE(c2->make_current_on_thread());    // 切到逻辑 2（另一窗口，同线程）
    const GLboolean seen = glIsTexture(tex_id);
    std::cout << "[host] host_merge/gl 实测：share group 内 glIsTexture="
              << static_cast<int>(seen) << "（期望 1 = 物理共享实证）" << std::endl;
    DEBUG_EXPECT_TRUE(seen == GL_TRUE);

    // 清理顺序：设备/纹理先于上下文销毁（纹理销毁须有组内 current 上下文）
    tex.reset();
    dev1.reset();
    c2->shutdown();
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{1});
    DEBUG_EXPECT_TRUE(c1->is_valid());
    c1->shutdown();
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});

    contextHost::deactivate();
#else
    vacuous("host_merge/gl", "GLFW/OpenGL 未构建进本工程（编译期跳过）");
#endif
}

// ==============================================================================
// ⑦ 槽竞态回归（P1-①）：并发 set/清空提供器 × 并发 context_factory::create
//    写侧（主线程）循环 contextHost::activate()/deactivate() 原子换槽；
//    读侧（4 线程）循环 context_factory::create + 销毁（不 initialize——
//    纯槽竞态面，GPU 不参与）。断言：无崩溃（用例跑完）+ 每个产物行为可判定
//    （非空、后端类型一致、宿主判别与归并记账自洽）+ 收尾状态归零。
// ==============================================================================
DEBUG_TEST(host_slot, concurrent_provider_toggle_and_create_safe) {
    const rhi::backend_type bt = pick_registered_backend();
    if (bt == rhi::backend_type::none) {
        vacuous("host_slot", "无已注册后端，无法执行并发创建压测");
        return;
    }
    // 预热：主线程先建后销毁一次（backend_registry 首用注册完成后并发创建
    // 不再触碰首用兜底路径，create 不会因「后端未注册」抛出）
    {
        auto warm = rhi::context_factory::create(bt);
        DEBUG_EXPECT_TRUE(warm != nullptr);
        if (!warm) return;
        warm.reset();
    }

    std::atomic<bool> toggling{true};
    std::atomic<long> created{0};
    std::atomic<long> hosted_seen{0};
    std::atomic<long> violations{0};

    // 读侧：4 线程 do-while 循环 create/销毁（每线程至少一次，保证压测真跑）
    std::vector<std::thread> creators;
    creators.reserve(4);
    for (int t = 0; t < 4; ++t) {
        creators.emplace_back([&] {
            do {
                auto c = rhi::context_factory::create(bt);
                if (!c) { violations.fetch_add(1); continue; }
                created.fetch_add(1);
                if (c->get_backend_type() != bt) violations.fetch_add(1);
                if (contextHost::is_hosted(c.get())) hosted_seen.fetch_add(1);
                // 判别/记账自洽：不 initialize ⇒ 无物理条目、无引用计数，
                // 宿主对象与旧路径对象（取决于槽快照时刻）都必须满足
                if (contextHost::physical_id_of(c.get()) != 0) violations.fetch_add(1);
                if (contextHost::ref_count_of(c.get()) != 0) violations.fetch_add(1);
                c.reset();
                // 限速：dx12_context 构造打印逐对象输出，全速自旋会灌爆日志
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            } while (toggling.load(std::memory_order_relaxed));
        });
    }

    // 写侧：主线程循环 activate/deactivate 换槽（与读侧全程并发，P1-①）
    constexpr int k_toggles = 30;
    for (int i = 0; i < k_toggles; ++i) {
        (void)contextHost::activate();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        (void)contextHost::deactivate();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    toggling.store(false, std::memory_order_relaxed);
    for (auto& th : creators) th.join();

    DEBUG_EXPECT_EQ(violations.load(), 0L);   // 无崩溃且每个产物行为可判定
    DEBUG_EXPECT_GT(created.load(), 0L);      // 并发创建确实发生
    std::cout << "[host] ⑦ 实测：created=" << created.load()
              << " hosted=" << hosted_seen.load()
              << " legacy=" << (created.load() - hosted_seen.load())
              << "（两态并存即换槽竞争被真实覆盖；判据=violations=0）" << std::endl;

    DEBUG_EXPECT_TRUE(contextHost::deactivate().ok());
    DEBUG_EXPECT_FALSE(contextHost::is_active());
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    // P1-② 查询面冒烟（共存计数可链接、类型可断言）
    DEBUG_EXPECT_GE(contextHost::coexist_warning_count(), uint64_t{0});
}

// ==============================================================================
// ⑧ P2-⑤：宿主激活下第二逻辑上下文 attach/建交换链真跑（DX12 防御分支无回归）
//    对象面：c2 经 initialize_with_device 加入共享设备（该路径只建三队列 +
//    fence，不建 DXGI 工厂 ⇒ dx12_context::m_factory 恒空）；rhi 侧没有
//    attach_to_window 的 DX12 覆写（基类默认返回 false），建交换链的真实
//    入口 = initialize_with_window → create_swap_chain。
//    触达方式：d2 的 create_swap_chain 必经 r2 防御分支「if (!m_factory)
//    按需补齐工厂」（dx12_context.h 本轮新增块）——分支条件「m_factory 为空」
//    由 initialize_with_device 路径恒满足，无需插桩即可确定触达；
//    断言 = 双隐藏窗口 initialize_with_window 双双走通、双交换链非空
//    （对齐 spike DX12-② 单 device 双交换链先例）。
// ==============================================================================
DEBUG_TEST(host_merge, dx12_second_logical_swapchain_via_factory_backfill) {
#if defined(MYLIB_RHI_HAS_DX12)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    auto c1 = rhi::context_factory::create(rhi::backend_type::directx12);
    auto c2 = rhi::context_factory::create(rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(c1 != nullptr && c2 != nullptr);
    if (!c1 || !c2) {
        contextHost::deactivate();
        return;
    }

    const bool i1 = c1->initialize();
    const bool i2 = c2->initialize();
    if (!i1 || !i2) {
        vacuous("host_merge/dx12_swapchain", "DX12 上下文初始化失败（无可用 D3D12 设备）");
        if (i1) c1->shutdown();
        if (i2) c2->shutdown();
        contextHost::deactivate();
        return;
    }

    auto* d1 = dynamic_cast<rhi::directx12::dx12_context*>(c1.get());
    auto* d2 = dynamic_cast<rhi::directx12::dx12_context*>(c2.get());
    DEBUG_EXPECT_TRUE(d1 != nullptr && d2 != nullptr);
    if (!d1 || !d2) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c1.get()));
    DEBUG_EXPECT_TRUE(contextHost::is_hosted(c2.get()));
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{2});

    // 双隐藏窗口（spike DX12-② 先例：交换链不要求可见窗口）
    HWND h1 = make_hidden_hwnd();
    HWND h2 = make_hidden_hwnd();
    DEBUG_EXPECT_TRUE(h1 != nullptr && h2 != nullptr);
    if (!h1 || !h2) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        if (h1) DestroyWindow(h1);
        if (h2) DestroyWindow(h2);
        return;
    }

    // 第二逻辑上下文（无 DXGI 工厂）建交换链 ⇒ create_swap_chain 防御分支真跑
    const bool w1 = d1->initialize_with_window(h1, 64, 64);
    const bool w2 = d2->initialize_with_window(h2, 64, 64);
    std::cout << "[host] ⑧ 实测：initialize_with_window d1=" << w1
              << " d2=" << w2
              << "（d2 的 m_factory 恒空 ⇒ 必经 if(!m_factory) 防御分支补工厂）"
              << std::endl;
    DEBUG_EXPECT_TRUE(w1);
    DEBUG_EXPECT_TRUE(w2);
    DEBUG_EXPECT_TRUE(d1->get_swap_chain() != nullptr);
    DEBUG_EXPECT_TRUE(d2->get_swap_chain() != nullptr);
    // 建链不改变归并与逻辑隔离：同一物理设备、各自独立 DIRECT 队列
    DEBUG_EXPECT_TRUE(d1->get_dx12_device() == d2->get_dx12_device());
    DEBUG_EXPECT_TRUE(d1->get_command_queue() != d2->get_command_queue());

    // 清理：交换链随逻辑上下文 shutdown 释放，其后销毁窗口
    c2->shutdown();
    c1->shutdown();
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});
    contextHost::deactivate();
    DestroyWindow(h1);
    DestroyWindow(h2);
#else
    vacuous("host_merge/dx12_swapchain", "DX12 后端未构建（非 Windows）");
#endif
}

// ==============================================================================
// ⑨ P2-⑥：经宿主提供的提交通道压测（变体；路径与③互补）
//    通道路径：rhi::command_queue(std::make_unique<dx12_submitter>(宿主逻辑
//    上下文))——dx12_submitter 直绑 hostedDx12Context 自建的 DIRECT/COMPUTE/
//    COPY 三硬件队列（每逻辑上下文一条），不同于③的 gl_submitter 软通道。
//    名实判据：① submitter->direct_queue() == 宿主上下文 get_command_queue()
//    ② submit_recorder 接受并真翻译（C13 契约翻转）——断言压测确实
//    经由宿主硬件通道。
// ==============================================================================
DEBUG_TEST(host_submit, hosted_dx12_hw_channel_multithreaded_batch_stress) {
#if defined(MYLIB_RHI_HAS_DX12)
    auto act = contextHost::activate();
    DEBUG_EXPECT_TRUE(act.ok());
    if (!act.ok()) return;

    auto c1 = rhi::context_factory::create(rhi::backend_type::directx12);
    auto c2 = rhi::context_factory::create(rhi::backend_type::directx12);
    DEBUG_EXPECT_TRUE(c1 != nullptr && c2 != nullptr);
    if (!c1 || !c2) {
        contextHost::deactivate();
        return;
    }

    const bool i1 = c1->initialize();
    const bool i2 = c2->initialize();
    if (!i1 || !i2) {
        vacuous("host_submit(hosted_dx12_hw_channel)",
                "DX12 上下文初始化失败（无可用 D3D12 设备）");
        if (i1) c1->shutdown();
        if (i2) c2->shutdown();
        contextHost::deactivate();
        return;
    }

    auto* d1 = dynamic_cast<rhi::directx12::dx12_context*>(c1.get());
    auto* d2 = dynamic_cast<rhi::directx12::dx12_context*>(c2.get());
    DEBUG_EXPECT_TRUE(d1 != nullptr && d2 != nullptr);
    if (!d1 || !d2) {
        c1->shutdown();
        c2->shutdown();
        contextHost::deactivate();
        return;
    }

    // 通道 = 宿主逻辑上下文的三硬件队列（dx12_submitter 构造时绑定上下文）
    // T1：在飞容量取 1024 ≥压测总批数，保证 800 批全部真实成功（不靠放宽计数）
    rhi::command_queue q1(std::make_unique<rhi::directx12::dx12_submitter>(d1, 1024));
    rhi::command_queue q2(std::make_unique<rhi::directx12::dx12_submitter>(d2, 1024));

    // 名实判据①：通道底层 = 各自宿主上下文的 DIRECT 硬件队列（且互不相同）
    auto* s1 = dynamic_cast<rhi::directx12::dx12_submitter*>(q1.get_submitter());
    auto* s2 = dynamic_cast<rhi::directx12::dx12_submitter*>(q2.get_submitter());
    DEBUG_EXPECT_TRUE(s1 != nullptr && s2 != nullptr);
    if (s1 && s2) {
        DEBUG_EXPECT_TRUE(s1->direct_queue() == d1->get_command_queue());
        DEBUG_EXPECT_TRUE(s2->direct_queue() == d2->get_command_queue());
        DEBUG_EXPECT_TRUE(s1->direct_queue() != s2->direct_queue());
    }
    // 名实判据②（T1 契约变更，C13）：DX 硬通道**接受**录制器直投并真翻译 + 真提交
    // （旧桩 submit_recorder 恒 false、try_dequeue 恒空；submitter 双侧真实化后必须翻转）。
    // 批内 dispatch 未绑定计算 PSO ⇒ 按 D3D12 非法调用规则跳过发射（见 README 对照表），
    // 但批次本身已 ExecuteCommandLists + Signal 到 COMPUTE 硬件队列并登记在飞。
    {
        rhi::command_recorder probe;
        probe.begin();
        probe.record_dispatch(1, 1, 1);
        probe.end();
        DEBUG_EXPECT_TRUE(q1.submit_recorder(probe, "dx_channel_probe"));
        q1.wait_all();
        auto probe_batch = q1.try_dequeue();
        DEBUG_EXPECT_TRUE(probe_batch.has_value());   // 在飞登记可取回（旧桩恒空）
        if (probe_batch) {
            DEBUG_EXPECT_TRUE(probe_batch->label == "dx_channel_probe");
        }
    }

    // —— 压测：4 线程 × 200 批 = 800 批，交替写入两条宿主通道（DX 硬通道
    //    submit = 真翻译 + ExecuteCommandLists + Signal 并登记在飞；本用例目标是
    //    通道并发提交的线程安全与两条通道的统计隔离）——
    constexpr int k_threads = 4;
    constexpr int k_per_thread = 200;
    std::atomic<int> submitted{0};
    std::vector<std::thread> workers;
    workers.reserve(k_threads);
    for (int t = 0; t < k_threads; ++t) {
        workers.emplace_back([t, &q1, &q2, &submitted] {
            for (int i = 0; i < k_per_thread; ++i) {
                rhi::command_recorder rec;
                rec.begin();
                rec.record_dispatch(1, 1, 1);
                rec.end();
                rhi::command_batch batch{};
                batch.commands = rec.extract_commands();
                batch.label = "hosted_hw_batch";
                rhi::command_queue& target = ((t + i) % 2 == 0) ? q1 : q2;
                if (target.submit(std::move(batch))) {
                    submitted.fetch_add(1, std::memory_order_relaxed);
                }
            }
        });
    }
    for (auto& w : workers) w.join();

    const auto st1 = q1.get_statistics();
    const auto st2 = q2.get_statistics();
    const int expect_total = k_threads * k_per_thread;
    DEBUG_EXPECT_EQ(submitted.load(), expect_total);
    // T1：判据② 的探针批（q1 提交 1 批）也计入 total_submitted ⇒ 总提交 = 压测 800 + 探针 1
    constexpr int k_probe_batches = 1;
    DEBUG_EXPECT_EQ(static_cast<int>(st1.total_submitted + st2.total_submitted),
                    expect_total + k_probe_batches);
    DEBUG_EXPECT_GT(st1.total_submitted, uint64_t{0});   // 双通道各自非空
    DEBUG_EXPECT_GT(st2.total_submitted, uint64_t{0});
    // T1 在飞登记口径：DX 硬通道无「取回再执行」语义，submit 即上 GPU；未归档前
    // pending + 已出队 == 已提交（判据② 已出队 1 批）。旧桩断言 pending==0 已作废。
    DEBUG_EXPECT_EQ(static_cast<uint64_t>(st1.pending_count) + st1.total_executed,
                    st1.total_submitted);
    DEBUG_EXPECT_EQ(static_cast<uint64_t>(st2.pending_count) + st2.total_executed,
                    st2.total_submitted);

    // 经宿主通道收尾：wait_all → 自持 fence 全值完成（GPU 侧消化全部已提交批次）
    q1.wait_all();
    q2.wait_all();

    // T1：排空后 pending 必须归零（wait_dequeue 归档语义保留），且每批都被归档
    while (auto b1 = q1.wait_dequeue()) { (void)b1; }
    while (auto b2 = q2.wait_dequeue()) { (void)b2; }
    DEBUG_EXPECT_EQ(q1.get_pending_count(), size_t{0});
    DEBUG_EXPECT_EQ(q2.get_pending_count(), size_t{0});
    const auto st1_done = q1.get_statistics();
    const auto st2_done = q2.get_statistics();
    DEBUG_EXPECT_EQ(st1_done.total_executed, st1_done.total_submitted);
    DEBUG_EXPECT_EQ(st2_done.total_executed, st2_done.total_submitted);

    c2->shutdown();
    DEBUG_EXPECT_EQ(contextHost::ref_count_of(c1.get()), size_t{1});
    c1->shutdown();
    DEBUG_EXPECT_EQ(contextHost::physical_count(), size_t{0});
    DEBUG_EXPECT_EQ(contextHost::logical_count(), size_t{0});
    contextHost::deactivate();
#else
    vacuous("host_submit(hosted_dx12_hw_channel)", "DX12 后端未构建（非 Windows）");
#endif
}

// ==============================================================================
// 入口（真空跑自描述汇总，口径同 tests/rhi 探针）
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[host] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机环境不可用，上述 PASSED 不计覆盖；N=0 ⇒ 用例真跑）"
              << std::endl;
    return rc;
}
