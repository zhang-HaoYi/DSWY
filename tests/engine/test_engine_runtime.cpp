// ==============================================================================
// test_engine_runtime.cpp —— r4 runtime 接线测试（引擎子系统注册表 + 主循环）
//
// 覆盖验收项（对照 r4 已批准范围）：
//   ① engine_registry / register_engine_types_idempotent
//      register_engine_types() 幂等重入（names 逐名无新增无丢失）+ 条目名
//      查询（has_engine_type 正/反例）；【P2-5①】重入前强占条目为「计数
//      creator」（overwrite=true 模拟他人同名注册），重入登记后 create 仍
//      调到被强占的 creator ⇒ 用计数钉死 already_exists 路径「不覆盖」
//      （names 判等区分不了覆盖/保留，计数才能），复原条目后交还后续用例
//   ② engine_registry / entries_create_and_names
//      names() 含全部已登记引擎条目；create_typed<contextHostSubsystem>
//      真实创建且初始未激活
//   ③ engine_registry / host_entry_activate_and_query
//      宿主条目语义可判定：activate → is_active/逻辑/物理计数 → 幂等再激活
//      → deactivate 回落（环境变量强制回滚时按真空跑口径跳过）；
//      【P2-4】观测/判别面委托断言（is_hosted/physical_id_of/ref_count_of/
//      is_thread_owner/release_gl_claim 的空指针口径与静态门面逐字一致）
//   ④ engine_registry / render_entry_initial_state
//      渲染管线条目 create_typed<uiCanvasBridge> → is_created()==false 初始态
//      + stats 归零 + shutdown 幂等空操作（无 SDL2 构建编译期跳过）
//   ⑤ engine_loop / parallel_update_tasks_complete
//      N=8 个更新回调经 submit→task_token 并行执行：计数全部完成、
//      线程多样性≥2（真实并行）、帧号推进；load_async 的 task_token
//      结果逐个取回归确（0+1+4+9+16=30）
//   ⑥ engine_loop / load_async_result_retrieved
//      资源加载异步任务完成且结果取回；未 start 的循环拒绝加载
//   ⑦ engine_loop / memory_token_alloc_write_readback
//      引擎令牌分配→写入→读回一致、allocated 记账闭环、超预算拒绝；
//      load_asset_async 真实路径（工作线程填充 → 读回校验 → 归还）
//   ⑧ engine_loop / pool_lifecycle_start_states
//      线程池两态 start 不破坏既有状态：先 init(3) 再 start（请求 8 线程
//      也不重复 init、core_threads 不变）；shut_down 后 start 以 5 线程拉起
//      （新配置生效且 ≠ 态 A 旧值，消除巧合）；stop 不关池
//   ⑨ engine_loop / host_claim_exclusive_ownership
//      【P1】宿主认领归属：正常路径 start(activate_host) 从未激活态激活
//      并认领 → stop 对称去激活；「他方」先激活时 start 不认领 → stop 后
//      宿主仍 active（不动他方宿主），他方再自行去激活收尾
//
// 口径（与 r2/r3 engine 测试一致）：
//   · 环境不可用（宿主被 MYLIB_RHI_CONTEXT_HOST 强制回滚 / 无 SDL2）⇒
//     用例提前清理返回记「真空跑」，main 末尾打印自描述汇总行。
//   · 纯 CPU 路径（注册表/线程池/内存令牌）不需要 GUI/GPU，真跑不真空。
// ==============================================================================

#include <engine/core/context_host.h>
#include <engine/core/engine_loop.h>
#include <engine/core/engine_registry.h>

#ifdef MYLIB_ENGINE_HAS_UI_BRIDGE
#include <engine/core/ui_canvas_bridge.h>   // 渲染管线条目断言（PIMPL 轻头）
#endif

#include <debug/test.hpp>
#include <runtime/registry/type_registry.hpp>
#include <runtime/thread_pool.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace reg = runtime::registry;

using engine::core::contextHostSubsystem;
using engine::core::engineLoop;
using engine::core::engineLoopConfig;

constexpr int k_case_total = 9;
int g_vacuous_case_count = 0;

// 【P2-5①】强占条目的「计数 creator」调用计数（命名空间级寿命：creator 存于
// 全局 TypeRegistry，按引用捕获亦无悬空；重入登记若覆盖，计数将停在 0）
size_t g_planted_creator_calls = 0;

