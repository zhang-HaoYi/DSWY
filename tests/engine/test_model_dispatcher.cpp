// ==============================================================================
// test_model_dispatcher.cpp —— engine 模型层 T6 验收测试（模型分发器）
//                （计划 §8 T6 的 13 条基线用例 + 第四轮 D13/D14/D16 pmx 增补
//                 + P-T1 数据入库增补 ⑱⑲ + 2 期 T1 STL 入库增补 ⑳）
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
//        P-T1 入库不变量 + byte_size==8672109 手算复现 + 中文路径 UTF-8）
//      pmx.group_directory_load（目录=组 D14：成员 5（2026-10-24 实测目录恰 5 个
//        .pmx）+ 组 byte_size==9641659==Σ成员 + member 越界 nullptr + 组条目共享命中）
//      pmx.chinese_path_utf8（中文路径全链路：UTF-8 acquire + 反斜杠变体同 key +
//        内容事实 V=381/I=1173）
//      pmx.empty_group_unavailable（运行期建临时空目录 → unavailable（D14）；
//        不存在目录 → not_found）
//   ⑱⑲ P-T1（2026-10-27 方案 T1「engine PMX 数据入库」）增补：
//      pmx.tail_blocks_ingest（硬红线 5 真样本 + 全目录 20 个 .pmx 逐个
//        parse_pmx：各 *_count == 容器 size()、vertex_deforms 等长、add_uv 扁平
//        长度；用 message 回调捕获 _war 断言无「文件尾多余」与「尾部块…不完整」
//        ⇒ EOF delta=0 / 无停走的可观测实证；附对照样本证明捕获机制生效）
//      pmx.error_semantics_unchanged（运行期构造样本：未知 deform 类型 →
//        parse_error（D4）；尾部块截断 / 未知 morph 类型 → _war 停走但核心内容
//        照常入库（D5）——失败语义与 r1 逐字相同）
//   ⑳ 2 期 T1（方案「把 STL 纳入 engine 模型层」D4/D5）增补：
//      stl.format_and_route（modelFormat::stl 入枚举末位：from_extension 大小写
//        不敏感 ".stl"/"stl"/".STL" → stl、to_string(stl) == "stl"、枚举值 stl
//        排在 pmx 之后；dispatcher 按扩展名路由到 stlModel、acquire 成功且同 key
//        二次 acquire 同指针命中、byte_size>0、document() 非空、release 后 unload
//        返回 not_found）
//      stl.legacy_compat_layer（1 期 header-only stl_model 兼容封装：接口零变化、
//        load() 转调 parse_stl 结果一致（72 面 / 216 顶点 / 包围盒与 stlDocument
//        一致）、失败返回 false + error 文案、不抛异常）
//
// 口径（与 r2–r5 engine 测试一致）：
//   · DEBUG_TEST(snake_case, snake_case) / DEBUG_EXPECT_* / DEBUG_ASSERT_*；
//   · 纯 CPU（模型解析 + 缓存分发），无 SDL/GUI/GPU 门禁，无环境依赖 ⇒
//     不存在真空跑（预期 19/19 真跑），main 末尾打印自描述汇总行；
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
#include <engine/asset/model/stl_model.h>

#include <debug/test.hpp>
#include <file/path.hpp>
#include <message/print.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

constexpr int k_case_total = 21;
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
using engine::asset::stlDocument;
using engine::asset::stlModel;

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

/// robot.stl 的 UTF-8 绝对路径（2 期 T1 新增自有样本）
std::string robot_stl_u8() { return to_u8(models_root() / "robot.stl"); }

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

// ── P-T1 错误语义用例的运行期最小 PMX 构造器（小端；encoding=UTF-8、adduv=0、
//    六类索引宽全 1；fixture 只读约束下不在仓库写任何样本）──

void put_u32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}
void put_i32(std::vector<uint8_t>& b, int32_t v) {
    put_u32(b, static_cast<uint32_t>(v));
}

/// 头部：magic + v2.0（0x40000000）+ globals{UTF-8, adduv=0, 索引全 1 宽} + 4 空文本
void pmx_head(std::vector<uint8_t>& b) {
    b.push_back('P');
    b.push_back('M');
    b.push_back('X');
    b.push_back(' ');
    put_u32(b, 0x40000000u);  // float 2.0f
    b.push_back(8);           // globals 长度
    const uint8_t g[8] = {1, 0, 1, 1, 1, 1, 1, 1};
    b.insert(b.end(), g, g + 8);
    for (int i = 0; i < 4; ++i) put_i32(b, 0);  // 模型名/注释 4 文本为空
}

