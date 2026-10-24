// ==============================================================================
// test_model_dispatcher.cpp —— engine 模型层 T6 验收测试（模型分发器）
//                （计划 §8 T6 的 13 条基线用例 + 第四轮 D13/D14/D16 pmx 增补）
//
// 覆盖金标用例（用例名与计划 §8 T6 逐字对应）：
//   ① share.same_key_returns_same_instance（D2/D8 共享语义）
//      同 key 两次 acquire 返回同一 model*、loads==1/hits==1/borrowed==1（条目数）；
//      混合分隔符 + `.` 路径（dir\.\cube.obj）规范化后与规范路径同 key 同指针（§5.1）
//   ② lazy.first_use_only_loads（懒加载：构造不加载，首次 acquire 才加载）
//      构造后九字段全零；首次 acquire → misses==1/loads==1；release 配对
//   ③ concurrent.double_check_loads_once（**成功场景**：同 key 并发首载
//      loads==1、两线程同指针、各自 release；borrowed==1（借出>0 条目数））
//   ④ concurrent.failure_retries（**失败场景**（D4 限定）：不崩溃、各自拿到
//      failure、load_failures==2（各自锁内重试）、不入缓存）
//   ⑤ borrow.multiple_acquire_pairs（两次 acquire 两次 release：第一次 release
//      后 borrow==1 且条目仍受保证（entries==1/borrowed==1），第二次后失效——以
//      「再次 release 返回 not_found」断言，不解引用悬空指针）
//   ⑥ borrow.block_lru_eviction（借出>0 不被淘汰：缩小预算后条目保留、
//      evictions_lru 不变、bytes 仍超预算；release 后才可淘汰）
//   ⑦ borrow.release_then_invalid（release 归零后条目可被 LRU 淘汰；unload 后
//      release 返回 not_found；全程**不解引用悬空指针**）
//   ⑧ lru.budget_evicts_oldest_unborrowed（两检查点各一组断言：acquire 成功
//      返回前触发 + set_budget 缩小立即触发；淘汰最久未用且未借出者）
//   ⑨ explicit.unload_removes_and_warns（**只断言移除结果与 evictions_explicit
//      计数，日志不作强断言**；含 unknown 入参同 key、borrow>0 强制移除、
//      之后 release==not_found、clear 返回移除条数）
//   ⑩ format.route_and_unknown_fallback（D7 路由 gltf/obj/pmx + unknown 扩展名
//      兜底含大小写（.GLTF→gltf）+ fbx/dae unsupported）
//   ⑪ error.code_table（§5.6 顺序全分支：空路径/超枚举/推断失败/fbx·dae **先于**
//      文件存在性/不存在/解析失败；含 release(nullptr)/未知指针/unload 不在缓存；
//      计数口径：1–4 级零计数、not_found 计 miss 不计 load_failures）
//   ⑫ stats.counters_consistent（**串行无并发**脚本化序列后九字段精确断言；
//      并发场景仅断言不撕裂/不崩溃与最终确定性计数）
//   ⑬ error.exception_safety（损坏文件 → unavailable、不入缓存、重试重新加载、
//      锁可继续使用；含借出中析构强制移除不崩（§5.3 事件 2））
//   ⑭–⑰ 第四轮 pmx 增补（D13/D14/D16/D15）：
//      pmx.single_model_load（主模型真样本 V=58927/I=205476/tex=11/mat=24 +
//        byte_size==2946163 手算复现 + 中文路径 UTF-8）
//      pmx.group_directory_load（目录=组 D14：成员 5（2026-10-24 实测目录恰 5 个
//        .pmx）+ 组 byte_size==3313037==Σ成员 + member 越界 nullptr + 组条目共享命中）
//      pmx.chinese_path_utf8（中文路径全链路：UTF-8 acquire + 反斜杠变体同 key +
//        内容事实 V=381/I=1173）
//      pmx.empty_group_unavailable（运行期建临时空目录 → unavailable（D14）；
//        不存在目录 → not_found）
//
// 口径（与 r2–r5 engine 测试一致）：
//   · DEBUG_TEST(snake_case, snake_case) / DEBUG_EXPECT_* / DEBUG_ASSERT_*；
//   · 纯 CPU（模型解析 + 缓存分发），无 SDL/GUI/GPU 门禁，无环境依赖 ⇒
//     不存在真空跑（预期 17/17 真跑），main 末尾打印自描述汇总行；
//   · fixture 经 **exe 旁 res/models/** 定位（D15 复制规则消费口径，与
//     config/language.h 的 exe_dir/res 惯例一致）；PMX 茜特拉莉_夏日 目录只读；
//   · 借出记账断言口径（q4 A10/C2 实证）：borrowed = 借出>0 的**条目数**、
//     misses 含首载、not_found（存在性预检）不计 load_failures；
//   · 失败输出由框架定位到行（record_failure），main 返回非零退出。
// ==============================================================================

#include <engine/asset/model/gltf_model.h>
#include <engine/asset/model/model.h>
#include <engine/asset/model/model_dispatcher.h>
#include <engine/asset/model/model_format.h>
#include <engine/asset/model/obj_model.h>
#include <engine/asset/model/pmx_model.h>

#include <debug/test.hpp>
#include <file/path.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <utility>

