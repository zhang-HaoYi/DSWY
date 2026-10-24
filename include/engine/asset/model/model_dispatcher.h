#pragma once

// ==============================================================================
// engine/asset/model/model_dispatcher.h —— 模型分发器（懒加载 + 共享缓存）（T4）
//
// 模块用途：
//   · 定义 `engine::asset::modelDispatcher`：3D 模型的**实例级分发器**——
//     上层持 `std::shared_ptr<modelDispatcher>`（计划 D8：engine 内无全局状态），
//     调用方传入「模型路径 + 模型格式」，分发器以**懒加载 + 共享缓存**让多个
//     外部实例共享同一份实际模型：同 key 首次 acquire 触发解析装载，之后命中
//     直接复用同一 `model*`。缓存是模型的**唯一 owner**（内部 `unique_ptr`），
//     对外只发**非拥有裸指针**（D2/D3）。
//   · 同时定义观测面 `modelCacheStats`（hits/misses/loads/load_failures/
//     evictions_lru/evictions_explicit/entries/bytes/borrowed——**弱一致观测面**，
//     见「线程口径」）。
//   · 内部三件套：缓存 key =（规范化路径，modelFormat）（D10，规范化三步见下）、
//     借出记账（条目级 borrow，配对契约见下）、LRU + 字节预算（borrow==0 才可
//     淘汰，`enforce_budget()` 两检查点，计划 §5.4）。
//
// 语义要点：
//   · 【缓存 key 与路径规范化（计划 §5.1）】规范化三步：① 分隔符归一
//     （`\` → `/`）；② `lexically_normal()` 消 `.`/`..`/重复分隔符；③ 相对路径
//     基于**当前工作目录**绝对化（经 `file/path.hpp` 口径）——每次 acquire
//     **现场计算，不缓存 cwd 快照**，中途 chdir 后同名相对路径视为不同 key。
//     **路径大小写不归一**（Linux 大小写敏感，归一会误并不同文件；Windows 上
//     同文件不同大小写 = 两个条目）；与之相对，**扩展名推断大小写不敏感**
//     （`.GLTF`/`.Gltf` → gltf）——两者是两回事，互不影响。`format==unknown`
//     时先经 `from_extension` 推断，**推断结果即 key 的格式半区**；显式传入格式
//     时不做内容探测。**key 以 acquire 入参（推断后）为准**。
//   · 【懒加载时序（计划 §5.2）】命中 → `borrow++`、`hits++`、touch LRU →
//     返回前 `enforce_budget()`；未命中 → `misses++` → 内部路由表（D7：编译期
//     固定 switch，gltf/glb → parse_gltf、obj → parse_obj、pmx → parse_pmx /
//     parse_pmx_group（目录组，D14）；fbx/dae 无 loader，§5.6 第 4 级已挡）→
//     **锁内**解析 → 成功：入表、`loads++`、`borrow++`、`enforce_budget()`；
//     失败：`load_failures++`、不入缓存、**不执行** enforce_budget（条目集未变）。
//     加载失败或 unsupported 一律不产生半成品指针、不占缓存位。
//   · 【借出计数与失效口径（计划 §5.3，逐字）】
//       - `borrow` 是**条目级未归还借出数**，不区分调用方身份；`release` 只按
//         裸指针反查条目减计数，**不校验调用方身份**（裸指针无法验证，属调用方契约）。
//       - **配对契约：每次 `acquire` 成功必须恰好配对一次 `release`**；同一
//         `model*` 可被同一或不同组件多次借出（`borrow` 累加）。
//       - **受保证的有效区间：`acquire` 成功返回后，到「使该条目 `borrow` 归零的
//         那次 `release`」之前。** 该区间内 `borrow>0`，LRU 不会淘汰它；多次借出时，
//         **最后一次 `release` 使指针立即失效**，此前各次 release 后指针仍有效。
//       - 下列事件使**全部或对应**已发指针**立即失效**（不得继续解引用）：
//           1. `borrow` 归零的那次 `release`（再次使用须重新 `acquire`）；
//           2. `unload` / `clear` / 分发器析构（强制移除，**含 borrow>0 条目**，
//              打 `_war` 提示越界借出）；
//           3. LRU 淘汰——**仅可能发生在 borrow==0 的条目上**，故违约持有
//              （borrow 归零后继续用）才可能踩中。
//       - 结论口径：**跨帧/跨系统持有必须重新 `acquire`，不要缓存裸指针。**
//   · 【LRU、预算与 byte_size（计划 §5.4）】`enforce_budget()` 检查点二：①
//     `acquire` 成功返回前（无论命中与否）；② `set_budget` 缩小预算后立即
//     （**0=不限制 → 有限预算同样视为缩小**，消除「缩小后长期不生效」的边界）。
//     行为：从 LRU 尾部淘汰 `borrow==0` 的最久未用条目直至 `total_bytes ≤ budget`；
//     无可淘汰条目时保留超预算状态并打 `_war`（不阻断）；`budget==0` 表示不限制。
//     `stats.bytes` = 各条目 `byte_size()` 之和（计量公式见 model.h/派生类，§5.4）。
//   · 【pmx 特例（D14）】`format==pmx` 时路径**可以是目录**：目录 → `parse_pmx_group`
//     装配模型组（组 = 一个缓存条目）；文件 → `parse_pmx` 出单模型。存在性检查
//     因此对 pmx 接受目录；目录不存在 → `not_found`；目录存在但无任何 `.pmx`
//     或全部成员失败 → `unavailable`（原样透传 D14）。
//   · 【错误检查顺序（计划 §5.6，逐级短路）】① path 空 → invalid_argument；
//     ② format 超出枚举范围 → unsupported；③ format==unknown 且扩展名推断失败 →
//     unsupported；④ fbx/dae（r1 占位）→ unsupported（**先于任何文件系统检查**）；
//     ⑤ 文件（或 pmx 目录）不存在 → not_found；⑥ 解析失败（含解析器内部异常）→
//     unavailable。message 要点见手册 §5.6 错误码表。
//   · 【异常安全（计划 §5.8】acquire 锁内加载阶段整体 try/catch：`const
//     std::exception&` → unavailable（e.what()）、`...` → unavailable（「模型解析
//     发生未知异常」），异常不外泄出公开接口；release/clear 成功路径只做
//     减计数/erase/容器析构，不做可能失败的分配。**例外（q4 Q4-2 披露）**：
//     unload 成功路径必经 key 规范化分配（加锁前，异常经兜底 catch 转
//     unavailable）；分配披露以手册 §5.8 为准。
//
// 线程口径（计划 §5.5，D9）：单 `std::mutex`——查表、改表、借出记账、LRU 触碰、
//   **加载解析**全部锁内；同 key 并发首载**成功场景** = 恰好加载一次（后到者锁内
//   命中）。**失败场景**（D4 限定）：失败不缓存负结果，并发同 key 首载失败时后到
//   线程锁内**重新尝试加载**（`load_failures` 可多次）。计数器为
//   `std::atomic<uint64_t>`（relaxed）。**`stats()` 是弱一致观测面**：计数器无锁
//   读 + 表项锁内读，二者可能来自不同时刻，不保证同一瞬间快照，只用于观测与
//   趋势断言。**推论：加载期间其他线程的 acquire/release 被阻塞；本分发器定位
//   是「资源装配期/非实时路径」，不承诺实时性；实时渲染线程内禁止调用。**
//
// API 口径：操作类返回 `mylib::result`（`acquire` → `result<model*>`、
//   `release`/`unload` → `result<void>`）；谓词/查询返回裸值（`clear` → size_t、
//   `stats` → modelCacheStats 裸值、`set_budget` 无返回）；公开接口不抛异常。
//   `clear`/`stats`/`set_budget` 为 noexcept——`std::mutex::lock` 理论可抛
//   `std::system_error`，按 **terminate 口径**接受（§5.8，手册注明）。
//   非拷贝非移动（对齐 world 先例）。头依赖 = `mylib/result.hpp` + 标准库
//   `<atomic>/<cstddef>/<cstdint>/<list>/<memory>/<mutex>/<string>/<string_view>/
//   <unordered_map>` 与 `model`、`modelFormat` **前置声明**（cacheEntry 头内完整
//   定义：`unique_ptr<model>` 允许不完整类型；`modelDispatcher` 析构在 `.cpp`
//   model 完整后定义，计划 §3）——**零 rhi 依赖**（D11）。
// ==============================================================================