void vacuous(const char* name, const std::string& why) {
    ++g_vacuous_case_count;
    std::cout << "[engine_rt] " << name << " 未执行（真空跑）：" << why << std::endl;
}

bool names_contain(const std::vector<std::string>& names, const std::string& want) {
    return std::find(names.begin(), names.end(), want) != names.end();
}

} // namespace

// ==============================================================================
// ① 注册幂等 + 条目名查询
// ==============================================================================
DEBUG_TEST(engine_registry, register_engine_types_idempotent) {
    auto& tr = reg::type_registry_index();

    DEBUG_ASSERT_TRUE(engine::core::register_engine_types().ok());
    auto first = tr.names();

    // 【P2-5①】不覆盖钉死：先强占宿主条目为「计数 creator」（overwrite=true
    // 模拟他人同名注册）。重入登记若真发生覆盖，下面 create() 将调不到本
    // creator、计数停在 0 ⇒ 断言失败即抓到覆盖。names 判等只能证明「名字集
    // 合没变」，区分不了覆盖/保留，唯有 creator 计数能钉死「不覆盖」。
    // 窗口内（强占→复原）一律 EXPECT 不用 ASSERT：保证复原必执行、不把
    // 被强占的条目泄漏给后续用例。
    g_planted_creator_calls = 0;
    auto planted = tr.register_creator(
        engine::core::kContextHostEntry,
        []() -> std::shared_ptr<void> {
            ++g_planted_creator_calls;
            return std::make_shared<int>(0x5EED);
        },
        /*overwrite=*/true);
    DEBUG_EXPECT_TRUE(planted.ok());

    // 幂等重入：第二次登记为成功空操作（既有条目此刻呈「他人同名注册」形态）
    auto reentry = engine::core::register_engine_types();
    DEBUG_EXPECT_TRUE(reentry.ok());
    auto second = tr.names();

    // 钉死不覆盖：create 调到的仍是被强占的既有 creator（计数 +1 而非停 0）
    auto occupied = tr.create(engine::core::kContextHostEntry);
    DEBUG_EXPECT_TRUE(occupied.ok());
    DEBUG_EXPECT_EQ(g_planted_creator_calls, size_t{1});

    // 复原条目为 contextHostSubsystem（overwrite=true 换回正主），交还后续用例
    auto restored = tr.register_type<engine::core::contextHostSubsystem>(
        engine::core::kContextHostEntry, /*overwrite=*/true);
    DEBUG_EXPECT_TRUE(restored.ok());
    auto back = tr.create_typed<engine::core::contextHostSubsystem>(
        engine::core::kContextHostEntry);
    DEBUG_ASSERT_TRUE(back.ok());
    DEBUG_ASSERT_TRUE(back.value() != nullptr);

    // 逐名复核：无新增、无丢失
    DEBUG_EXPECT_EQ(first.size(), second.size());
    for (const auto& n : first) {
        DEBUG_EXPECT_TRUE(names_contain(second, n));
    }

    // 便捷查询：已登记条目为真，未登记名为假
    DEBUG_EXPECT_TRUE(engine::core::has_engine_type(engine::core::kContextHostEntry));
    DEBUG_EXPECT_FALSE(engine::core::has_engine_type("engine.nonexistent"));
}

// ==============================================================================
// ② names 含全部引擎条目 + 宿主条目真实创建
// ==============================================================================
DEBUG_TEST(engine_registry, entries_create_and_names) {
    DEBUG_ASSERT_TRUE(engine::core::register_engine_types().ok());
    auto& tr = reg::type_registry_index();

    auto names = tr.names();
    DEBUG_EXPECT_TRUE(names_contain(names, engine::core::kContextHostEntry));
#ifdef MYLIB_ENGINE_HAS_UI_BRIDGE
    DEBUG_EXPECT_TRUE(names_contain(names, engine::core::kUiCanvasBridgeEntry));
#endif

    // 宿主条目：create_typed 真实创建且初始未激活（本进程无人激活）
    auto host = tr.create_typed<contextHostSubsystem>(engine::core::kContextHostEntry);
    DEBUG_ASSERT_TRUE(host.ok());
    DEBUG_ASSERT_TRUE(host.value() != nullptr);
    DEBUG_EXPECT_FALSE(host.value()->is_active());
    DEBUG_EXPECT_EQ(host.value()->logical_count(), size_t{0});
    DEBUG_EXPECT_EQ(host.value()->physical_count(), size_t{0});

    // 未注册名创建失败（not_found）
    auto missing = tr.create_typed<contextHostSubsystem>("engine.nonexistent");
    DEBUG_EXPECT_FALSE(missing.ok());
    DEBUG_EXPECT_TRUE(missing.error() == mylib::error_code::not_found);
}