namespace {

constexpr int k_case_total = 17;
/// 本套用例纯 CPU 无环境依赖 ⇒ 恒 0（保留口径变量以对齐 r2–r5 汇总行范式）
int g_vacuous_case_count = 0;

namespace fs = std::filesystem;

using engine::asset::gltfModel;
using engine::asset::model;
using engine::asset::modelCacheStats;
using engine::asset::modelDispatcher;
using engine::asset::modelFormat;
using engine::asset::objModel;
using engine::asset::pmxGroupModel;
using engine::asset::pmxModel;

/// char8_t 字面量 → UTF-8 字节串（源码 UTF-8 + /utf-8，中文路径安全）
std::string u8s(const char8_t* s) {
    return std::string(reinterpret_cast<const char*>(s),
                       std::char_traits<char8_t>::length(s));
}

/// char8_t 字面量 → fs::path（经 std::u8string 中转：MSVC 下 std::string 直接
/// 拼 fs::path 会走 ACP 窄转换损毁中文——与模型层 to_fs_path 同款口径）
fs::path upath(const char8_t* s) { return fs::path(std::u8string(s)); }

/// fs::path → UTF-8 字节串（u8string() 往返无损；分发器 API 收 UTF-8 串）
std::string to_u8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

/// fixture 根目录 = exe 旁 res/models（D15：构建时 tests/engine/res 复制到 exe 旁 res/）
const fs::path& models_root() {
    static const fs::path root =
        file::get_executable_path().parent_path() / "res" / "models";
    return root;
}

/// 运行期临时目录 = exe 旁 res/models/_t6_runtime（构建树内，仓库零写入；
/// 空目录组 / 损坏样本在此就地创建，测试开始先清场保证幂等）
const fs::path& runtime_root() {
    static const fs::path root = models_root() / "_t6_runtime";
    return root;
}

/// cube.obj / minimal.gltf 的 UTF-8 绝对路径
std::string cube_obj_u8() { return to_u8(models_root() / "cube.obj"); }
std::string minimal_gltf_u8() { return to_u8(models_root() / "minimal.gltf"); }

/// 茜特拉莉_夏日（只读 fixture）：主模型文件 / 目录 的 UTF-8 绝对路径
std::string pmx_main_u8() {
    return to_u8(models_root() / upath(u8"茜特拉莉_夏日") /
                 upath(u8"茜特拉莉_夏日.pmx"));
}
std::string pmx_weapon_u8() {
    return to_u8(models_root() / upath(u8"茜特拉莉_夏日") / upath(u8"武器.pmx"));
}
std::string pmx_dir_u8() {
    return to_u8(models_root() / upath(u8"茜特拉莉_夏日"));
}

/// 清场并重建运行期临时目录（幂等；损坏样本与空目录组在此创建）
void reset_runtime_dir() {
    fs::remove_all(runtime_root());
    fs::create_directories(runtime_root());
}

/// 写 UTF-8 文本文件（损坏样本等运行期 fixture）
void write_text(const fs::path& p, const std::string& text) {
    std::ofstream out(p, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

} // namespace

// ==============================================================================
// ① share.same_key_returns_same_instance（D2/D8：同一分发器同 key 共享同一实例）
// ==============================================================================
DEBUG_TEST(share, same_key_returns_same_instance) {
    modelDispatcher d(0);  // 0 = 预算不限制（本用例不涉淘汰）
    auto r1 = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(r1.ok());
    model* m1 = r1.value();
    DEBUG_ASSERT_TRUE(m1 != nullptr);

    auto r2 = d.acquire(cube_obj_u8(), modelFormat::obj);  // 命中
    DEBUG_ASSERT_TRUE(r2.ok());
    model* m2 = r2.value();
    DEBUG_EXPECT_TRUE(m1 == m2);  // 共享同一实例（D2）

    // 计数：首载必经 miss；hits+1；borrowed = 借出>0 的**条目数**（借出 2 次仍是 1 条）
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.loads, uint64_t{1});
    DEBUG_EXPECT_EQ(s.hits, uint64_t{1});
    DEBUG_EXPECT_EQ(s.misses, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});

    // 向下转型取格式内容（计划 §4.3 统一使用口径）
    auto* as_obj = dynamic_cast<objModel*>(m1);
    DEBUG_ASSERT_TRUE(as_obj != nullptr);
    DEBUG_EXPECT_EQ(as_obj->document().vertices.size(), size_t{24});
    DEBUG_EXPECT_EQ(as_obj->document().indices.size(), size_t{39});
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(m1->format()),
                    static_cast<uint32_t>(modelFormat::obj));

    // §5.1 规范化：混合分隔符 + `.` 路径与规范路径**同 key 同指针**
    const std::string odd =
        to_u8(models_root().parent_path().parent_path()) +
        "/res\\.\\" + "models/cube.obj";  // 混合分隔符 + `.`
    auto r3 = d.acquire(odd, modelFormat::obj);
    DEBUG_ASSERT_TRUE(r3.ok());
    DEBUG_EXPECT_TRUE(r3.value() == m1);

    DEBUG_EXPECT_TRUE(d.release(m1).ok());
    DEBUG_EXPECT_TRUE(d.release(m2).ok());
    DEBUG_EXPECT_TRUE(d.release(r3.value()).ok());
}

// ==============================================================================
// ② lazy.first_use_only_loads（懒加载：构造不加载，首次 acquire 才加载）
// ==============================================================================
DEBUG_TEST(lazy, first_use_only_loads) {
    modelDispatcher d(0);
    // 构造不加载：零计数、零条目、零字节（§5.2 懒加载语义）
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.hits, uint64_t{0});
    DEBUG_EXPECT_EQ(s.misses, uint64_t{0});
    DEBUG_EXPECT_EQ(s.loads, uint64_t{0});
    DEBUG_EXPECT_EQ(s.load_failures, uint64_t{0});
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{0});
    DEBUG_EXPECT_EQ(s.evictions_explicit, uint64_t{0});
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.bytes, size_t{0});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{0});

    // 首次 acquire 才加载：misses==1、loads==1、bytes==byte_size()
    auto r = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_ASSERT_TRUE(r.ok());
    s = d.stats();
    DEBUG_EXPECT_EQ(s.misses, uint64_t{1});
    DEBUG_EXPECT_EQ(s.loads, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.bytes, r.value()->byte_size());
    DEBUG_EXPECT_EQ(r.value()->byte_size(), size_t{292});  // §5.4 手算复现

    DEBUG_EXPECT_TRUE(d.release(r.value()).ok());
}