#include "../../../mylib/result.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace engine::asset {

class model;                       // 前置声明（定义在 model.h；本头不 include 它，计划 §3）
enum class modelFormat : uint32_t; // 前置声明（定义在 model_format.h，固定底层类型）

/// 缓存观测面（★ 弱一致观测面：计数器与表项快照可能来自不同时刻，见 §5.5）
struct modelCacheStats {
    uint64_t hits;               ///< acquire 命中缓存次数
    uint64_t misses;             ///< acquire 未命中次数
    uint64_t loads;              ///< 加载成功并入缓存次数
    uint64_t load_failures;      ///< 加载失败次数（含并发重试，见 §5.5）
    uint64_t evictions_lru;      ///< LRU 淘汰次数
    uint64_t evictions_explicit; ///< 显式 unload/clear 移除条目数
    size_t   entries;            ///< 当前缓存条目数
    size_t   bytes;              ///< 当前缓存字节总量（= 各条目 byte_size() 之和）
    size_t   borrowed;           ///< 当前借出>0 的条目数
};

/// 模型分发器：懒加载 + 共享缓存，对外只发非拥有裸指针（非拷贝非移动）
class modelDispatcher final {
public:
    /// 预算字节数，默认 512 MiB；0 = 不限制（LRU 不淘汰）
    explicit modelDispatcher(size_t budget_bytes = 512ull * 1024 * 1024);