/// 单顶点（adduv=0、BDEF1）：pos3+normal3+uv2 = 32B + deform 类型 1B +
/// 骨骼下标 1B + edge scale 4B = 38B（恰为 min_stride）
void pmx_one_vertex_bdef1(std::vector<uint8_t>& b) {
    for (int i = 0; i < 8; ++i) put_u32(b, 0);
    b.push_back(0);              // deform = BDEF1
    b.push_back(0);              // 骨骼下标（1 字节宽）
    put_u32(b, 0x3F800000u);     // edge scale = 1.0f
}

/// 核心块尾三计数（面/纹理/材质全 0）
void pmx_empty_core_counts(std::vector<uint8_t>& b) {
    put_i32(b, 0);  // 面计数
    put_i32(b, 0);  // 纹理计数
    put_i32(b, 0);  // 材质计数
}

void write_bin(const fs::path& p, const std::vector<uint8_t>& b) {
    std::ofstream out(p, std::ios::binary);
    out.write(reinterpret_cast<const char*>(b.data()),
              static_cast<std::streamsize>(b.size()));
}

/// _war 捕获守卫：构造时保存进程级原回调再装本用例回调，析构还原原回调——
/// DEBUG_ASSERT_* 失败会抛 fatal_exception 提前退出用例，若无守卫回调将悬挂
/// 引用已析构的捕获对象（后续用例触发 UB）；还原原值而非置空，避免覆盖
/// 调用方或其它测试设置的全局回调
struct war_capture_guard_t {
    std::vector<std::string> msgs;
    std::function<void(MES::print_type, const std::string&)> saved_;
    war_capture_guard_t() {
        saved_ = MES::get_output_callback();
        MES::set_output_callback([this](MES::print_type t, const std::string& s) {
            if (t == MES::_war) msgs.push_back(s);
        });
    }
    war_capture_guard_t(const war_capture_guard_t&) = delete;
    war_capture_guard_t& operator=(const war_capture_guard_t&) = delete;
    ~war_capture_guard_t() { MES::set_output_callback(std::move(saved_)); }
};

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
    DEBUG_EXPECT_EQ(doc.bone_count, uint32_t{439});  // P-T1：条目数 == bones.size()

    // ── P-T1（2026-10-27 方案 T1）入库不变量：各 *_count == 容器 size()、
    //    vertex_deforms 与 vertices 等长、add_uv 扁平长度 = V×add_uv_count×4 ──
    DEBUG_EXPECT_EQ(doc.bones.size(), size_t{doc.bone_count});
    DEBUG_EXPECT_EQ(doc.ik_bone_count, uint32_t{4});
    DEBUG_EXPECT_EQ(doc.morph_count, uint32_t{67});
    DEBUG_EXPECT_EQ(doc.morphs.size(), size_t{doc.morph_count});
    DEBUG_EXPECT_EQ(doc.display_frame_count, uint32_t{12});
    DEBUG_EXPECT_EQ(doc.display_frames.size(), size_t{doc.display_frame_count});
    DEBUG_EXPECT_EQ(doc.rigid_body_count, uint32_t{335});
    DEBUG_EXPECT_EQ(doc.rigid_bodies.size(), size_t{doc.rigid_body_count});
    DEBUG_EXPECT_EQ(doc.joint_count, uint32_t{503});
    DEBUG_EXPECT_EQ(doc.joints.size(), size_t{doc.joint_count});
    DEBUG_EXPECT_EQ(doc.soft_body_count, uint32_t{0});  // PMX 2.0 无软体块
    DEBUG_EXPECT_TRUE(doc.soft_bodies.empty());
    DEBUG_EXPECT_EQ(doc.vertex_deforms.size(), doc.vertices.size());
    DEBUG_EXPECT_EQ(doc.add_uv_count, 1);  // 每顶点 1 组追加 vec4（globals[1]）
    DEBUG_EXPECT_EQ(doc.add_uv.size(), doc.vertices.size() * 4);
    // deform 分型实测（独立探针 2026-11-17）：BDEF1/BDEF2/BDEF4/SDEF 分布
    uint32_t deform_hist[5] = {0, 0, 0, 0, 0};
    for (const auto& d : doc.vertex_deforms) {
        if (d.type < 5) ++deform_hist[d.type];
    }
    DEBUG_EXPECT_EQ(deform_hist[0], uint32_t{16811});
    DEBUG_EXPECT_EQ(deform_hist[1], uint32_t{19278});
    DEBUG_EXPECT_EQ(deform_hist[2], uint32_t{21748});
    DEBUG_EXPECT_EQ(deform_hist[3], uint32_t{1090});  // SDEF 真样本存在
    DEBUG_EXPECT_EQ(deform_hist[4], uint32_t{0});
    // morph 全为 vertex 型（67 个共 26838 条偏移）；IK 链 6 环；显示帧元素 419
    size_t vertex_offsets = 0;
    size_t ik_links = 0;
    size_t display_elements = 0;
    for (const auto& mo : doc.morphs) vertex_offsets += mo.vertex_offsets.size();
    for (const auto& b : doc.bones) ik_links += b.ik.links.size();
    for (const auto& f : doc.display_frames) display_elements += f.elements.size();
    DEBUG_EXPECT_EQ(vertex_offsets, size_t{26838});
    DEBUG_EXPECT_EQ(ik_links, size_t{6});
    DEBUG_EXPECT_EQ(display_elements, size_t{419});

    // 纹理路径为 UTF-8 且无 U+FFFD 乱码（D16 转码口径）
    DEBUG_EXPECT_FALSE(doc.textures.empty());
    DEBUG_EXPECT_TRUE(doc.textures[0].find("\xEF\xBF\xBD") == std::string::npos);

    // byte_size §5.4/§5.5 手算复现（P-T1 入库后新金标；2026-11-17 独立 Python
    // 探针按同一公式复算得同值，且探针复现旧金标 2946163 互证公式无误）：
    //   旧段 = 58927×36 + 205476×4 + Σ纹理 121 + Σ材质(108 + 56×24) + Σ文档字符串 1314
    //        = 2121372 + 821904 + 121 + 1452 + 1314 = 2946163
    //   + 追加 UV   235708 float ×4        = 942832   （58927×1 组×4）
    //   + deform    58927 × sizeof(pmxVertexDeform)=72 = 4242744
    //   + 骨骼      Σ(名 6066) + 439×60 + IK链 6×32   = 32598
    //   + morph    Σ(名 1346) + 26838×16              = 430754
    //   + 显示帧    Σ(名 82) + 419×8                   = 3434
    //   + 刚体      Σ(名 4589) + 335×36                = 16649
    //   + 关节      Σ(名 8647) + 503×96                = 56935
    //   + 软体      0（PMX 2.0 无此块）
    //   合计 = 2946163 + 5725946 = 8672109
    DEBUG_EXPECT_EQ(r.value()->byte_size(), size_t{8672109});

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

    // 组 byte_size = Σ 成员（§5.4；P-T1 入库后新金标，独立探针复算互证：
    // 杯 46069 + 书 76992 + 武器 458264 + 茜特菈琳 388225 + 主模型 8672109
    // = 9641659；旧金标 3313037 同探针复现）
    size_t sum = 0;
    for (size_t i = 0; i < grp->member_count(); ++i) {
        DEBUG_ASSERT_TRUE(grp->member(i) != nullptr);
        sum += grp->member(i)->byte_size();
    }
    DEBUG_EXPECT_EQ(r.value()->byte_size(), sum);
    DEBUG_EXPECT_EQ(r.value()->byte_size(), size_t{9641659});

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
// ⑱ pmx.tail_blocks_ingest（P-T1：5 真样本尾部块入库不变量 + EOF delta=0 实证）
// ==============================================================================
DEBUG_TEST(pmx, tail_blocks_ingest) {
    // 捕获 _war（parse_pmx 警告经 message 模块回调同步输出）：偏移推进一旦被破坏，
    // 必现「文件尾多余 N 字节」（走短了）或「尾部块…不完整」（中途停走）——二者
    // 任一出现在真样本上即 D1 红线失守；正常解析两者都不得出现。
    // （守卫保证断言异常早退时回调也被还原，见 war_capture_guard_t）
    war_capture_guard_t cap;
    std::vector<std::string>& wars = cap.msgs;

    const std::vector<std::string> fixtures = {
        to_u8(models_root() / upath(u8"茜特拉莉_夏日") / upath(u8"杯.pmx")),
        to_u8(models_root() / upath(u8"茜特拉莉_夏日") / upath(u8"书.pmx")),
        to_u8(models_root() / upath(u8"茜特拉莉_夏日") / upath(u8"武器.pmx")),
        to_u8(models_root() / upath(u8"茜特拉莉_夏日") / upath(u8"茜特菈琳.pmx")),
        to_u8(models_root() / upath(u8"茜特拉莉_夏日") /
              upath(u8"茜特拉莉_夏日.pmx")),
    };
    // 硬红线 5 fixture（D1）逐个全量解析 + 入库不变量
    for (const auto& fp : fixtures) {
        auto r = engine::asset::parse_pmx(fp);
        DEBUG_ASSERT_TRUE(r.ok());  // 质量门 1：5 真样本全量 parse_pmx 成功
        const auto& doc = r.value();
        // 质量门 2：各 *_count == 容器 size()（计数随入库同步，无跳过计数残留）
        DEBUG_EXPECT_EQ(doc.bone_count, static_cast<uint32_t>(doc.bones.size()));
        DEBUG_EXPECT_EQ(doc.morph_count, static_cast<uint32_t>(doc.morphs.size()));
        DEBUG_EXPECT_EQ(doc.display_frame_count,
                        static_cast<uint32_t>(doc.display_frames.size()));
        DEBUG_EXPECT_EQ(doc.rigid_body_count,
                        static_cast<uint32_t>(doc.rigid_bodies.size()));
        DEBUG_EXPECT_EQ(doc.joint_count,
                        static_cast<uint32_t>(doc.joints.size()));
        DEBUG_EXPECT_EQ(doc.soft_body_count,
                        static_cast<uint32_t>(doc.soft_bodies.size()));
        size_t ik_seen = 0;
        for (const auto& b : doc.bones) {
            if ((b.flags & 0x0020u) != 0u) ++ik_seen;
        }
        DEBUG_EXPECT_EQ(doc.ik_bone_count, static_cast<uint32_t>(ik_seen));
        DEBUG_EXPECT_EQ(doc.vertex_deforms.size(), doc.vertices.size());
        DEBUG_EXPECT_EQ(doc.add_uv.size(),
                        doc.vertices.size() *
                            static_cast<size_t>(doc.add_uv_count) * 4u);
        DEBUG_EXPECT_EQ(doc.soft_body_count, uint32_t{0});  // 全部 fixture 为 2.0
        for (const auto& d : doc.vertex_deforms) {
            DEBUG_EXPECT_TRUE(d.type <= 4);  // 未知类型在 parse_core 即 parse_error
        }
    }
    // 补充扫描：fixture 目录下全部 .pmx（含 芙宁娜(13) / 明日方舟：终末地_祀(2)
    // 目录，共 20 个，2026-11-17 实数）都必须全量解析成功且平行数组等长——
    // 与独立 Python 探针的 20/20 EOF delta=0 结果互证（警告断言仍只对上列硬红线
    // 5 fixture 钉死，见下方 wars_after_fixtures 分段）
    size_t pmx_seen = 0;
    for (auto it = fs::recursive_directory_iterator(models_root());
         it != fs::recursive_directory_iterator(); ++it) {
        if (!it->is_regular_file()) continue;
        std::string ext = to_u8(it->path().extension().u8string());
        for (char& ch : ext) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        if (ext != ".pmx") continue;
        ++pmx_seen;
        auto r = engine::asset::parse_pmx(to_u8(it->path()));
        DEBUG_EXPECT_TRUE(r.ok());
        if (r.ok()) {
            DEBUG_EXPECT_EQ(r.value().vertex_deforms.size(),
                            r.value().vertices.size());
            DEBUG_EXPECT_EQ(r.value().bone_count,
                            static_cast<uint32_t>(r.value().bones.size()));
        }
    }
    DEBUG_EXPECT_EQ(pmx_seen, size_t{20});  // fixture 目录实况（扩充需同步本断言）
    const size_t wars_after_fixtures = wars.size();

    // ── 对照样本：人为截断必须触发「尾部块…不完整」——证明捕获机制生效，
    //    随后「真样本无该警告」的断言才不是空转 ──
    reset_runtime_dir();
    {
        std::vector<uint8_t> b;
        pmx_head(b);
        put_i32(b, 1);  // 顶点计数 = 1
        pmx_one_vertex_bdef1(b);
        pmx_empty_core_counts(b);
        put_i32(b, 3);  // 声明 3 个骨骼但无数据 ⇒ 首个骨骼文本即截断
        const fs::path trunc = runtime_root() / "tail_control_trunc.pmx";
        write_bin(trunc, b);
        auto r = engine::asset::parse_pmx(to_u8(trunc));
        DEBUG_ASSERT_TRUE(r.ok());  // D5：核心完整 ⇒ 成功返回
        DEBUG_EXPECT_EQ(r.value().vertices.size(), size_t{1});
        DEBUG_EXPECT_EQ(r.value().vertex_deforms.size(), size_t{1});
        DEBUG_EXPECT_EQ(r.value().bones.size(), size_t{0});
        DEBUG_EXPECT_EQ(r.value().bone_count, uint32_t{0});  // 计数 = 已入库条目
    }
    DEBUG_EXPECT_GT(wars.size(), wars_after_fixtures);  // 对照确实产生了警告
    bool saw_stop_walk = false;
    for (size_t i = wars_after_fixtures; i < wars.size(); ++i) {
        if (wars[i].find("尾部块（骨骼") != std::string::npos) saw_stop_walk = true;
    }
    DEBUG_EXPECT_TRUE(saw_stop_walk);  // 捕获机制生效（停走警告确实到手）

    // 全部真样本阶段（硬红线 5 fixture + 补充扫描 20 个）：无「文件尾多余」
    // （EOF delta==0）、无「尾部块…不完整」（无停走）
    for (size_t i = 0; i < wars_after_fixtures; ++i) {
        DEBUG_EXPECT_TRUE(wars[i].find("文件尾多余") == std::string::npos);
        DEBUG_EXPECT_TRUE(wars[i].find("尾部块（骨骼") == std::string::npos);
    }
    // 回调还原由 war_capture_guard_t 析构负责（正常退出与断言早退两条路径都覆盖）
}