// ==============================================================================
// ③ 宿主条目激活/查询语义（环境变量强制回滚 ⇒ 真空跑）
// ==============================================================================
DEBUG_TEST(engine_registry, host_entry_activate_and_query) {
    DEBUG_ASSERT_TRUE(engine::core::register_engine_types().ok());
    auto host = reg::type_registry_index()
                    .create_typed<contextHostSubsystem>(engine::core::kContextHostEntry);
    DEBUG_ASSERT_TRUE(host.ok());
    DEBUG_ASSERT_TRUE(host.value() != nullptr);
    auto& sub = *host.value();

    // 【P2-4】观测/判别面全量委托：空指针口径与 contextHost 静态门面逐字一致
    // （纯查询、不依赖激活态 ⇒ 无论下文是否真空跑都可判定）
    DEBUG_EXPECT_FALSE(sub.is_hosted(nullptr));
    DEBUG_EXPECT_EQ(sub.physical_id_of(nullptr), uint64_t{0});
    DEBUG_EXPECT_EQ(sub.ref_count_of(nullptr), size_t{0});
    DEBUG_EXPECT_FALSE(sub.is_thread_owner(nullptr));
    DEBUG_EXPECT_EQ(sub.gl_thread_violation_count(),
                    engine::core::contextHost::gl_thread_violation_count());
    DEBUG_EXPECT_EQ(sub.coexist_warning_count(),
                    engine::core::contextHost::coexist_warning_count());
    auto claim_null = sub.release_gl_claim(nullptr);
    DEBUG_EXPECT_FALSE(claim_null.ok());
    // 委托判别力：错接到 activate/deactivate 会返回成功，错接其它错误码也在此暴露
    DEBUG_EXPECT_TRUE(claim_null.error() == mylib::error_code::null_pointer);

    // 激活（典型失败：MYLIB_RHI_CONTEXT_HOST 强制回滚 ⇒ 真空跑跳过）
    auto act = sub.activate();
    if (!act.ok()) {
        vacuous("宿主条目③", "宿主被环境回滚，无法验证激活语义：" + act.message());
        DEBUG_EXPECT_FALSE(sub.is_active());   // 失败语义仍可判定：未激活
        return;
    }
    DEBUG_EXPECT_TRUE(sub.is_active());
    DEBUG_EXPECT_EQ(sub.logical_count(), size_t{0});    // 本进程未创建任何上下文
    DEBUG_EXPECT_EQ(sub.physical_count(), size_t{0});   // 物理池空

    // 幂等再激活（不重复安装、不重置状态）
    DEBUG_EXPECT_TRUE(sub.activate().ok());
    DEBUG_EXPECT_TRUE(sub.is_active());

    // 去激活回落 + 幂等
    DEBUG_EXPECT_TRUE(sub.deactivate().ok());
    DEBUG_EXPECT_FALSE(sub.is_active());
    DEBUG_EXPECT_TRUE(sub.deactivate().ok());
}

// ==============================================================================
// ④ 渲染管线条目初始态（无 SDL2 构建编译期跳过 ⇒ 真空跑）
// ==============================================================================
DEBUG_TEST(engine_registry, render_entry_initial_state) {
#ifdef MYLIB_ENGINE_HAS_UI_BRIDGE
    DEBUG_ASSERT_TRUE(engine::core::register_engine_types().ok());
    auto bridge = reg::type_registry_index().create_typed<engine::core::uiCanvasBridge>(
        engine::core::kUiCanvasBridgeEntry);
    DEBUG_ASSERT_TRUE(bridge.ok());
    DEBUG_ASSERT_TRUE(bridge.value() != nullptr);

    // 初始态：链路未建立（默认构造不触窗口/GL，可真空判定）
    DEBUG_EXPECT_FALSE(bridge.value()->is_created());
    DEBUG_EXPECT_FALSE(bridge.value()->stats().created);
    DEBUG_EXPECT_EQ(bridge.value()->stats().frame_count, 0u);
    DEBUG_EXPECT_EQ(bridge.value()->stats().draw_count, 0u);

    // shutdown 对未 create 实例为幂等空操作
    bridge.value()->shutdown();
    DEBUG_EXPECT_FALSE(bridge.value()->is_created());
#else
    vacuous("渲染条目④", "SDL2 未找到，r3 桥接源未编入，条目未登记");
#endif
}