// ==============================================================================
// ③ concurrent.double_check_loads_once（成功场景：同 key 并发首载 loads==1）
// ==============================================================================
DEBUG_TEST(concurrent, double_check_loads_once) {
    modelDispatcher d(0);
    model* p1 = nullptr;
    model* p2 = nullptr;
    std::atomic<bool> ok1{false};
    std::atomic<bool> ok2{false};
    std::thread t1([&] {
        auto r = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
        ok1 = r.ok();
        if (r.ok()) p1 = r.value();
    });
    std::thread t2([&] {
        auto r = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
        ok2 = r.ok();
        if (r.ok()) p2 = r.value();
    });
    t1.join();
    t2.join();
    DEBUG_ASSERT_TRUE(ok1.load());
    DEBUG_ASSERT_TRUE(ok2.load());
    DEBUG_EXPECT_TRUE(p1 == p2);  // 两线程拿同一指针（单锁锁内加载，后到者命中）

    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.loads, uint64_t{1});  // 成功场景恰好加载一次（D4/D9）
    DEBUG_EXPECT_EQ(s.hits, uint64_t{1});
    DEBUG_EXPECT_EQ(s.misses, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});  // 借出 2 次 = 借出>0 条目数 1

    DEBUG_EXPECT_TRUE(d.release(p1).ok());
    DEBUG_EXPECT_TRUE(d.release(p2).ok());
}

// ==============================================================================
// ④ concurrent.failure_retries（失败场景 D4 限定：不缓存负结果，各自重试）
// ==============================================================================
DEBUG_TEST(concurrent, failure_retries) {
    reset_runtime_dir();
    const fs::path corrupt = runtime_root() / "corrupt.gltf";
    write_text(corrupt, "not json at all {");
    const std::string corrupt_u8 = to_u8(corrupt);

    modelDispatcher d(0);
    std::atomic<int> fails{0};
    std::atomic<int> oks{0};
    std::thread f1([&] {
        auto r = d.acquire(corrupt_u8, modelFormat::gltf);
        if (!r.ok()) {
            ++fails;
        } else {
            ++oks;
        }
    });
    std::thread f2([&] {
        auto r = d.acquire(corrupt_u8, modelFormat::gltf);
        if (!r.ok()) {
            ++fails;
        } else {
            ++oks;
        }
    });
    f1.join();
    f2.join();
    DEBUG_EXPECT_EQ(fails.load(), 2);  // 各自锁内重试、各自拿到 failure（不缓存负结果）
    DEBUG_EXPECT_EQ(oks.load(), 0);

    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});       // 不入缓存
    DEBUG_EXPECT_EQ(s.loads, uint64_t{0});
    DEBUG_EXPECT_EQ(s.load_failures, uint64_t{2});  // 允许多次 load_failures（§5.5）
    DEBUG_EXPECT_EQ(s.misses, uint64_t{2});
}

// ==============================================================================
// ⑤ borrow.multiple_acquire_pairs（配对契约 §5.3：多次借出最后一次 release 失效）
// ==============================================================================
DEBUG_TEST(borrow, multiple_acquire_pairs) {
    modelDispatcher d(0);
    auto r1 = d.acquire(cube_obj_u8(), modelFormat::obj);
    auto r2 = d.acquire(cube_obj_u8(), modelFormat::obj);  // 同指针再借出
    DEBUG_ASSERT_TRUE(r1.ok());
    DEBUG_ASSERT_TRUE(r2.ok());
    model* m = r1.value();
    DEBUG_EXPECT_TRUE(r2.value() == m);

    // 第 1 次 release：borrow 2→1，条目仍受保证（entries==1、借出>0 条目数==1）
    DEBUG_EXPECT_TRUE(d.release(m).ok());
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});

    // 第 2 次 release：归零 → §5.3 事件 1（已发指针立即失效；条目仍在缓存）
    DEBUG_EXPECT_TRUE(d.release(m).ok());
    s = d.stats();
    DEBUG_EXPECT_EQ(s.borrowed, size_t{0});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});

    // 第 3 次 release：not_found（以「再次 release 返回 not_found」断言失效；
    // 全程不解引用悬空指针）
    auto r3 = d.release(m);
    DEBUG_EXPECT_FALSE(r3.ok());
    DEBUG_EXPECT_TRUE(r3.error() == mylib::error_code::not_found);
}

// ==============================================================================
// ⑥ borrow.block_lru_eviction（借出>0 不进 LRU 候选，D5）
// ==============================================================================
DEBUG_TEST(borrow, block_lru_eviction) {
    modelDispatcher d(0);
    auto a = d.acquire(cube_obj_u8(), modelFormat::obj);  // 借出中（borrow==1）
    DEBUG_ASSERT_TRUE(a.ok());
    model* ma = a.value();
    const size_t bytes_a = ma->byte_size();

    // 缩小预算至 1：条目借出中 → 不淘汰、保留超预算、不崩（§5.4 无可淘汰口径）
    d.set_budget(1);
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{0});  // 借出条目从未被 LRU 淘汰
    DEBUG_EXPECT_EQ(s.bytes, bytes_a);
    DEBUG_EXPECT_GT(s.bytes, size_t{1});  // 保留超预算状态（不阻断）

    // 归还后条目变为可淘汰，但预算仍不限制它存留（0=不限制）
    DEBUG_EXPECT_TRUE(d.release(ma).ok());
    d.set_budget(0);
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{0});
}

// ==============================================================================
// ⑦ borrow.release_then_invalid（release 归零后可被淘汰 / unload 后 release
//    not_found；全程不解引用悬空指针）
// ==============================================================================
DEBUG_TEST(borrow, release_then_invalid) {
    modelDispatcher d(0);
    auto a = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(a.ok());
    model* stale = a.value();
    DEBUG_EXPECT_TRUE(d.release(stale).ok());  // 归零：条目变为可淘汰

    // release 归零后条目可被 LRU 淘汰：缩预算 → 立即淘汰（检查点②）
    d.set_budget(1);
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{1});
    DEBUG_EXPECT_EQ(s.bytes, size_t{0});

    // 淘汰后 release 旧指针：not_found（只反查表，不解引用 —— 不踩悬空）
    auto r = d.release(stale);
    DEBUG_EXPECT_FALSE(r.ok());
    DEBUG_EXPECT_TRUE(r.error() == mylib::error_code::not_found);

    // unload 后 release 同样 not_found
    d.set_budget(0);
    auto b = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_ASSERT_TRUE(b.ok());
    model* mg = b.value();
    DEBUG_EXPECT_TRUE(d.unload(minimal_gltf_u8(), modelFormat::gltf).ok());
    auto r2 = d.release(mg);  // 条目已移除 → not_found（不解引用）
    DEBUG_EXPECT_FALSE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.error() == mylib::error_code::not_found);
}

