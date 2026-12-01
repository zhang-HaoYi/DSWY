# model_dispatcher 开发手册

> 模块文件：`include/engine/asset/model/model_dispatcher.h` + `src/engine/asset/model/model_dispatcher.cpp`
> 职责：定义 `engine::asset::modelDispatcher`（**懒加载 + 共享缓存**的模型分发器）与观测面 `engine::asset::modelCacheStats`——对外只发**非拥有裸指针**，缓存以 `unique_ptr` 持有模型唯一实例，多外部实例经同一分发器共享同一份实际模型（D2/D8）；单 mutex 锁内含加载（D9）、借出记账 + LRU + 字节预算（D5）、编译期固定路由表（D7）、弱一致观测（§5.5）。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model.md](./model.md)（基类与失效铺垫）、[./model_format.md](./model_format.md)（`modelFormat` 与 `from_extension`）、[./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) / [./pmx_model.md](./pmx_model.md) / [./stl_model.md](./stl_model.md)（四条 loader 通路与禁重入）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类结构与状态](#3-类结构与状态)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T4 与 §10 第四轮 D12–D16）](#6-验收点对照计划-8-t4-与-10-第四轮-d12d16)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model.md](./model.md) | 基类 `model`（格式 + 位置，非拷贝非移动） | 本模块缓存其派生实例的唯一 owner；`release` 按裸指针身份反查条目 |
| [./model_format.md](./model_format.md) | 格式枚举 + `from_extension` | 缓存 key 的格式半区；`format==unknown` 的推断入口 |
| [./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) / [./pmx_model.md](./pmx_model.md) / [./stl_model.md](./stl_model.md) | 四条格式解析通路（T3 交付三条；stl 为 2 期 T1 新增） | 本模块 loader 在**锁内**调用 `parse_gltf`/`parse_obj`/`parse_pmx`/`parse_pmx_group`/`parse_stl` 并构造派生类；**loader 禁止回调本模块公开接口** |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

**分工边界（计划 §2、D2/D6/D7/D8/D11）：**

1. **缓存是模型唯一 owner，对外只发非拥有裸指针**：调用方拿到 `model*` 后按 `format()` + `dynamic_cast` 向下转型取格式内容；指针的**有效区间与失效条件完全由本模块口径决定**（§5.3 逐字）。
2. **分发器实例被上层以 `shared_ptr` 持有**（D8）：engine 内无全局状态、无单例；**跨分发器实例不共享**（同 key 在两个分发器各自加载一份，§5.7）。
3. **路由表编译期固定**（D7）：`.cpp` 内 switch——`gltf/glb → parse_gltf → gltfModel`、`obj → parse_obj → objModel`、`pmx → parse_pmx → pmxModel` 或（目录）`parse_pmx_group → pmxGroupModel`（D14）、`stl → parse_stl → stlModel`（2 期 T1）；**fbx/dae 无 loader**，§5.6 第 4 级已挡（r2 扩展点，如实标注）。
4. **模型解析归 engine 自研**（D11）：本模块不 include、不复用任何 rhi 头；解析失败一律映射 `unavailable`（message 携带解析层详情）。
5. **不进 runtime 注册表**（§6 先例对照）：无全局条目、不发事件；`rhi/asset` 职责移交本层但代码零改动。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/model_dispatcher.h>
```

头文件内部引入：

```text
model_dispatcher.h
├── ../../../mylib/result.hpp          → mylib::result（acquire/release/unload 返回类型）
├── <atomic>/<cstddef>/<cstdint>/<list>/<memory>/<mutex>/
│   <string>/<string_view>/<unordered_map> → 状态成员与 API 签名
└── class model; enum class modelFormat : uint32_t;   ← **前置声明**（不 include model.h / model_format.h）

src/engine/asset/model/model_dispatcher.cpp（实现 TU）
├── engine/asset/model/model_dispatcher.h → 本头
├── engine/asset/model/model.h / model_format.h        → 完整类型（析构链 + 枚举值）
├── engine/asset/model/gltf_model.h / obj_model.h /
│   pmx_model.h / stl_model.h            → 四条 loader 通路（parse_* + 派生类构造）
├── file/path.hpp                        → get_current_path（§5.1 cwd 现场绝对化口径）
├── message/print.hpp                    → print(MES::_war/_err, ...)（仅本 TU 打日志）
└── <exception>/<filesystem>/<system_error>/<type_traits>/<utility>
```

| 依赖 | 用途 |
|---|---|
| `mylib/result.hpp` | 操作类返回（`result<model*>` / `result<void>`；E = 默认 `mylib::error_code`，枚举首项 0 满足 result 约定） |
| `model` / `modelFormat` 前置声明 | 计划 §3 硬约束：头不 include `model.h`；`cacheEntry::content` 为 `unique_ptr<model>`（**允许不完整类型**），`~modelDispatcher` 在 `.cpp`（model 完整后）定义 |
| `file/path.hpp` | `get_current_path()` → `std::filesystem::current_path()`（§5.1 第 ③ 步「经 file/path.hpp 口径」） |
| `message/print.hpp` | 错误日志 `print(MES::_war/_err, ...)`（§7.3 API 口径：日志只在实现 TU） |
| rhi / nlohmann / parser | **不需要**（零 rhi，D11；解析器各自在 T3 TU 内） |

编译标准 C++20。头源分离：`cacheKeyHash::operator()`、构造/析构、六个公开接口、`enforce_budget`/`erase_entry` 全部落 `.cpp`。

## 3. 类结构与状态

```cpp
namespace engine::asset {

struct modelCacheStats {          // 弱一致观测面（★ 计数与表项可能来自不同时刻）
    uint64_t hits;                // acquire 命中缓存次数
    uint64_t misses;              // acquire 未命中次数
    uint64_t loads;               // 加载成功并入缓存次数
    uint64_t load_failures;       // 加载失败次数（含并发重试，§5.5）
    uint64_t evictions_lru;       // LRU 淘汰次数
    uint64_t evictions_explicit;  // 显式 unload/clear 移除条目数
    size_t   entries;             // 当前缓存条目数
    size_t   bytes;               // 当前缓存字节总量（= 各条目 byte_size() 之和）
    size_t   borrowed;            // 当前借出>0 的**条目数**（不是借出次数之和）
};

class modelDispatcher final {
public:
    explicit modelDispatcher(size_t budget_bytes = 512ull * 1024 * 1024);  // 0 = 不限制
    ~modelDispatcher();                                  // 清空缓存；所有已发指针立即失效
    // 非拷贝非移动（对齐 world 先例）
    mylib::result<model*> acquire(std::string_view path, modelFormat format);
    mylib::result<void>   release(model* m);
    mylib::result<void>   unload(std::string_view path, modelFormat format);
    size_t                clear() noexcept;
    void                  set_budget(size_t budget_bytes) noexcept;
    modelCacheStats       stats() const noexcept;

private:
    struct cacheKey { std::string path; modelFormat format; bool operator==(…) const; };
    struct cacheKeyHash { size_t operator()(const cacheKey&) const noexcept; };
    struct cacheEntry {                  // 头内完整定义，不走 PIMPL（§3 理由见计划）
        std::unique_ptr<model> content;  // 唯一 owner（unique_ptr 允许 model 不完整）
        std::string path;                // 规范化路径（= key.path，日志用）
        modelFormat format;              // 格式（= key.format）
        size_t borrow = 0;               // 条目级未归还借出数（§5.3 记账）
        std::list<cacheKey>::iterator lru_it;  // LRU 链位置（list 迭代器稳定）
    };
    void enforce_budget() noexcept;      // 检查点见 §5.4；调用方必须已持锁
    void erase_entry(…iterator it) noexcept;  // 表 + LRU 链 + 字节总量三处同步移除

    mutable std::mutex mutex_;            // 单锁（D9：加载也在锁内）
    std::unordered_map<cacheKey, cacheEntry, cacheKeyHash> table_;
    std::list<cacheKey> lru_;            // front = 最近使用；back = 淘汰候选
    size_t budget_;                      // 预算字节（0 = 不限制）
    size_t total_bytes_;                 // Σ 各条目 byte_size()
    std::atomic<uint64_t> hits_, misses_, loads_, load_failures_,
        evictions_lru_, evictions_explicit_;   // relaxed（§5.5）
};

} // namespace engine::asset
```

| 成员 | 语义 | 可变性 |
|---|---|---|
| `table_` | 缓存表：key =（规范化路径，格式），D10 | 锁内可变 |
| `lru_` | LRU 序：touch = `splice` 到 front（O(1) 无分配）；淘汰从 back 取 | 锁内可变 |
| `budget_` | 字节预算；`0` = 不限制 | 锁内可变（`set_budget`） |
| `total_bytes_` | Σ 各条目 `byte_size()`——内容构造后只读 ⇒ 维护性增量恒等于和 | 锁内可变 |
| 六个计数器 | `std::atomic<uint64_t>`，relaxed | 任意线程可并发 `fetch_add` / `load` |

**`cacheKey` vs `cacheEntry`（两者不混）：** 前者是表的键（路径 + 格式值语义）；后者是表的值（含唯一 owner、借出记账与 LRU 链位置）。LRU 链存的是 `cacheKey` **值**，条目内回存链迭代器——`std::list` 迭代器在 splice/他处 erase 下稳定，`unordered_map` 重哈希不影响链；从链尾找淘汰对象时经 `table_.find(lru_.back())` O(1) 反查（**不**在条目里存 map 迭代器——重哈希会使其实效）。

## 4. API 参考

**API 口径总则（计划 §7.3）：** 操作类返回 `mylib::result`；谓词/查询返回裸值；公开接口不抛异常（§5.8）；错误日志走 `print(MES::_war/_err, ...)`（仅 `.cpp`）。

### 4.1 `explicit modelDispatcher(size_t budget_bytes = 512 MiB)`

| 项 | 口径 |
|---|---|
| 预算 | 默认 512 MiB；`0` = 不限制（LRU 不淘汰） |
| 副作用 | **不加载任何模型**（懒加载，§5.2；构造后全部计数器与表项为 0） |

### 4.2 `~modelDispatcher()`

清空缓存（**含 borrow>0 条目**，打 `_war` 提示越界借出）；所有已发指针立即失效（§5.3 事件 2）。析构定义在 `.cpp`（`model` 完整后），`unique_ptr<model>` 逐条析构内容；模型析构链全为 STL 析构，天然 noexcept。

### 4.3 `mylib::result<model*> acquire(std::string_view path, modelFormat format)`

| 项 | 口径 |
|---|---|
| 成功 | 借出 +1 并返回缓存内唯一 `model*`（同 key 恒同指针）；命中→`hits++`+touch LRU；未命中→`misses++`→锁内加载→成功 `loads++`、`borrow++`；**返回前必执行一次 `enforce_budget()`** |
| 失败错误码 | 见 §5.6 错误码表（六级逐级短路） |
| 配对契约 | **每次 acquire 成功必须恰好配对一次 release**（§5.3 逐字） |
| 异常 | 不抛：锁内加载整体 try/catch（`std::exception` → unavailable 带 `e.what()`；`...` → unavailable「模型解析发生未知异常」） |
| 线程 | 全程单锁（含加载）；并发同 key 首载成功 = 恰好一次（§5.5） |

### 4.4 `mylib::result<void> release(model* m)`

| 项 | 口径 |
|---|---|
| 成功 | 借出 −1（**不校验调用方身份**；只按裸指针身份反查表，**不解引用** `m`） |
| 失败错误码 | `nullptr → null_pointer`（「归还的模型指针为空」）；反查无条目 → `not_found`（「指针无对应缓存条目」+ `_war`）；`borrow==0` → `not_found`（「无未归还借出」+ `_war`） |
| 语义 | 归零即 §5.3 事件 1：已发指针立即失效（此前各次 release 后仍有效） |

### 4.5 `mylib::result<void> unload(std::string_view path, modelFormat format)`

参数校验同 `acquire` 的 §5.6 1–4 级；随后按 key 查表——不在缓存 → `not_found`（「目标模型不在缓存」）；在则**无视借出强制移除**（`borrow>0` 打 `_war`，已发指针立即失效），`evictions_explicit++`。

### 4.6 `size_t clear() noexcept`

全清（含借出>0 条目，同 `unload` 口径逐条 `_war`）；返回移除条目数；`evictions_explicit += n`。noexcept：锁理论可抛 `std::system_error`，按 **terminate 口径**接受（§5.8，与仓库其他 noexcept 口径一致）。

### 4.7 `void set_budget(size_t budget_bytes) noexcept`

缩小预算后**立即**执行一次 `enforce_budget()`（§5.4 检查点 ②）；扩大无动作。**边界：`0` = 不限制 ⇒ 从「不限制」切到有限预算同样视为缩小、立即 enforce**（冒烟实测钉死，见 §5.4）。noexcept terminate 口径同 §4.6。

### 4.8 `modelCacheStats stats() const noexcept`

**弱一致观测面**：计数器无锁读（relaxed）+ 表项锁内读（entries/bytes/borrowed），二者可能来自不同时刻——**不保证**表项与计数器是同一瞬间快照；只用于观测与测试趋势断言（§5.5 逐字口径）。并发场景只断言不撕裂、不崩溃。noexcept terminate 口径同 §4.6。

## 5. 行为详解

### 5.1 缓存 key 与路径规范化（计划 §5.1，两条边界并排写明）

规范化三步（每次 `acquire`/`unload` **现场计算，不缓存 cwd 快照**）：

```text
① 通用分隔符归一：`\` → `/`（字节级，UTF-8 安全）
② lexically_normal()：消 `.` / `..` / 重复分隔符
③ 相对路径基于**当前工作目录**绝对化（file::get_current_path() 口径）；已绝对路径直接用
④ 回存 key 时经 fs::path::u8string() 还原 UTF-8（宽路径往返无损，中文路径安全）
```

| 边界 | 口径 | 后果 |
|---|---|---|
| **cwd 边界** | 相对路径每次现场绝对化，**不缓存 cwd 快照** | 调用方中途 `chdir` 后，同名相对路径视为**不同 key**（两个条目） |
| **路径大小写不归一** | 跨平台保守（Linux 大小写敏感，归一会误并不同文件） | Windows 上同文件不同大小写的两次 acquire = **两个条目**（各自加载一份，冒烟钉死） |
| **扩展名推断大小写不敏感** | `from_extension` 先 ASCII 转小写再查表（`.GLTF`/`.Gltf` → gltf） | 与「路径大小写不归一」**是两回事**，互不影响 |

- key =（规范化路径，`modelFormat`）；`format==unknown` 时先经 `from_extension(扩展名)` 推断，**推断结果即 key 的格式半区**；显式传入格式时不做内容探测。
- **key 以 acquire 入参（推断后）为准**。⚠️ 边界：`gltfModel` 的 `format()` 由**路径扩展名**推断（`.glb` → glb，其余 → gltf）——显式入参（如 `glb`）与扩展名（`.gltf`）不一致时，**缓存 key 与条目 `format` 用入参值，而 `m->format()` 报扩展名推断值**，二者可能不同；调用方以 key 口径（即自己传入的格式）为准（gltf_model 同款注明，T3 计划外决策⑤）。

### 5.2 懒加载时序（计划 §5.2，含禁重入）

```text
acquire(path, fmt)
 ├─ §5.6 第 1–4 级参数校验（空路径/超枚举/unknown 推断失败/fbx·dae——均无状态，先于加锁）
 ├─ 规范化 key（现场计算）
 └─ 加锁（D9：单 mutex，含加载）
     ├─ 命中：borrow++ → hits++ → touch LRU（splice 到 front）→ enforce_budget() → 返回裸指针
     └─ 未命中：misses++
         ├─ §5.6 第 5 级存在性（pmx 接受目录）→ 不存在：not_found（不计 load_failures）
         └─ §5.6 第 6 级：锁内 loader（try/catch，§5.8）
             ├─ 成功：入表（unique_ptr 接管）→ loads++ → borrow++ → enforce_budget() → 返回
             └─ 失败：load_failures++ → _err 日志 → 不入缓存、**不执行 enforce_budget**（条目集未变）
```

3. 加载失败或 `unsupported` 一律**不产生半成品指针，也不占缓存位**。
4. **loader 禁止回调 `modelDispatcher` 的任何公开接口**（锁内重入 = 死锁）；该禁令同时写在 `gltf_model.cpp`/`obj_model.cpp`/`pmx_model.cpp`/`stl_model.cpp` 头注与本手册（§7.6）。

**D7 路由表（编译期固定 switch，`.cpp` 内）：**

| format | loader | 产物 |
|---|---|---|
| `gltf` / `glb` | `parse_gltf`（同一条通路，格式维度独立进 key） | `gltfModel` |
| `obj` | `parse_obj` | `objModel` |
| `pmx` 文件 | `parse_pmx` | `pmxModel` |
| `pmx` 目录 | `parse_pmx_group`（D14：组 = 一个缓存条目） | `pmxGroupModel`（经 `unique_ptr` 上转——`model` 禁移动） |
| `stl`（2 期 T1 新增） | `parse_stl` | `stlModel`（三角形汤单模型，`document()` 为 SoA） |
| `fbx` / `dae` | **无 loader**（§5.6 第 4 级先挡；防御分支仍返回 unsupported） | — |

> **格式维度进 key**：`.stl` 与同名其他扩展名（如 `dual.stl` / `dual.obj`）是**两个不同条目**，同路径显式换格式 acquire 也不会命中对方条目（2 期 T1 单测 `stl.format_and_route` 钉死）。

### 5.3 借出计数与失效口径（计划 §5.3，头注与手册逐字写死）

- `borrow` 是**条目级未归还借出数**，不区分调用方身份；`release` 只按裸指针反查条目减计数，**不校验调用方身份**（裸指针无法验证，属调用方契约）。
- **配对契约：每次 `acquire` 成功必须恰好配对一次 `release`**；同一 `model*` 可被同一或不同组件多次借出（`borrow` 累加）。
- **受保证的有效区间：`acquire` 成功返回后，到「使该条目 `borrow` 归零的那次 `release`」之前。** 该区间内 `borrow>0`，LRU 不会淘汰它；多次借出时，**最后一次 `release` 使指针立即失效**，此前各次 release 后指针仍有效。
- 下列事件使**全部或对应**已发指针**立即失效**（不得继续解引用）：
  1. `borrow` 归零的那次 `release`（再次使用须重新 `acquire`）；
  2. `unload` / `clear` / 分发器析构（强制移除，**含 borrow>0 条目**，打 `_war` 提示越界借出）；
  3. LRU 淘汰——**仅可能发生在 borrow==0 的条目上**，故违约持有（borrow 归零后继续用）才可能踩中。
- 结论口径：**跨帧/跨系统持有必须重新 `acquire`，不要缓存裸指针。**

`release` 的反查是**指针身份比对**（`entry.content.get() == m`），全程不解引用 `m`——对已悬空/未知指针天然安全，返回 `not_found` + `_war`（§5.7）。

### 5.4 LRU、预算与 byte_size 计量（计划 §5.4）

- **`enforce_budget()` 检查点（统一口径）：** ① `acquire` **成功返回前**（无论命中与否）执行一次；② `set_budget` 缩小预算后**立即**执行一次。**边界补洞：`0` = 不限制 ⇒ 0 → 有限预算视为缩小、立即 enforce**（否则「先 unlimited 装满再设预算」长期不生效）。
- 行为：从 **LRU 尾部**淘汰 `borrow==0` 的最久未用条目，直至 `total_bytes ≤ budget`；**无可淘汰条目时保留超预算状态并打 `_war`（不阻断）**；`budget==0` 直接返回（不限制）。
- **`byte_size()` 计量公式（派生类实现，§5.4 写死）：** 各内容容器按 `size() * sizeof(element)`（**非 capacity**）、`std::string` 按 `size()`（非 capacity）、**不含**对象自身开销、指针与对齐填充；`stats.bytes` = 各条目 `byte_size()` 之和。
- **`total_bytes_` 增量维护**：入表时 `+= content->byte_size()`、移除时 `-= content->byte_size()`（内容构造后只读 ⇒ `byte_size()` 恒定 ⇒ 增量恒等于 §5.4 之和，且免除每次 enforce/观测的全表重算）。
- 淘汰路径只做 `erase` / 链表 `erase` / 容器析构，不分配；`set_budget` 扩大预算无动作。

### 5.5 线程口径与观测一致性（计划 §5.5，逐字对齐）

- 单 `std::mutex`：查表、改表、借出记账、LRU 触碰、**加载解析**全部锁内（D9）；同 key 并发首载**成功场景** = 恰好加载一次（后到者锁内命中，`loads` 只增 1，冒烟钉死）。
- **失败场景（D4 限定）：** 失败不缓存负结果，并发同 key 首载失败时，后到线程在锁内**重新尝试加载**，可能产生多次 `load_failures`；重试 `acquire` 同样重新加载。
- `modelCacheStats` 的计数器为 `std::atomic<uint64_t>`（relaxed）。
- **`stats()` 是弱一致观测面**：计数器无锁读 + 表项锁内读，二者可能来自不同时刻，**不保证** `entries/bytes/borrowed` 与各计数器是同一瞬间快照；只用于观测与测试趋势断言。并发场景测试只断言不撕裂、不崩溃；**严格计数关系只在串行场景断言**（冒烟第 10 组即串行脚本）。
- **推论：** 加载期间其他线程的 `acquire`/`release` 会被阻塞；本分发器定位是「资源装配期/非实时路径」，不承诺实时性；**实时渲染线程内禁止调用**。

### 5.6 错误检查顺序与错误码表（计划 §5.6，顺序写死，逐级短路）

**检查顺序（上一级命中即返回，不再往下）：**

1. path 为空 → `invalid_argument`；
2. `format` 非法（超出枚举范围）→ `unsupported`；**上限 = 枚举末位 `stl`**（2 期 T1 起；实现写死 `raw > static_cast<ut_t>(modelFormat::stl)`，acquire 与 unload 两处同步。新增格式值必须同步这两处，否则新格式会被误判 unsupported——方案 §5 风险项）；
3. `format == unknown` → 经扩展名推断：无法识别 → `unsupported`；
4. **格式为 fbx/dae（r1 占位）→ `unsupported`（此时尚未做任何文件系统检查）**；
5. 文件（或 pmx 目录）不存在 → `not_found`；
6. 解析失败（含解析器内部异常）→ `unavailable`。

| 条件 | error_code | message 要点 |
|---|---|---|
| path 为空 | `invalid_argument` | 模型路径为空 |
| format 超出枚举 / unknown 且扩展名无法识别 | `unsupported` | 无法识别模型格式（含扩展名） |
| 格式为 fbx/dae（r1 占位，**先于文件存在性检查**） | `unsupported` | 该格式为 r2 扩展点，当前版本未实现 |
| 文件（目录）不存在 | `not_found` | 模型文件不存在：`<path>` |
| 文件存在但解析失败（含异常） | `unavailable` | 模型解析失败：`<path>`（解析器错误详情进 message） |
| pmx 目录为空 / 全部成员失败（D14） | `unavailable` | 解析层 message **原样透传** |
| `release(nullptr)` | `null_pointer` | 归还的模型指针为空 |
| `release` 反查无条目 / borrow==0 | `not_found` | 指针无对应缓存条目 / 无未归还借出 |
| `unload` 目标不在缓存 | `not_found` | 目标模型不在缓存 |

**pmx 特例（D14）：** `format==pmx` 时存在性检查**接受目录**——目录 → `parse_pmx_group`（组 = 一个缓存条目）、文件 → `parse_pmx`；目录不存在 → `not_found`；目录存在但无任何 `.pmx` 或全部成员失败 → `unavailable`（原样透传）。

**计数口径：** 只有走到第 5/6 级（表未命中后的失败）才计 `misses`；只有第 6 级 loader 真正执行并失败才计 `load_failures`（not_found 不计）；1–4 级参数错误不碰任何计数器。

### 5.7 边界行为表（计划 §5.7 逐字对齐）

| 输入/状态 | 实际行为 |
|---|---|
| 两个外部组件经同一分发器 `acquire` 同 key | 返回**同一** `model*`，`loads` 只增 1、`hits` 增 1 |
| 同 key 并发首次 `acquire`（成功） | 单锁锁内加载，恰好加载一次，两线程拿同一指针 |
| 同 key 并发首次 `acquire`（失败） | 后到线程锁内重试，各自拿到 failure；`load_failures` 可多次；不入缓存 |
| 同一组件对同指针 `acquire` 两次 | `borrow==2`；第一次 `release` 后指针仍有效，第二次 `release` 后失效 |
| `release` 悬空/未知指针（条目已移除） | `not_found` + `_war`（只反查表，不解引用） |
| 跨分发器实例 `acquire` 同 key | **各自加载一份**（D8：无全局状态） |
| `acquire` 后从未 `release` 即分发器析构 | 缓存全清，指针失效（违约使用属调用方契约问题） |
| `unload`/`clear` 时 borrow>0 | 直接移除 + `_war`，已发指针立即失效 |
| `set_budget` 缩小至低于当前 total（含 0→有限） | 立即淘汰 borrow==0 的超额项；全为借出中则保留超预算 + `_war` |
| 加载失败后重试 `acquire` | 重新尝试加载（失败不缓存负结果） |
| `stats()` 与并发加载并存 | 弱一致：不撕裂、不保证同一瞬间快照 |

### 5.8 异常安全（计划 §5.8，「不抛异常」口径的落地）

- `acquire` 锁内加载阶段整体 `try/catch`：捕 `const std::exception&` → `failure(unavailable, e.what())`；捕 `...` → `failure(unavailable, "模型解析发生未知异常")`；两种情况均 `load_failures++`、不入缓存；锁由 `std::lock_guard` RAII 保证释放，**异常不外泄出公开接口**（`acquire`/`unload` 另有外层兜底 catch，覆盖 key 规范化等外围路径的极端异常）。
- `release`/`unload`/`clear`：只做减计数、`erase`、容器析构，**成功路径不做可能失败的分配**（失败路径的 message 字符串与 `_war` 日志本身含分配，属错误报告路径，如实注明）。**例外披露（q4 Q4-2 收口）**：`unload` 的成功路径必经 **key 规范化**（`normalize_cache_path`：`std::string`/`fs::path` 分配，含 `current_path()` 现场计算）——按计划「实现若引入分配须在手册注明并评审」口径如实登记；该分配在**加锁前**执行，异常经 `unload` 外层兜底 catch 转 `unavailable`，不外泄；`release`/`clear` 成功路径仍无分配。
- `noexcept` 成员（`clear`/`stats`/`set_budget`）：`std::mutex::lock` 理论可抛 `std::system_error`，按 **terminate 口径**接受（与仓库其他 noexcept 口径一致）。**同口径私有路径披露（q4 Q4-4 收口）**：`enforce_budget()` 本身也标 `noexcept` 且其 `_war` 日志构造含分配——`set_budget`（缩小/0→有限）与 `acquire` 成功返回前两条调用链上的 `enforce_budget` 同按 terminate 口径接受（与已列三成员同一口径，非新增风险面）。
- 模型析构链（内容容器）全部为 STL 析构，天然 noexcept。

## 6. 验收点对照（计划 §8 T4 与 §10 第四轮 D12–D16）

T4 验收点原文：`modelDispatcher：model_dispatcher.h/.cpp + model_dispatcher.md；cacheEntry 头内完整定义、单锁双查、借出记账（配对契约 §5.3）、enforce_budget() 两检查点（§5.4）、stats 弱一致、错误检查顺序（§5.6）、异常安全（§5.8）、失效口径头注逐字。`

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| `model_dispatcher.h` / `.cpp` / `.md` 三件套 | 头源分离：实现与路由表全落 `.cpp`；析构在 `.cpp`（model 完整后） | §2 + §3 |
| cacheEntry 头内完整定义（不走 PIMPL） | 私有嵌套 `content/path/format/borrow/lru_it`；`unique_ptr<model>` 允许不完整类型 | §3 |
| 单锁双查（D9） | 单 mutex：查表 + 加载锁内；命中/未命中两条路 | §5.2 + §5.5 |
| 借出记账（配对契约 §5.3） | 条目级 borrow、配对契约、有效区间、失效四口径**逐字** | §5.3（头注同款逐字） |
| `enforce_budget()` 两检查点（§5.4） | acquire 成功返回前 + set_budget 缩小立即（含 0→有限边界） | §5.4 |
| stats 弱一致（§5.5） | 计数器 relaxed 无锁读 + 表项锁内读；串行严格/并发不撕裂两口径 | §5.5 + §4.8 |
| 错误检查顺序（§5.6） | 六级逐级短路 + 错误码表 + pmx 目录特例 + 计数口径 | §5.6 |
| 异常安全（§5.8） | 锁内 try/catch 转 unavailable、异常不外泄、noexcept terminate | §5.8 |
| 失效口径头注逐字 | `model_dispatcher.h` 头注「借出计数与失效口径」整段照抄 §5.3 原文 | 头注 + §5.3 |
| §10 第四轮 D12–D16 | D12：本层零 JSON 依赖（解析归 T3 TU）；D13/D14/D16：pmx 文件/目录/UTF-8 通路全部经路由表与存在性特例落地 | §5.2 路由表 + §5.6 pmx 特例 |
| 2 期 T1：STL 进路由 | `stl → parse_stl → stlModel`（末位枚举值；第 2 级上限同步为 `stl`）；`.stl` 与同名其他格式互不命中 | §3 分工边界 3 + §5.2 路由表 + §5.6 第 2 级 |

配套测试：`tests/engine/test_model_dispatcher.cpp`（T6 落地 19 例，2 期 T1 追加 `stl.format_and_route` / `stl.legacy_compat_layer` 至 **21 例**，Debug 实跑 21/21 全绿）；构建时经 D15 复制规则把 `tests/engine/res` 拷到 exe 旁 `res/` 供 fixture 定位。

## 7. 常见问题

> ⚠️ **loader 禁止回调 `modelDispatcher` 公开接口**（计划 §5.2 第 4 条、§7.6）：`parse_gltf`/`parse_obj`/`parse_pmx`/`parse_pmx_group`/`parse_stl` 及派生类构造在分发器单 mutex **锁内**执行，回调 `acquire`/`release`/`unload`/`clear` = 锁内重入死锁。四个解析 TU 头注已写死同款禁令。

> ⚠️ **跨帧/跨系统持有必须重新 `acquire`，不要缓存裸指针**（§5.3 结论口径）：`borrow` 归零的那次 release、`unload`/`clear`/析构、LRU 淘汰（仅 borrow==0 条目）都会使指针立即失效；拿到的 `model*` 只在配对区间内有效。

> ⚠️ **跨分发器实例不共享**（D8/§5.7）：两个 `modelDispatcher` 对同 key 各自加载一份——engine 内无全局状态；需要共享时上层持同一个 `shared_ptr<modelDispatcher>` 向下传。

> ⚠️ **cwd 边界与大小写边界是两回事**（§5.1 并排）：相对路径每次现场基于 cwd 绝对化（中途 chdir ⇒ 同名相对路径 = 不同 key）；**路径**大小写不归一（Windows 上同文件不同大小写 = 两个条目），而**扩展名推断**大小写不敏感（`.GLTF` → gltf）。另注意 `gltfModel::format()` 按扩展名推断——显式入参与扩展名不一致时以 key（入参）为准，`m->format()` 可能与 key 不同。

> ⚠️ **`set_budget` 的 0 语义**：`0` = 不限制；从 0（不限制）切到有限预算属「缩小」，立即淘汰 borrow==0 的超额项；全为借出中则**保留超预算状态**（打 `_war` 不阻断）——这不是错误，消费方 release 后的下一次 enforce 会收敛。

> ⚠️ **`stats()` 是弱一致观测面**（§5.5）：计数器与表项快照可能来自不同时刻，`bytes` 与 `hits` 等**不存在跨字段恒等式**；严格关系断言只在**串行**场景成立。并发场景只做「不崩溃/不撕裂」断言。**实时渲染线程内禁止调用本分发器任何接口**（加载期间会阻塞其他线程）。

> ⚠️ **noexcept terminate 口径**（§5.8）：`clear`/`stats`/`set_budget` 标了 `noexcept`，`std::mutex::lock` 理论可抛 `std::system_error`（如系统资源耗尽）——此时直接 `std::terminate`，与仓库其他 noexcept 口径一致，不做二次兜底。私有的 `enforce_budget()`（`set_budget` 缩小与 `acquire` 成功返回前两条调用链）同按 terminate 口径接受。

> ⚠️ `stats().borrowed` 是**借出>0 的条目数**，不是借出次数之和：同一条目被借出 2 次仍计 1；对同一指针两次 `acquire` 需要两次 `release` 配对（§5.3）。

> ⚠️ **MSVC 窄串陷阱：中文路径一律经 `std::u8string` 中转**（q6 Q6-OBS-1，T6 实测教训）：MSVC 下 `std::string` 直拼 `std::filesystem::path` 走 ACP 窄转换，UTF-8 中文路径会被损毁（表现为找不到文件，或极端场景硬崩）——本模块内部已全链路 `u8string()` 中转（§5.1 规范化、三个解析器、pmx 组装配），但**消费方自己拼路径传入 `acquire` 前同样必须中转**；`--smoke` 级别的程序若从命令行取中文参数，还须用宽命令行（`CommandLineToArgvW`→UTF-8）而非窄 `argv`（ACP）。g++/MinGW 不复现此问题，**以 MSVC ctest 为准**。