// ==============================================================================
// ⑤ 更新任务真实并行 + task_token 结果正确
// ==============================================================================
DEBUG_TEST(engine_loop, parallel_update_tasks_complete) {
    engineLoop loop;
    engineLoopConfig cfg;
    cfg.core_threads = 4;                     // 首个 start 拉起 4 核（幂等复用）
    DEBUG_ASSERT_TRUE(loop.start(cfg).ok());
    DEBUG_EXPECT_TRUE(loop.is_running());

    // N=8 个更新回调：各写独立槽位线程号（避免并发容器）+ 计数
    constexpr int kN = 8;
    std::atomic<int> done{0};
    std::vector<std::thread::id> tids(kN);
    for (int i = 0; i < kN; ++i) {
        auto r = loop.register_update([i, &done, &tids](uint64_t) {
            tids[static_cast<size_t>(i)] = std::this_thread::get_id();
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            ++done;
        });
        DEBUG_ASSERT_TRUE(r.ok());
    }
    DEBUG_EXPECT_EQ(loop.update_count(), size_t{kN});

    // 一帧收齐：全部回调完成 + 真实并行（≥2 个不同工作线程）+ 帧号推进
    DEBUG_ASSERT_TRUE(loop.update().ok());
    DEBUG_EXPECT_EQ(done.load(), kN);
    std::set<std::thread::id> unique_threads(tids.begin(), tids.end());
    DEBUG_EXPECT_GE(unique_threads.size(), size_t{2});
    DEBUG_EXPECT_EQ(loop.frame_index(), uint64_t{1});

    // task_token 结果正确：load_async 5 个值任务逐个取回（0+1+4+9+16=30）
    std::vector<runtime::task_token<int>> toks;
    for (int i = 0; i < 5; ++i) {
        auto lr = loop.load_async([i] { return i * i; });
        DEBUG_ASSERT_TRUE(lr.ok());
        toks.push_back(std::move(lr).value());
    }
    int sum = 0;
    for (auto& t : toks) {
        sum += t.get();
    }
    DEBUG_EXPECT_EQ(sum, 30);

    // 连跑 3 帧：回调继续执行、帧号累计
    auto rr = loop.run(3);
    DEBUG_ASSERT_TRUE(rr.ok());
    DEBUG_EXPECT_EQ(rr.value(), uint64_t{3});
    DEBUG_EXPECT_EQ(done.load(), kN * 4);
    DEBUG_EXPECT_EQ(loop.frame_index(), uint64_t{4});

    DEBUG_EXPECT_TRUE(loop.stop().ok());
    DEBUG_EXPECT_FALSE(loop.is_running());
    // 未 start（已 stop）再跑帧即失败
    DEBUG_EXPECT_FALSE(loop.update().ok());
}

// ==============================================================================
// ⑥ 资源加载异步任务完成且结果取回
// ==============================================================================
DEBUG_TEST(engine_loop, load_async_result_retrieved) {
    engineLoop loop;
    DEBUG_ASSERT_TRUE(loop.start().ok());

    auto r = loop.load_async([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return std::string("asset-42");
    });
    DEBUG_ASSERT_TRUE(r.ok());
    auto& tok = r.value();   // get 不消费 token 本体，仅取 future 结果
    DEBUG_EXPECT_EQ(tok.get(), std::string("asset-42"));

    // 未 start 的循环拒绝加载（not_initialized，不抛）
    engineLoop idle;
    auto rejected = idle.load_async([] { return 1; });
    DEBUG_EXPECT_FALSE(rejected.ok());
    DEBUG_EXPECT_TRUE(rejected.error() == mylib::error_code::not_initialized);

    DEBUG_EXPECT_TRUE(loop.stop().ok());
}