// ==============================================================================
// ⑲ pmx.error_semantics_unchanged（P-T1 D4/D5：失败语义与 r1 逐字相同）
// ==============================================================================
DEBUG_TEST(pmx, error_semantics_unchanged) {
    reset_runtime_dir();
    war_capture_guard_t cap;
    std::vector<std::string>& wars = cap.msgs;

    // ── D4：未知 deform 类型 → 完全错误（无法推进偏移），parse_error 带块名+偏移 ──
    {
        std::vector<uint8_t> b;
        pmx_head(b);
        put_i32(b, 1);                            // 顶点计数 = 1
        for (int i = 0; i < 8; ++i) put_u32(b, 0);  // pos3+normal3+uv2 = 32B
        b.push_back(5);                           // 未知 deform 类型 5
        for (int i = 0; i < 8; ++i) b.push_back(0);  // 垫足 min_stride=38 的预检
        const fs::path bad = runtime_root() / "bad_deform.pmx";
        write_bin(bad, b);
        auto r = engine::asset::parse_pmx(to_u8(bad));
        DEBUG_EXPECT_FALSE(r.ok());
        DEBUG_EXPECT_TRUE(r.error() == mylib::error_code::parse_error);
        DEBUG_EXPECT_TRUE(r.message().find("未知变形类型 5") != std::string::npos);
    }

    // ── D5-a：尾部块截断 → _war 停走、已解析核心内容照常返回成功 ──
    wars.clear();
    {
        std::vector<uint8_t> b;
        pmx_head(b);
        put_i32(b, 1);
        pmx_one_vertex_bdef1(b);
        pmx_empty_core_counts(b);
        put_i32(b, 3);  // 声明 3 骨骼、无数据 ⇒ 停走
        const fs::path trunc = runtime_root() / "trunc_tail.pmx";
        write_bin(trunc, b);
        auto r = engine::asset::parse_pmx(to_u8(trunc));
        DEBUG_ASSERT_TRUE(r.ok());
        DEBUG_EXPECT_EQ(r.value().vertices.size(), size_t{1});  // 核心内容保住
        DEBUG_EXPECT_EQ(r.value().vertex_deforms.size(), size_t{1});
        DEBUG_EXPECT_EQ(r.value().bones.size(), size_t{0});
        DEBUG_EXPECT_EQ(r.value().bone_count, uint32_t{0});
    }
    bool stop_a = false;
    for (const auto& w : wars) {
        if (w.find("尾部块（骨骼") != std::string::npos) stop_a = true;
    }
    DEBUG_EXPECT_TRUE(stop_a);  // D5：_war 后停走（不升级为整体失败）

    // ── D5-b：未知 morph 类型（偏移数 > 0）→ 同样停走不判失败 ──
    wars.clear();
    {
        std::vector<uint8_t> b;
        pmx_head(b);
        put_i32(b, 1);
        pmx_one_vertex_bdef1(b);
        pmx_empty_core_counts(b);
        put_i32(b, 0);   // 骨骼计数 0
        put_i32(b, 1);   // morph 计数 1
        put_i32(b, 0);   // morph 名 local 空
        put_i32(b, 0);   // morph 名 universal 空
        b.push_back(0);  // panel
        b.push_back(99); // 未知 morph 类型 99
        put_i32(b, 1);   // 偏移数 1（>0 才进入类型分派，与 r1 一致）
        const fs::path bad_morph = runtime_root() / "bad_morph.pmx";
        write_bin(bad_morph, b);
        auto r = engine::asset::parse_pmx(to_u8(bad_morph));
        DEBUG_ASSERT_TRUE(r.ok());  // 尾部块失败不升级为整体失败（D5）
        DEBUG_EXPECT_EQ(r.value().morphs.size(), size_t{0});
        DEBUG_EXPECT_EQ(r.value().morph_count, uint32_t{0});
        DEBUG_EXPECT_EQ(r.value().vertices.size(), size_t{1});
    }
    bool stop_b = false;
    for (const auto& w : wars) {
        if (w.find("尾部块（骨骼") != std::string::npos) stop_b = true;
    }
    DEBUG_EXPECT_TRUE(stop_b);

    // ── D5-c：未知 morph 类型 + 偏移数 0 → 与 r1 相同的静默通过（不停走）──
    wars.clear();
    {
        std::vector<uint8_t> b;
        pmx_head(b);
        put_i32(b, 1);
        pmx_one_vertex_bdef1(b);
        pmx_empty_core_counts(b);
        put_i32(b, 0);   // 骨骼计数 0
        put_i32(b, 1);   // morph 计数 1
        put_i32(b, 0);   // morph 名 local 空
        put_i32(b, 0);   // morph 名 universal 空
        b.push_back(0);  // panel
        b.push_back(99); // 未知类型（但偏移数为 0 ⇒ 原版不进入分派）
        put_i32(b, 0);   // 偏移数 0
        put_i32(b, 0);   // 显示帧计数 0
        put_i32(b, 0);   // 刚体计数 0
        put_i32(b, 0);   // 关节计数 0（2.0 无软体块）⇒ 恰好走到 EOF
        const fs::path silent = runtime_root() / "unknown_morph_zero.pmx";
        write_bin(silent, b);
        auto r = engine::asset::parse_pmx(to_u8(silent));
        DEBUG_ASSERT_TRUE(r.ok());
        // 与 r1 一样不报错不停走；该条目字段已完整读入 ⇒ 如实入库（type 原样
        // 保留 99、偏移为空），*_count 仍与容器 size() 一致
        DEBUG_EXPECT_EQ(r.value().morphs.size(), size_t{1});
        DEBUG_EXPECT_EQ(r.value().morph_count, uint32_t{1});
        DEBUG_EXPECT_EQ(r.value().morphs[0].type, uint8_t{99});
        DEBUG_EXPECT_TRUE(r.value().morphs[0].vertex_offsets.empty());
        DEBUG_EXPECT_TRUE(r.value().morphs[0].group_offsets.empty());
        DEBUG_EXPECT_EQ(r.value().vertices.size(), size_t{1});
    }
    for (const auto& w : wars) {  // 静默通过：不应产生任何尾部块停走警告
        DEBUG_EXPECT_TRUE(w.find("尾部块（骨骼") == std::string::npos);
    }
    // 回调还原由 war_capture_guard_t 析构负责
}