// ==============================================================================
// ⑧ lru.budget_evicts_oldest_unborrowed（enforce_budget 两检查点，§5.4）
// ==============================================================================
DEBUG_TEST(lru, budget_evicts_oldest_unborrowed) {
    modelDispatcher d(0);  // 先不限制裁入两项
    auto a = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(a.ok());
    const size_t bytes_a = a.value()->byte_size();
    DEBUG_EXPECT_TRUE(d.release(a.value()).ok());
    auto g = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_ASSERT_TRUE(g.ok());
    const size_t bytes_g = g.value()->byte_size();
    DEBUG_EXPECT_TRUE(d.release(g.value()).ok());
    DEBUG_EXPECT_EQ(d.stats().entries, size_t{2});
    DEBUG_EXPECT_EQ(d.stats().bytes, bytes_a + bytes_g);

    // ── 检查点②：set_budget 缩小后**立即**淘汰 LRU 尾（cube 先入 = 最久未用，
    //    未借出）─────────────────────────────────────────────────────────────
    d.set_budget(bytes_a + bytes_g - 1);
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.bytes, bytes_g);
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{1});

    // ── 检查点①（命中路）：缩预算时两条目均借出（无可淘汰 → 保留超预算），
    //    归还 LRU 尾后下一次 acquire 命中返回前 enforce 淘汰之 ──────────────
    d.clear();
    d.set_budget(0);
    auto a2 = d.acquire(cube_obj_u8(), modelFormat::obj);  // 借出中（LRU 尾候选）
    DEBUG_ASSERT_TRUE(a2.ok());
    auto g2 = d.acquire(minimal_gltf_u8(), modelFormat::gltf);  // 借出中（MRU 端）
    DEBUG_ASSERT_TRUE(g2.ok());
    d.set_budget(bytes_a + bytes_g - 1);  // 两条目均 borrow>0 → 保留超预算（§5.4）
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{2});
    DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{1});  // 借出中未淘汰任何条目
    DEBUG_EXPECT_TRUE(d.release(a2.value()).ok());  // cube 归还 → 变为可淘汰

    const uint64_t ev_before = d.stats().evictions_lru;
    auto g3 = d.acquire(minimal_gltf_u8(), modelFormat::gltf);  // 命中 → 返回前 enforce
    DEBUG_ASSERT_TRUE(g3.ok());
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});          // cube（LRU 尾、未借出）被淘汰
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});         // 只剩借出中的 gltf
    DEBUG_EXPECT_EQ(s.evictions_lru, ev_before + 1);
    DEBUG_EXPECT_TRUE(d.release(g3.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(g2.value()).ok());

    // ── 检查点①（未命中路）：新条目入表返回前 enforce，未借出超额项淘汰 ────
    d.clear();
    d.set_budget(0);
    auto a3 = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(a3.ok());
    DEBUG_EXPECT_TRUE(d.release(a3.value()).ok());  // cube 未借出（LRU 尾）
    const uint64_t ev_before_set = d.stats().evictions_lru;
    d.set_budget(bytes_a);  // 0 → 有限同样视为缩小（q4 决策③）；cube 恰在预算内不淘汰
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.evictions_lru, ev_before_set);  // 无新增淘汰（bytes_a ≤ 预算）
    const uint64_t ev_before2 = d.stats().evictions_lru;
    auto g4 = d.acquire(minimal_gltf_u8(), modelFormat::gltf);  // 未命中 → 入表返回前 enforce
    DEBUG_ASSERT_TRUE(g4.ok());  // 超预算：cube（LRU 尾、未借出）→ 淘汰
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{1});
    DEBUG_EXPECT_EQ(s.evictions_lru, ev_before2 + 1);
    DEBUG_EXPECT_TRUE(d.release(g4.value()).ok());
}

// ==============================================================================
// ⑨ explicit.unload_removes_and_warns（显式移除：只断言结果与计数，日志不强断言）
// ==============================================================================
DEBUG_TEST(explicit, unload_removes_and_warns) {
    modelDispatcher d(0);
    auto a = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(a.ok());
    model* ma = a.value();  // 借出中（borrow>0 强制移除打 _war，不作日志断言）

    // 移除结果 + evictions_explicit 计数（不窥探日志）
    DEBUG_EXPECT_TRUE(d.unload(cube_obj_u8(), modelFormat::obj).ok());
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.bytes, size_t{0});
    DEBUG_EXPECT_EQ(s.evictions_explicit, uint64_t{1});

    // 强制移除后 release 旧指针：not_found（不解引用）
    auto r = d.release(ma);
    DEBUG_EXPECT_FALSE(r.ok());
    DEBUG_EXPECT_TRUE(r.error() == mylib::error_code::not_found);

    // unknown 入参经推断与显式格式同 key（unload 也走 §5.6 1–4 级校验）
    auto b = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_ASSERT_TRUE(b.ok());
    DEBUG_EXPECT_TRUE(d.unload(minimal_gltf_u8(), modelFormat::unknown).ok());
    DEBUG_EXPECT_EQ(d.stats().evictions_explicit, uint64_t{2});

    // unload 不在缓存 → not_found
    auto e = d.unload(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_EXPECT_FALSE(e.ok());
    DEBUG_EXPECT_TRUE(e.error() == mylib::error_code::not_found);

    // clear：含借出条目强制移除，返回移除条数；空表再清返回 0
    auto c1 = d.acquire(cube_obj_u8(), modelFormat::obj);
    auto c2 = d.acquire(minimal_gltf_u8(), modelFormat::gltf);
    DEBUG_ASSERT_TRUE(c1.ok());
    DEBUG_ASSERT_TRUE(c2.ok());
    const size_t removed = d.clear();  // c1 借出中 → _war + 强制移除（§5.3 事件 2）
    DEBUG_EXPECT_EQ(removed, size_t{2});
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.bytes, size_t{0});
    DEBUG_EXPECT_EQ(s.evictions_explicit, uint64_t{4});  // 2 unload + 2 clear
    auto r1 = d.release(c1.value());
    auto r2 = d.release(c2.value());
    DEBUG_EXPECT_FALSE(r1.ok());
    DEBUG_EXPECT_FALSE(r2.ok());
    DEBUG_EXPECT_EQ(d.clear(), size_t{0});
}