// ==============================================================================
// ⑦ 内存令牌分配→写入→读回一致 + 资源加载真实分配路径
// ==============================================================================
DEBUG_TEST(engine_loop, memory_token_alloc_write_readback) {
    engineLoop loop;
    engineLoopConfig cfg;
    cfg.memory_budget = 1u << 20;   // 首建时生效；已有令牌则复用（不覆盖预算）
    DEBUG_ASSERT_TRUE(loop.start(cfg).ok());

    auto* tok = loop.token();
    DEBUG_ASSERT_TRUE(tok != nullptr);
    DEBUG_EXPECT_STREQ(tok->name(), engine::core::kEngineTokenName);
    DEBUG_EXPECT_GT(tok->budget(), size_t{0});

    // 分配 → 写入 → 读回一致 + allocated 记账闭环
    const size_t before = tok->allocated();
    void* p = loop.engine_allocate(256);
    DEBUG_ASSERT_TRUE(p != nullptr);
    std::memset(p, 0x5A, 256);
    const auto* bytes = static_cast<const unsigned char*>(p);
    bool pattern_ok = true;
    for (size_t i = 0; i < 256; ++i) {
        if (bytes[i] != 0x5A) pattern_ok = false;
    }
    DEBUG_EXPECT_TRUE(pattern_ok);
    DEBUG_EXPECT_EQ(tok->allocated(), before + 256);

    // 超预算拒绝（预算 + 1 字节；MemoryToken 先判预算不触发真实分配）
    DEBUG_EXPECT_TRUE(loop.engine_allocate(tok->budget() + 1) == nullptr);

    loop.engine_deallocate(p, 256);
    DEBUG_EXPECT_EQ(tok->allocated(), before);

    // 资源加载真实路径：load_asset_async 经令牌分配 → 工作线程填充 → 读回
    auto r = loop.load_asset_async(1024, [](void* d, size_t n) {
        auto* b = static_cast<unsigned char*>(d);
        for (size_t i = 0; i < n; ++i) {
            b[i] = static_cast<unsigned char>(i & 0xFF);
        }
    });
    DEBUG_ASSERT_TRUE(r.ok());
    auto& atok = r.value();
    auto buf = atok.get();
    DEBUG_EXPECT_NE(buf.data, nullptr);
    DEBUG_EXPECT_EQ(buf.size, size_t{1024});
    DEBUG_EXPECT_EQ(tok->allocated(), before + 1024);
    if (buf.data) {
        const auto* bb = static_cast<const unsigned char*>(buf.data);
        bool fill_ok = true;
        for (size_t i = 0; i < buf.size; ++i) {
            if (bb[i] != static_cast<unsigned char>(i & 0xFF)) fill_ok = false;
        }
        DEBUG_EXPECT_TRUE(fill_ok);
        loop.engine_deallocate(buf.data, buf.size);
    }
    DEBUG_EXPECT_EQ(tok->allocated(), before);

    DEBUG_EXPECT_TRUE(loop.stop().ok());
}