    /// 清空缓存（含 borrow>0 条目，打 _war）；所有已发指针立即失效
    ~modelDispatcher();

    modelDispatcher(const modelDispatcher&) = delete;   // 对齐 world「非拷贝非移动」
    modelDispatcher& operator=(const modelDispatcher&) = delete;
    modelDispatcher(modelDispatcher&&) = delete;
    modelDispatcher& operator=(modelDispatcher&&) = delete;

    /// 懒加载：命中→借出+1；未命中→锁内按 format 路由 loader 解析，成功入缓存后借出+1。
    /// 配对契约：每次 acquire 成功必须恰好配对一次 release（见头注 §5.3 逐字口径）。
    /// 错误检查顺序 §5.6 逐级短路；公开接口不抛异常（§5.8 锁内 try/catch）。
    mylib::result<model*> acquire(std::string_view path, modelFormat format);

    /// 借出归还：按裸指针反查条目减计数；不校验调用方身份（只反查表，不解引用）。
    /// borrow==0 或条目已移除 → not_found；nullptr → null_pointer。
    mylib::result<void> release(model* m);

    /// 显式移除：无视借出直接移除（已发指针立即失效，borrow>0 时打 _war）；
    /// 不在缓存 → not_found。参数校验同 acquire 的 1–4 级（空路径/非法格式等）。
    mylib::result<void> unload(std::string_view path, modelFormat format);

    /// 全清（含借出>0 条目，同 unload 口径并打 _war）；返回移除条目数
    size_t clear() noexcept;

    /// 调整预算：缩小时**立即**执行一次 enforce_budget()（淘汰 borrow==0 的超额项）；
    /// 扩大无动作。
    void set_budget(size_t budget_bytes) noexcept;

    /// 弱一致观测面：计数无锁读 + 表项锁内读（不保证同一瞬间快照，§5.5）
    modelCacheStats stats() const noexcept;

private:
    /// 缓存 key =（规范化路径，格式）；路径大小写不归一（§5.1）
    struct cacheKey {
        std::string path;      ///< 规范化后的 UTF-8 绝对路径（'\'+归一 + lexically_normal + cwd 绝对化）
        modelFormat format;    ///< 格式半区（unknown 已于查表前推断掉）

        bool operator==(const cacheKey& other) const noexcept {
            return format == other.format && path == other.path;
        }
    };

    struct cacheKeyHash {
        size_t operator()(const cacheKey& key) const noexcept;
    };

    /// 缓存条目（头内完整定义，不走 PIMPL，计划 §3）：分发器私有实现细节
    struct cacheEntry {
        std::unique_ptr<model> content;        ///< 唯一 owner（允许 model 不完整；析构在 .cpp）
        std::string path;                      ///< 规范化路径（= key.path，日志/告警用）
        modelFormat format;                    ///< 格式（= key.format）
        size_t borrow = 0;                     ///< 条目级未归还借出数（§5.3 配对契约的记账）
        std::list<cacheKey>::iterator lru_it;  ///< LRU 链位置（list 迭代器稳定；splice 触碰）
    };

    /// 淘汰至 ≤ 预算（检查点：acquire 成功返回前 + set_budget 缩小立即，§5.4）；
    /// 调用方必须已持锁。
    void enforce_budget() noexcept;

    /// 从表中移除条目并同步 LRU 链与字节总量；调用方必须已持锁
    void erase_entry(std::unordered_map<cacheKey, cacheEntry, cacheKeyHash>::iterator it) noexcept;

    mutable std::mutex mutex_;                                    ///< 单锁（D9：加载也在锁内）
    std::unordered_map<cacheKey, cacheEntry, cacheKeyHash> table_; ///< 缓存表
    std::list<cacheKey> lru_;                                     ///< LRU 序：front=最近用，back=淘汰候选
    size_t budget_;                                               ///< 预算字节（0 = 不限制）
    size_t total_bytes_;                                          ///< Σ 各条目 byte_size()（内容只读 ⇒ 恒等于和）

    // 计数器（std::atomic，relaxed；§5.5 弱一致观测面的计数半区）
    std::atomic<uint64_t> hits_{0};
    std::atomic<uint64_t> misses_{0};
    std::atomic<uint64_t> loads_{0};
    std::atomic<uint64_t> load_failures_{0};
    std::atomic<uint64_t> evictions_lru_{0};
    std::atomic<uint64_t> evictions_explicit_{0};
};

} // namespace engine::asset