// ==============================================================================
// ⑩ format.route_and_unknown_fallback（D7 路由 + unknown 兜底含大小写 + fbx/dae）
// ==============================================================================
DEBUG_TEST(format, route_and_unknown_fallback) {
    modelDispatcher d(0);

    // obj 路由（unknown → 扩展名推断 obj；推断结果即 key 格式半区）
    auto o = d.acquire(cube_obj_u8(), modelFormat::unknown);
    DEBUG_ASSERT_TRUE(o.ok());
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(o.value()->format()),
                    static_cast<uint32_t>(modelFormat::obj));
    DEBUG_EXPECT_TRUE(dynamic_cast<objModel*>(o.value()) != nullptr);
    DEBUG_EXPECT_TRUE(d.release(o.value()).ok());

    // gltf 路由
    auto g = d.acquire(minimal_gltf_u8(), modelFormat::unknown);
    DEBUG_ASSERT_TRUE(g.ok());
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(g.value()->format()),
                    static_cast<uint32_t>(modelFormat::gltf));
    DEBUG_EXPECT_TRUE(dynamic_cast<gltfModel*>(g.value()) != nullptr);
    DEBUG_EXPECT_TRUE(d.release(g.value()).ok());

    // 扩展名推断大小写不敏感（§5.1）：.GLTF → gltf ⇒ 走到第 5 级 not_found
    //（若推断失败会是 unsupported —— 以错误码区分证明推断成功）
    auto up = d.acquire(to_u8(models_root() / "missing.GLTF"), modelFormat::unknown);
    DEBUG_EXPECT_FALSE(up.ok());
    DEBUG_EXPECT_TRUE(up.error() == mylib::error_code::not_found);

    // fbx/dae（r1 占位）→ unsupported（先于一切文件系统检查）
    auto f = d.acquire(cube_obj_u8(), modelFormat::fbx);
    DEBUG_EXPECT_FALSE(f.ok());
    DEBUG_EXPECT_TRUE(f.error() == mylib::error_code::unsupported);
    auto da = d.acquire(cube_obj_u8(), modelFormat::dae);
    DEBUG_EXPECT_FALSE(da.ok());
    DEBUG_EXPECT_TRUE(da.error() == mylib::error_code::unsupported);

    // unknown 且扩展名无法识别 → unsupported（第 3 级）
    auto x = d.acquire(to_u8(models_root() / "thing.xyz"), modelFormat::unknown);
    DEBUG_EXPECT_FALSE(x.ok());
    DEBUG_EXPECT_TRUE(x.error() == mylib::error_code::unsupported);

    // pmx 路由（文件 → 单模型；真样本只读复用）
    auto p = d.acquire(pmx_weapon_u8(), modelFormat::unknown);
    DEBUG_ASSERT_TRUE(p.ok());
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(p.value()->format()),
                    static_cast<uint32_t>(modelFormat::pmx));
    DEBUG_EXPECT_TRUE(dynamic_cast<pmxModel*>(p.value()) != nullptr);
    DEBUG_EXPECT_TRUE(d.release(p.value()).ok());
}