// ==============================================================================
// ⑧ 线程池两态下 start 不破坏既有状态（先 init 再 start / 未 init 时拉起）
// ==============================================================================
DEBUG_TEST(engine_loop, pool_lifecycle_start_states) {
    auto& pool = runtime::thread_pool::get_instance();

    // ── 态 A：池已初始化（进程他方先拉起）⇒ start 不重复 init ──────────────
    if (!pool.is_initialized()) {
        pool.init(3, true, 6);   // 制备「已初始化」态
    }
    const size_t core_before = pool.core_threads();

    engineLoop loop_a;
    engineLoopConfig cfg_a;
    cfg_a.core_threads = 8;      // 恶意配置：若 start 重复 init 会改写或抛异常
    cfg_a.allow_expand = false;
    cfg_a.max_threads = 99;
    DEBUG_ASSERT_TRUE(loop_a.start(cfg_a).ok());
    DEBUG_EXPECT_TRUE(pool.is_initialized());
    DEBUG_EXPECT_EQ(pool.core_threads(), core_before);   // 既有线程配置未被改写

    DEBUG_EXPECT_TRUE(loop_a.stop().ok());
    DEBUG_EXPECT_TRUE(pool.is_initialized());   // stop 不擅自关池

    // ── 态 B：池未初始化 ⇒ start 能拉起 ────────────────────────────────────
    pool.shut_down();
    DEBUG_EXPECT_FALSE(pool.is_initialized());

    engineLoop loop_b;
    engineLoopConfig cfg_b;
    // 【P2-5②】用 5 线程而非 4：态 A 旧值为 4（⑤ 首拉 4 核）或 3（⑧ 自拉），
    // 断言 4 与旧值巧合、区分不了「新配置生效」与「旧值残留」；5 ≠ 任一旧值。
    cfg_b.core_threads = 5;
    DEBUG_ASSERT_TRUE(loop_b.start(cfg_b).ok());
    DEBUG_EXPECT_TRUE(pool.is_initialized());   // start 拉起线程池
    DEBUG_EXPECT_EQ(pool.core_threads(), size_t{5});   // 新配置生效（≠ 态 A 旧值）

    // 拉起后的池可正常走帧（线程真的活着）
    auto r = loop_b.register_update([](uint64_t) {});
    DEBUG_ASSERT_TRUE(r.ok());
    DEBUG_ASSERT_TRUE(loop_b.update().ok());
    DEBUG_EXPECT_EQ(loop_b.frame_index(), uint64_t{1});

    DEBUG_EXPECT_TRUE(loop_b.stop().ok());
    DEBUG_EXPECT_TRUE(pool.is_initialized());
}

// ==============================================================================
// ⑨ 宿主认领归属（P1）：本循环激活的才认领并回收；他方已激活的不动
// ==============================================================================
DEBUG_TEST(engine_loop, host_claim_exclusive_ownership) {
    // 环境探测：宿主被 MYLIB_RHI_CONTEXT_HOST 强制回滚 ⇒ 真空跑跳过
    auto probe = engine::core::contextHost::activate();
    if (!probe.ok()) {
        vacuous("宿主认领⑨", "宿主被环境回滚，无法验证认领归属：" + probe.message());
        DEBUG_EXPECT_FALSE(engine::core::contextHost::is_active());
        return;
    }
    // 探测后归位「未激活」（deactivate 幂等），从干净初态开跑
    DEBUG_ASSERT_TRUE(engine::core::contextHost::deactivate().ok());
    DEBUG_ASSERT_FALSE(engine::core::contextHost::is_active());

    // ── 正常认领路径：从未激活态 start(activate_host) ⇒ 认领 → stop 对称回收 ──
    engineLoop loop;
    engineLoopConfig cfg;
    cfg.activate_host = true;
    DEBUG_ASSERT_TRUE(loop.start(cfg).ok());
    DEBUG_ASSERT_TRUE(engine::core::contextHost::is_active());   // 激活生效
    DEBUG_ASSERT_TRUE(loop.stop().ok());
    DEBUG_EXPECT_FALSE(engine::core::contextHost::is_active());  // 认领在案 → 对称去激活

    // ── 他方已激活 ⇒ start 不认领 ⇒ stop 不动他方宿主（【P1】钉死）─────────
    // 「他方」= 本测试直接调静态门面激活（第三方持有形态）
    DEBUG_ASSERT_TRUE(engine::core::contextHost::activate().ok());
    engineLoop loop_other;
    engineLoopConfig cfg_other;
    cfg_other.activate_host = true;
    DEBUG_ASSERT_TRUE(loop_other.start(cfg_other).ok());
    DEBUG_EXPECT_TRUE(engine::core::contextHost::is_active());   // start 后仍激活
    DEBUG_ASSERT_TRUE(loop_other.stop().ok());
    DEBUG_EXPECT_TRUE(engine::core::contextHost::is_active());   // 【P1】未被误去激活

    // 收尾：归还本测试作为「他方」的激活（幂等，回到未激活初态）
    DEBUG_EXPECT_TRUE(engine::core::contextHost::deactivate().ok());
    DEBUG_EXPECT_FALSE(engine::core::contextHost::is_active());
}

// ==============================================================================
// main
// ==============================================================================
int main(int argc, char** argv) {
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[engine_rt] 真空跑 " << g_vacuous_case_count << "/" << k_case_total
              << "（N>0 ⇒ 本机环境不可用，上述 PASSED 不计覆盖；N=0 ⇒ 用例真跑）"
              << std::endl;
    return rc;
}