// ==============================================================================
// ⑳ stl.format_and_route（2 期 T1 D4/D5：STL 进枚举末位 + dispatcher 路由 + 缓存）
// ==============================================================================
DEBUG_TEST(stl, format_and_route) {
    // ── 枚举与扩展名推断（from_extension 大小写不敏感，与既有口径一致）──
    DEBUG_EXPECT_TRUE(engine::asset::from_extension(".stl") == modelFormat::stl);
    DEBUG_EXPECT_TRUE(engine::asset::from_extension("stl") == modelFormat::stl);
    DEBUG_EXPECT_TRUE(engine::asset::from_extension(".STL") == modelFormat::stl);
    DEBUG_EXPECT_TRUE(engine::asset::from_extension(".Stl") == modelFormat::stl);
    DEBUG_EXPECT_TRUE(engine::asset::to_string(modelFormat::stl) == "stl");
    // 追加末位不改既有值：stl 排在 pmx 之后（D5）
    DEBUG_EXPECT_GT(static_cast<uint32_t>(modelFormat::stl),
                    static_cast<uint32_t>(modelFormat::pmx));
    // 未登记后缀仍 → unknown（回归不变）
    DEBUG_EXPECT_TRUE(engine::asset::from_extension(".ply") == modelFormat::unknown);

    modelDispatcher d(0);  // 0 = 预算不限制

    // ── dispatcher 按扩展名路由 stl（unknown → 推断 → stlModel）──
    auto r1 = d.acquire(robot_stl_u8(), modelFormat::unknown);
    DEBUG_ASSERT_TRUE(r1.ok());
    model* m1 = r1.value();
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(m1->format()),
                    static_cast<uint32_t>(modelFormat::stl));
    auto* as_stl = dynamic_cast<stlModel*>(m1);  // 路由确实产出 stlModel
    DEBUG_ASSERT_TRUE(as_stl != nullptr);

    // 内容事实：自有样本 72 面（6 个长方体 × 12 三角面）、三角汤不去重 ⇒ 216 顶点
    const stlDocument& doc = as_stl->document();
    DEBUG_EXPECT_FALSE(doc.indices.empty());         // document() 非空
    DEBUG_EXPECT_EQ(doc.triangle_count(), size_t{72});
    DEBUG_EXPECT_EQ(doc.vertex_count(), size_t{216});
    DEBUG_EXPECT_EQ(doc.indices.size(), size_t{216});
    DEBUG_EXPECT_EQ(doc.position.size(), size_t{216 * 3});
    DEBUG_EXPECT_EQ(doc.normal.size(), doc.position.size());
    DEBUG_EXPECT_EQ(doc.indices[0], uint32_t{0});    // 顺序索引
    DEBUG_EXPECT_EQ(doc.indices[1], uint32_t{1});
    DEBUG_EXPECT_EQ(doc.indices[2], uint32_t{2});
    // byte_size = position/normal（各 ×4 字节）+ indices（×4 字节），非 capacity
    // 手算钉死：216 顶点 × 3 分量 × 4 字节 × 2（位置+法线） + 216 索引 × 4 = 6048
    DEBUG_EXPECT_GT(m1->byte_size(), size_t{0});
    DEBUG_EXPECT_EQ(m1->byte_size(), size_t{6048});
    DEBUG_EXPECT_EQ(m1->byte_size(), doc.position.size() * sizeof(float) +
                                         doc.normal.size() * sizeof(float) +
                                         doc.indices.size() * sizeof(uint32_t));

    // ── 同 key 二次 acquire 命中缓存（同指针；loads 只增 1、hits 增 1）──
    auto r2 = d.acquire(robot_stl_u8(), modelFormat::stl);  // 显式格式同 key
    DEBUG_ASSERT_TRUE(r2.ok());
    DEBUG_EXPECT_TRUE(r2.value() == m1);
    modelCacheStats s = d.stats();
    DEBUG_EXPECT_EQ(s.loads, uint64_t{1});
    DEBUG_EXPECT_EQ(s.hits, uint64_t{1});
    DEBUG_EXPECT_EQ(s.entries, size_t{1});
    DEBUG_EXPECT_EQ(s.bytes, m1->byte_size());

    // ── .stl 与同名其他扩展名互不命中（格式维度进缓存 key）──
    // 运行期造一对同 stem 样本（dual.stl / dual.obj，均在 exe 旁 _t6_runtime 内，
    // 仓库零写入）：同路径不同格式 = 两个条目、两个实例
    reset_runtime_dir();
    const fs::path dual_stl = runtime_root() / "dual.stl";
    const fs::path dual_obj = runtime_root() / "dual.obj";
    fs::copy_file(models_root() / "robot.stl", dual_stl,
                  fs::copy_options::overwrite_existing);
    write_text(dual_obj, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    const std::string dual_stl_u8 = to_u8(dual_stl);
    const std::string dual_obj_u8 = to_u8(dual_obj);

    auto rs = d.acquire(dual_stl_u8, modelFormat::unknown);  // → stl
    auto ro = d.acquire(dual_obj_u8, modelFormat::unknown);  // → obj
    DEBUG_ASSERT_TRUE(rs.ok());
    DEBUG_ASSERT_TRUE(ro.ok());
    DEBUG_EXPECT_FALSE(rs.value() == ro.value());  // 不同实例（格式维度不同 key）
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(rs.value()->format()),
                    static_cast<uint32_t>(modelFormat::stl));
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(ro.value()->format()),
                    static_cast<uint32_t>(modelFormat::obj));
    DEBUG_EXPECT_TRUE(dynamic_cast<stlModel*>(rs.value()) != nullptr);
    DEBUG_EXPECT_TRUE(dynamic_cast<objModel*>(ro.value()) != nullptr);
    s = d.stats();
    DEBUG_EXPECT_EQ(s.entries, size_t{3});  // robot.stl + dual.stl + dual.obj
    // 显式格式入参不会跨格式命中同路径条目：以 obj 格式借 dual.stl → 独立条目
    auto rmix = d.acquire(dual_stl_u8, modelFormat::obj);
    DEBUG_ASSERT_TRUE(rmix.ok());  // OBJ 宽容解析：STL 文本 → 成功的空文档
    DEBUG_EXPECT_FALSE(rmix.value() == rs.value());  // 未命中 stl 条目
    DEBUG_EXPECT_EQ(static_cast<uint32_t>(rmix.value()->format()),
                    static_cast<uint32_t>(modelFormat::obj));
    DEBUG_EXPECT_EQ(d.stats().entries, size_t{4});
    DEBUG_EXPECT_TRUE(d.release(rmix.value()).ok());
    DEBUG_EXPECT_TRUE(d.unload(dual_stl_u8, modelFormat::obj).ok());  // 只移除 obj 那一条
    DEBUG_EXPECT_EQ(d.stats().entries, size_t{3});  // stl 条目仍在

    // ── release 后 unload → not_found（配对契约与移除口径）──
    DEBUG_EXPECT_TRUE(d.release(ro.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(rs.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(r2.value()).ok());
    DEBUG_EXPECT_TRUE(d.release(m1).ok());
    DEBUG_EXPECT_TRUE(d.unload(robot_stl_u8(), modelFormat::stl).ok());
    DEBUG_EXPECT_TRUE(d.unload(dual_stl_u8, modelFormat::stl).ok());
    DEBUG_EXPECT_TRUE(d.unload(dual_obj_u8, modelFormat::obj).ok());
    DEBUG_EXPECT_EQ(d.stats().entries, size_t{0});

    // unload 已移除的同 key → not_found
    auto e1 = d.unload(robot_stl_u8(), modelFormat::stl);
    DEBUG_EXPECT_FALSE(e1.ok());
    DEBUG_EXPECT_TRUE(e1.error() == mylib::error_code::not_found);
    // 释放被移除的旧指针 → not_found（只反查表，不解引用）
    auto e2 = d.release(m1);
    DEBUG_EXPECT_FALSE(e2.ok());
    DEBUG_EXPECT_TRUE(e2.error() == mylib::error_code::not_found);

    // ── 不存在路径 → not_found（第 5 级；stl 路由不特判目录）──
    auto e3 = d.acquire(to_u8(models_root() / "definitely_missing.stl"),
                        modelFormat::unknown);
    DEBUG_EXPECT_FALSE(e3.ok());
    DEBUG_EXPECT_TRUE(e3.error() == mylib::error_code::not_found);
}

// ==============================================================================
// ⑳ stl.legacy_compat_layer（1 期 stl_model 兼容封装：接口零变化、行为一致）
// ==============================================================================
DEBUG_TEST(stl, legacy_compat_layer) {
    // 解析入口直调：失败带 message、不抛异常
    auto bad = engine::asset::parse_stl(to_u8(models_root() / "nope.stl"));
    DEBUG_EXPECT_FALSE(bad.ok());
    DEBUG_EXPECT_FALSE(bad.message().empty());
    auto empty_path = engine::asset::parse_stl("");
    DEBUG_EXPECT_FALSE(empty_path.ok());
    DEBUG_EXPECT_TRUE(empty_path.error() == mylib::error_code::invalid_argument);

    // 兼容层：load() 转调 parse_stl，行为与 1 期一致
    engine::asset::stl_model legacy;
    DEBUG_EXPECT_TRUE(legacy.empty());  // 初始为空
    std::string err;
    DEBUG_ASSERT_TRUE(legacy.load(robot_stl_u8(), &err));
    DEBUG_EXPECT_TRUE(err.empty());
    DEBUG_EXPECT_FALSE(legacy.empty());
    DEBUG_EXPECT_EQ(legacy.triangle_count(), size_t{72});   // 72 面
    DEBUG_EXPECT_EQ(legacy.vertex_count(), size_t{216});    // = 面数 × 3
    DEBUG_EXPECT_EQ(legacy.triangles.size(), legacy.triangle_count());
    DEBUG_EXPECT_TRUE(legacy.source_path == robot_stl_u8());  // 成功回填路径

    // 兼容层与正式层内容一致（同一 TU 的两代接口面向同一份解析结果）
    auto doc = engine::asset::parse_stl(robot_stl_u8());
    DEBUG_ASSERT_TRUE(doc.ok());
    DEBUG_EXPECT_EQ(doc.value().triangle_count(), legacy.triangle_count());
    float lmin[3], lmax[3], dmin[3], dmax[3];
    legacy.compute_bounds(lmin, lmax);
    doc.value().compute_bounds(dmin, dmax);
    for (int i = 0; i < 3; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(lmin[i], dmin[i], 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(lmax[i], dmax[i], 1e-6f);
    }
    // 逐面对齐：第 0 面三个顶点与文档前三顶点一致
    for (int v = 0; v < 3; ++v) {
        for (int k = 0; k < 3; ++k) {
            DEBUG_EXPECT_FLOAT_EQ(legacy.triangles[0].vertex[v][k],
                                  doc.value().position[static_cast<size_t>(v * 3 + k)],
                                  1e-6f);
        }
    }

    // 失败路径：接口不变（返回 false + error 文案，不抛）
    engine::asset::stl_model bad_legacy;
    std::string bad_err;
    DEBUG_EXPECT_FALSE(bad_legacy.load(to_u8(models_root() / "nope.stl"), &bad_err));
    DEBUG_EXPECT_FALSE(bad_err.empty());
    DEBUG_EXPECT_TRUE(bad_legacy.empty());

    // 空模型包围盒写全 0（1 期口径不变）
    float zmin[3], zmax[3];
    bad_legacy.compute_bounds(zmin, zmax);
    for (int i = 0; i < 3; ++i) {
        DEBUG_EXPECT_FLOAT_EQ(zmin[i], 0.0f, 1e-6f);
        DEBUG_EXPECT_FLOAT_EQ(zmax[i], 0.0f, 1e-6f);
    }
}

// ==============================================================================
// main
// ==============================================================================
int main(int argc, char** argv) {
    // fixture 前置核验：exe 旁 res/models 必须在位（D15 复制规则消费口径），
    // 缺失即失败退出并给出可定位信息（勿静默真空跑）
    if (!fs::exists(models_root() / "cube.obj") ||
        !fs::exists(models_root() / "minimal.gltf") ||
        !fs::exists(models_root() / "minimal.bin") ||
        !fs::exists(models_root() / "robot.stl")) {
        std::printf("[FATAL] fixture 缺失：exe 旁 res/models/{cube.obj, minimal.gltf, "
                    "minimal.bin, robot.stl} 未就位（D15 复制规则）：\n  %s\n",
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