// ==============================================================================
// ⑪ error.code_table（§5.6 顺序全分支 + 计数口径）
// ==============================================================================
DEBUG_TEST(error, code_table) {
    reset_runtime_dir();
    const fs::path corrupt = runtime_root() / "corrupt.gltf";
    write_text(corrupt, "not json at all {");
    const std::string corrupt_u8 = to_u8(corrupt);
    const std::string dir_u8 = to_u8(models_root());

    modelDispatcher d(0);

    // 第 1 级：path 空 → invalid_argument
    auto e1 = d.acquire("", modelFormat::obj);
    DEBUG_EXPECT_FALSE(e1.ok());
    DEBUG_EXPECT_TRUE(e1.error() == mylib::error_code::invalid_argument);

    // 第 2 级：format 超出枚举范围 → unsupported
    auto e2 = d.acquire(cube_obj_u8(), static_cast<modelFormat>(999));
    DEBUG_EXPECT_FALSE(e2.ok());
    DEBUG_EXPECT_TRUE(e2.error() == mylib::error_code::unsupported);

    // 第 3 级：unknown 且扩展名无法识别 → unsupported
    auto e3 = d.acquire(dir_u8 + "/nope.xyz", modelFormat::unknown);
    DEBUG_EXPECT_FALSE(e3.ok());
    DEBUG_EXPECT_TRUE(e3.error() == mylib::error_code::unsupported);

    // 第 4 级：fbx/dae **先于**文件存在性检查 → unsupported（文件不存在也一样）
    auto e4 = d.acquire(dir_u8 + "/definitely_missing.obj", modelFormat::fbx);
    DEBUG_EXPECT_FALSE(e4.ok());
    DEBUG_EXPECT_TRUE(e4.error() == mylib::error_code::unsupported);
    auto e5 = d.acquire(dir_u8 + "/definitely_missing.obj", modelFormat::dae);
    DEBUG_EXPECT_FALSE(e5.ok());
    DEBUG_EXPECT_TRUE(e5.error() == mylib::error_code::unsupported);

    // 第 5 级：文件不存在 → not_found（计 miss，不计 load_failures）
    auto e6 = d.acquire(dir_u8 + "/definitely_missing.obj", modelFormat::obj);
    DEBUG_EXPECT_FALSE(e6.ok());
    DEBUG_EXPECT_TRUE(e6.error() == mylib::error_code::not_found);
    DEBUG_EXPECT_TRUE(e6.message().find("definitely_missing.obj") != std::string::npos);

    // 第 6 级：文件存在但解析失败 → unavailable（message 含「模型解析失败」+ 详情）
    auto e7 = d.acquire(corrupt_u8, modelFormat::gltf);
    DEBUG_EXPECT_FALSE(e7.ok());
    DEBUG_EXPECT_TRUE(e7.error() == mylib::error_code::unavailable);
    DEBUG_EXPECT_TRUE(e7.message().find(u8s(u8"模型解析失败")) != std::string::npos);

    // release(nullptr) → null_pointer
    auto e8 = d.release(nullptr);
    DEBUG_EXPECT_FALSE(e8.ok());
    DEBUG_EXPECT_TRUE(e8.error() == mylib::error_code::null_pointer);

    // release 未知指针 → not_found（reinterpret 指针只反查表，不解引用）
    model* stray = reinterpret_cast<model*>(static_cast<uintptr_t>(0x1234));
    auto e9 = d.release(stray);
    DEBUG_EXPECT_FALSE(e9.ok());
    DEBUG_EXPECT_TRUE(e9.error() == mylib::error_code::not_found);

    // unload 不在缓存 → not_found
    auto e10 = d.unload(cube_obj_u8(), modelFormat::obj);
    DEBUG_EXPECT_FALSE(e10.ok());
    DEBUG_EXPECT_TRUE(e10.error() == mylib::error_code::not_found);

    // 计数口径（q4 A10 实证）：1–4 级不碰任何计数器；仅 not_found/unavailable
    // 两支计 miss；仅 loader 真正执行并失败计 load_failures；一切失败不入缓存
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.hits, uint64_t{0});
    DEBUG_EXPECT_EQ(s.misses, uint64_t{2});
    DEBUG_EXPECT_EQ(s.loads, uint64_t{0});
    DEBUG_EXPECT_EQ(s.load_failures, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.bytes, size_t{0});
    DEBUG_EXPECT_EQ(s.borrowed, size_t{0});
}

// ==============================================================================
// ⑫ stats.counters_consistent（串行严格一致；并发仅断言不撕裂与最终确定性计数）
// ==============================================================================
DEBUG_TEST(stats, counters_consistent) {
    // ── 串行严格：脚本化序列后九字段精确断言（无并发，弱一致退化为强一致）──
    {
        modelDispatcher d(0);
        auto r1 = d.acquire(cube_obj_u8(), modelFormat::unknown);  // miss + load
        DEBUG_ASSERT_TRUE(r1.ok());
        DEBUG_EXPECT_TRUE(d.release(r1.value()).ok());
        auto r2 = d.acquire(cube_obj_u8(), modelFormat::obj);  // hit（推断后同 key）
        DEBUG_ASSERT_TRUE(r2.ok());
        DEBUG_EXPECT_TRUE(r2.value() == r1.value());
        auto r3 = d.acquire(minimal_gltf_u8(), modelFormat::gltf);  // miss + load
        DEBUG_ASSERT_TRUE(r3.ok());
        DEBUG_EXPECT_TRUE(d.release(r3.value()).ok());
        auto r4 = d.acquire(to_u8(models_root() / "missing.obj"), modelFormat::obj);
        DEBUG_EXPECT_FALSE(r4.ok());  // miss（not_found 不计 load_failures）
        auto r5 = d.acquire(to_u8(models_root() / "missing.fbx"), modelFormat::fbx);
        DEBUG_EXPECT_FALSE(r5.ok());  // §5.6 第 4 级短路：不计任何计数器
        DEBUG_EXPECT_TRUE(d.release(r2.value()).ok());
        DEBUG_EXPECT_TRUE(d.unload(cube_obj_u8(), modelFormat::obj).ok());
        DEBUG_EXPECT_EQ(d.clear(), size_t{1});  // gltf 条目（未借出）

        modelCacheStats s = d.stats();
        DEBUG_EXPECT_EQ(s.hits, uint64_t{1});
        DEBUG_EXPECT_EQ(s.misses, uint64_t{3});        // cube 首载 + gltf 首载 + 不存在
        DEBUG_EXPECT_EQ(s.loads, uint64_t{2});
        DEBUG_EXPECT_EQ(s.load_failures, uint64_t{0});
        DEBUG_EXPECT_EQ(s.evictions_lru, uint64_t{0});
        DEBUG_EXPECT_EQ(s.evictions_explicit, uint64_t{2});  // 1 unload + 1 clear(1 条)
        DEBUG_EXPECT_EQ(s.entries, size_t{0});
        DEBUG_EXPECT_EQ(s.bytes, size_t{0});
        DEBUG_EXPECT_EQ(s.borrowed, size_t{0});
    }

    // ── 并发：stats() 与并发加载并存 —— 只断言不撕裂/不崩溃 + 最终确定性计数 ──
    {
        modelDispatcher d(0);
        const std::string cube = cube_obj_u8();
        const std::string gltf = minimal_gltf_u8();
        auto worker = [&] {
            for (int i = 0; i < 8; ++i) {
                auto a = d.acquire(cube, modelFormat::obj);
                if (a.ok()) d.release(a.value());
                auto b = d.acquire(gltf, modelFormat::gltf);
                if (b.ok()) d.release(b.value());
            }
        };
        std::atomic<bool> stop{false};
        std::thread poller([&] {
            while (!stop.load(std::memory_order_relaxed)) {
                (void)d.stats();  // 弱一致观测面：并发调用不得撕裂/崩溃
            }
        });
        std::thread t1(worker);
        std::thread t2(worker);
        t1.join();
        t2.join();
        stop.store(true, std::memory_order_relaxed);
        poller.join();

        // 每线程 8 轮 ×2 key：首载各恰好一次（锁内双查）→ 计数确定性成立
        modelCacheStats s = d.stats();
        DEBUG_EXPECT_EQ(s.loads, uint64_t{2});
        DEBUG_EXPECT_EQ(s.misses, uint64_t{2});
        DEBUG_EXPECT_EQ(s.hits, uint64_t{30});   // 16 轮 ×2 次 acquire − 2 次首载
        DEBUG_EXPECT_EQ(s.load_failures, uint64_t{0});
        DEBUG_EXPECT_EQ(s.entries, size_t{2});
        DEBUG_EXPECT_EQ(s.borrowed, size_t{0});  // 全部配对归还
        DEBUG_EXPECT_EQ(d.clear(), size_t{2});
    }
}

// ==============================================================================
// ⑬ error.exception_safety（损坏文件 → unavailable、不入缓存、锁可继续使用；
//    含借出中析构强制移除不崩（§5.3 事件 2））
// ==============================================================================
DEBUG_TEST(error, exception_safety) {
    reset_runtime_dir();
    const fs::path corrupt = runtime_root() / "corrupt.gltf";
    write_text(corrupt, "not json at all {");
    const std::string corrupt_u8 = to_u8(corrupt);

    modelDispatcher d(0);
    auto e1 = d.acquire(corrupt_u8, modelFormat::gltf);
    DEBUG_EXPECT_FALSE(e1.ok());
    DEBUG_EXPECT_TRUE(e1.error() == mylib::error_code::unavailable);
    DEBUG_EXPECT_TRUE(d.stats().entries == 0);  // 不入缓存（无半成品占位）

    // 失败不缓存负结果：重试重新加载（再次失败）
    auto e2 = d.acquire(corrupt_u8, modelFormat::gltf);
    DEBUG_EXPECT_FALSE(e2.ok());
    DEBUG_EXPECT_TRUE(e2.error() == mylib::error_code::unavailable);
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.loads, uint64_t{0});
    DEBUG_EXPECT_EQ(s.load_failures, uint64_t{2});

    // 锁可继续使用：损坏加载失败后正常 acquire/release 依旧工作
    auto ok = d.acquire(cube_obj_u8(), modelFormat::obj);
    DEBUG_ASSERT_TRUE(ok.ok());
    DEBUG_EXPECT_TRUE(d.release(ok.value()).ok());
    DEBUG_EXPECT_EQ(d.stats().loads, uint64_t{1});

    // §5.3 事件 2：借出中析构（未 release）→ 强制移除、不崩、指针失效
    //（此处不解引用该指针——契约口径）
    model* leaked = nullptr;
    {
        modelDispatcher tmp(0);
        auto r = tmp.acquire(cube_obj_u8(), modelFormat::obj);
        DEBUG_ASSERT_TRUE(r.ok());
        leaked = r.value();  // 违约：不 release 即析构
    }
    (void)leaked;
}

// ==============================================================================
// ⑭ pmx.single_model_load（D13：单模型真样本 + 中文路径 UTF-8 + byte_size 复算）
// ==============================================================================
DEBUG_TEST(pmx, single_model_load) {
    modelDispatcher d(0);
    // 中文路径（茜特拉莉_夏日/茜特拉莉_夏日.pmx）UTF-8 全链路（D16）
    auto r = d.acquire(pmx_main_u8(), modelFormat::pmx);
    DEBUG_ASSERT_TRUE(r.ok());
    auto* one = dynamic_cast<pmxModel*>(r.value());
    DEBUG_ASSERT_TRUE(one != nullptr);
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(r.value()->format()),
                    static_cast<uint32_t>(modelFormat::pmx));

    // 真样本内容事实（r3b 实测钉死）
    const auto& doc = one->document();
    DEBUG_EXPECT_EQ(doc.vertices.size(), size_t{58927});
    DEBUG_EXPECT_EQ(doc.indices.size(), size_t{205476});
    DEBUG_EXPECT_EQ(doc.indices.size() % 3, size_t{0});
    DEBUG_EXPECT_EQ(doc.textures.size(), size_t{11});
    DEBUG_EXPECT_EQ(doc.materials.size(), size_t{24});
    DEBUG_EXPECT_EQ(doc.version, 2.0f);
    DEBUG_EXPECT_EQ(doc.bone_count, uint32_t{439});  // D13 扩展点：跳过但计数
    // 纹理路径为 UTF-8 且无 U+FFFD 乱码（D16 转码口径）
    DEBUG_EXPECT_FALSE(doc.textures.empty());
    DEBUG_EXPECT_TRUE(doc.textures[0].find("\xEF\xBF\xBD") == std::string::npos);

    // byte_size §5.4 手算复现（r3b 钉死值）
    DEBUG_EXPECT_EQ(r.value()->byte_size(), size_t{2946163});

    // 条目共享命中 + 配对归还
    auto r2 = d.acquire(pmx_main_u8(), modelFormat::pmx);
    DEBUG_ASSERT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.value() == r.value());
    DEBUG_EXPECT_TRUE(d.release(r2.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(r.value()).ok());
}

// ==============================================================================
// ⑮ pmx.group_directory_load（D14：目录 = 组 = 一个缓存条目）
// ==============================================================================
DEBUG_TEST(pmx, group_directory_load) {
    modelDispatcher d(0);
    auto r = d.acquire(pmx_dir_u8(), modelFormat::pmx);  // 目录路径 → 组
    DEBUG_ASSERT_TRUE(r.ok());
    auto* grp = dynamic_cast<pmxGroupModel*>(r.value());
    DEBUG_ASSERT_TRUE(grp != nullptr);

    // 成员数：2026-10-24 实测目录直接子项恰 5 个 .pmx（杯/茜特拉莉_夏日/茜特菈琳/
    // 书/武器）；该目录为只读 fixture，若日后扩充成员需同步本断言
    DEBUG_EXPECT_EQ(grp->member_count(), size_t{5});

    // 成员访问：首成员非空、越界返回 nullptr（不抛）
    DEBUG_EXPECT_TRUE(grp->member(0) != nullptr);
    DEBUG_EXPECT_TRUE(grp->member(grp->member_count()) == nullptr);

    // 组 byte_size = Σ 成员（§5.4；r3b 钉死 3313037）
    size_t sum = 0;
    for (size_t i = 0; i < grp->member_count(); ++i) {
        DEBUG_ASSERT_TRUE(grp->member(i) != nullptr);
        sum += grp->member(i)->byte_size();
    }
    DEBUG_EXPECT_EQ(r.value()->byte_size(), sum);
    DEBUG_EXPECT_EQ(r.value()->byte_size(), size_t{3313037});

    // 组条目共享命中（同一目录两次 acquire 同指针、loads 只增 1）
    auto r2 = d.acquire(pmx_dir_u8(), modelFormat::pmx);
    DEBUG_ASSERT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.value() == r.value());
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.loads, uint64_t{1});
    DEBUG_EXPECT_EQ(s.hits, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});

    DEBUG_EXPECT_TRUE(d.release(r2.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(r.value()).ok());
}

// ==============================================================================
// ⑯ pmx.chinese_path_utf8（D16：中文路径全链路 + §5.1 反斜杠变体同 key）
// ==============================================================================
DEBUG_TEST(pmx, chinese_path_utf8) {
    modelDispatcher d(0);
    auto r = d.acquire(pmx_weapon_u8(), modelFormat::pmx);  // 中文文件名
    DEBUG_ASSERT_TRUE(r.ok());
    auto* one = dynamic_cast<pmxModel*>(r.value());
    DEBUG_ASSERT_TRUE(one != nullptr);
    // 真样本内容事实（实测钉死：武器.pmx V=3374 I=9912；
    // r3b 的 V=381/I=1173 属 杯.pmx，勿混）
    DEBUG_EXPECT_EQ(one->document().vertices.size(), size_t{3374});
    DEBUG_EXPECT_EQ(one->document().indices.size(), size_t{9912});
    // path() 回存为规范化 UTF-8 路径（含中文目录名）
    DEBUG_EXPECT_TRUE(r.value()->path().find(u8s(u8"茜特拉莉_夏日")) !=
                      std::string::npos);

    // 反斜杠变体（目录段用 \）经 §5.1 规范化后同 key 同指针（UTF-8 字节级安全）
    const std::string backslash_variant = pmx_dir_u8() + "\\" + u8s(u8"武器.pmx");
    auto r2 = d.acquire(backslash_variant, modelFormat::pmx);
    DEBUG_ASSERT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.value() == r.value());

    DEBUG_EXPECT_TRUE(d.release(r2.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(r.value()).ok());
}

// ==============================================================================
// ⑰ pmx.empty_group_unavailable（D14：目录存在但无 .pmx → unavailable；不存在 → not_found）
// ==============================================================================
DEBUG_TEST(pmx, empty_group_unavailable) {
    reset_runtime_dir();
    const fs::path empty_dir = runtime_root() / "empty_pmx_dir";
    fs::create_directories(empty_dir);
    const std::string empty_u8 = to_u8(empty_dir);

    modelDispatcher d(0);
    auto e1 = d.acquire(empty_u8, modelFormat::pmx);  // 空目录 → unavailable（D14 原样透传）
    DEBUG_EXPECT_FALSE(e1.ok());
    DEBUG_EXPECT_TRUE(e1.error() == mylib::error_code::unavailable);
    DEBUG_EXPECT_TRUE(e1.message().find(u8s(u8".pmx")) != std::string::npos ||
                      e1.message().find("pmx") != std::string::npos);

    // 目录不存在 → not_found（存在性检查对 pmx 接受目录）
    auto e2 = d.acquire(empty_u8 + "/no_such_dir", modelFormat::pmx);
    DEBUG_EXPECT_FALSE(e2.ok());
    DEBUG_EXPECT_TRUE(e2.error() == mylib::error_code::not_found);

    // 失败不入缓存、不产半成品
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{0});
    DEBUG_EXPECT_EQ(s.loads, uint64_t{0});
    DEBUG_EXPECT_EQ(s.misses, uint64_t{2});
    DEBUG_EXPECT_EQ(s.load_failures, uint64_t{1});  // 仅空目录组装配失败计入
}

// ==============================================================================
// main
// ==============================================================================
int main(int argc, char** argv) {
    // fixture 前置核验：exe 旁 res/models 必须在位（D15 复制规则消费口径），
    // 缺失即失败退出并给出可定位信息（勿静默真空跑）
    if (!fs::exists(models_root() / "cube.obj") ||
        !fs::exists(models_root() / "minimal.gltf") ||
        !fs::exists(models_root() / "minimal.bin")) {
        std::printf("[FATAL] fixture 缺失：exe 旁 res/models/{cube.obj, minimal.gltf, "
                    "minimal.bin} 未就位（D15 复制规则）：\n  %s\n",
                    to_u8(models_root()).c_str());
        return 1;
    }
    if (!fs::exists(models_root() / upath(u8"茜特拉莉_夏日"))) {
        std::printf("[FATAL] fixture 缺失：exe 旁 res/models/茜特拉莉_夏日（只读 "
                    "PMX 资源，D15）：\n  %s\n",
                    to_u8(models_root()).c_str());
        return 1;
    }
    debug::test::init(&argc, argv);
    const int rc = debug::test::run_all_tests();
    std::cout << "[model_dispatcher] 真空跑 " << g_vacuous_case_count << "/"
              << k_case_total << "（本套纯 CPU 无环境依赖：N=0 ⇒ 用例真跑，预期 "
              << k_case_total << "/" << k_case_total << "）" << std::endl;
    return rc;
}
