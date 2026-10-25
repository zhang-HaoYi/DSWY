# engine：3D 模型类 + 模型分发器（懒加载共享缓存）设计计划

> **For agentic workers:** 本计划是 engine 分支的**模型层**设计定稿依据（2026-10-23 第三轮修订版：评审语义补洞
> + D11「模型解析归 engine、rhi 回归后端抽象层」，修订记录见 §10）。实现时逐项对照
> `docs/开发手册/engine/README.md` 的公共硬约定与本文件的「全局约束」；任务用 checkbox（`- [ ]`）跟踪。

**Goal:** 在 engine 分支新增「模型类 + 模型分发器」——基类存模型格式与模型位置、派生类按格式存储对应格式的模型内容；分发器对外只发**非拥有指针**，以**懒加载 + 共享缓存**让多个外部实例共享同一份实际模型（外部传入模型路径与模型格式，实际使用时才拉起，已拉起则缓存命中）。

**范围:** 仅新增 `include/engine/asset/model/**`、`src/engine/asset/model/**`、`docs/开发手册/engine/asset/model/**`、`tests/engine/test_model_dispatcher.cpp` 与 `tests/engine/res/models/**`（第四轮 fixture，D15），并**允许修改** `tests/engine/CMakeLists.txt`（追加测试注册 + res→exe 旁复制规则，D15）、`src/engine/CMakeLists.txt`（追加 SOURCES + 按 D12 追加 `parser` 依赖，第四轮授权）、`docs/开发手册/engine/README.md`（仅追加 asset 分支条目）与 `include/rhi/asset/{asset_manager,gltf_loader,rhi_asset_tests}.h`（**仅追加 deprecated 头注**，D11）；**不触碰** `AI/**`、`engine/core/**`、`engine/ecs/**` 的任何现有实现，也不删改 `rhi/asset/**` 的任何代码逻辑（`mesh_data.h`/`material_data.h` 被 rhi 渲染侧在用，一并不动）。

**Tech Stack:** C++20、`mylib::result<T,E>`、`std::mutex` + `unordered_map` + LRU 链、`message/print.hpp` 日志、`file/path.hpp` 路径工具；**模型解析全部 engine 自研**（D11；glTF/GLB 的 JSON 走**自研** `parser::json::json_value`，不用 nlohmann——仓库正逐步以外部替换为现有 parser，D12）；engine CMake `DEPENDS` 在 `rhi message runtime` 基础上按 **D12 追加 `parser`**（2026-10-24 第四轮用户授权，见 §10），其余保持不变。

---

## 1. 已裁决的设计分叉（2026-10-23 与用户逐项确认，实现时不得擅自改判；语义细化见 §10 修订记录）

| # | 分叉 | 裁决 |
|---|---|---|
| D1 | 「模型」语义 | **3D 模型**（glTF/GLB/OBJ 系；engine 已依赖 rhi，与 ECS 分支定位一致，非 AI/ML） |
| D2 | 共享缓存归属 | **分发器实例内部**；分发器对外只发非拥有指针，缓存是模型唯一 owner |
| D3 | 非拥有指针防悬空 | **裸指针 + 头注/手册写死失效口径**（对齐 `engineLoop::token()` 先例），不用 weak_ptr/句柄 |
| D4 | 线程口径 | **同步 + mutex 双查**；「恰好加载一次」**仅对成功加载成立**（失败不缓存负结果，并发失败各自重试，见 §5.2/§5.5） |
| D5 | 释放策略 | **借出计数 + LRU + 显式**：借出>0 禁止淘汰；借出=0 才进 LRU 候选；超预算淘汰最久未用；显式 `unload`/`clear` 可直接移除 |
| D6 | 落位 | **`engine/asset/model/`**，为后期「资源管理上层」铺路；上层调用口径 = 传入位置与模型类型 |
| D7 | 格式 → 派生类路由 | **分发器内部表**（编译期固定 enum→loader 表），不用静态注册宏、不进 runtime 注册表 |
| D8 | 分发器如何被共享 | **上层持 `std::shared_ptr<modelDispatcher>`**，向下传引用/裸指针；engine 内不造全局状态 |
| D9 | 锁粒度 | **单 mutex 护表 + 加载在锁内**：同 key 恰好一次（成功场景），不同 key 首载也串行（口径最简） |
| D10 | 缓存 key | **规范化路径 + 格式**；同路径不同格式视为不同模型 |
| D11 | 模型解析归属（2026-10-23 第三轮增补） | **解析/加载全部 engine 自研**（glTF/GLB + OBJ），不复用 `rhi/asset/gltf_loader`；rhi 回归纯后端抽象层；本次连带给 `rhi/asset` 的加载器与缓存三头（`asset_manager.h`/`gltf_loader.h`/`rhi_asset_tests.h`）加 deprecated 头注——**仅加注，不删不迁**，退役另立 backlog |

---

## 2. 概念模型

```text
资源管理上层（未来）/ 引擎子系统
        │  持 std::shared_ptr<modelDispatcher>（D8）
        │  acquire(path, format) → result<model*>   ← 借出 +1，未命中即懒加载（D4 锁内）
        │  release(model*)       → result<void>     ← 借出 -1
        ▼
modelDispatcher（非拷贝非移动，单 mutex）
        ├─ 缓存表：unordered_map<cacheKey, cacheEntry>（key = 规范化路径 + modelFormat，D10）
        ├─ LRU 序：std::list<cacheKey> + 表内迭代器；仅 borrow==0 的条目可被淘汰（D5）
        ├─ 预算：total_bytes > budget 时 enforce_budget() 淘汰至 ≤ budget（默认 512 MiB，0 = 不限制）
        ├─ 内部路由表：modelFormat → loader（编译期固定，D7）
        └─ 观测：modelCacheStats（**弱一致观测面**，只记事实，断言在测试侧）
                │ 未命中 → loader 解析文件 → 派生类实例入缓存
                ▼
        model（抽象基类）：存 modelFormat format_ + std::string path_
                ├── gltfModel   ：持 glTF 场景树/网格/材质（格式自有布局）
                ├── objModel    ：持 OBJ 顶点/面/mtl 引用（格式自有布局）
                ├── fbxModel    ：r1 占位不建头，acquire 返回 unsupported（如实标注扩展点）
                └── daeModel    ：同上
```

**分工边界：**

1. `model` 基类只管「这是什么格式、在哪」，不持有格式内容；格式内容只存在于派生类（用户设计原话：基类存格式与位置，派生类存内容）。
2. 分发器持有模型指针**不持有生命周期**是对外口径；对内缓存以 `unique_ptr` 持有唯一实例（owner），借出计数只做「可淘汰性」记账，不做生命周期延长。
3. 「多个外部实例共享一个实际模型」= 多个外部组件经**同一个分发器实例** `acquire` 同 key 拿到**同一个 `model*`**；**跨分发器实例不共享**（边界写死，见 §5.7）。
4. 模型解析/加载是 **engine 职责**（D11）：rhi 回归纯后端抽象层（GPU 侧），本层与 rhi **零编译期耦合**；解析产物为 engine 自有 CPU 侧内容结构，不复用 rhi 任何加载器。

---

## 3. 文件与目录清单（目录 ↔ 手册同构，一头一本 .md）

```text
include/engine/asset/model/model_format.h        — modelFormat 枚举 + from_extension + to_string
include/engine/asset/model/model.h               — 模型基类（格式 + 位置）
include/engine/asset/model/gltf_model.h          — glTF 派生类（含 gltfScene 内容结构）
include/engine/asset/model/obj_model.h           — OBJ 派生类（含 objDocument 内容结构）
include/engine/asset/model/model_dispatcher.h    — 模型分发器（缓存/借出/LRU/观测；cacheEntry 头内完整定义）
src/engine/asset/model/model_format.cpp
src/engine/asset/model/model.cpp
src/engine/asset/model/gltf_model.cpp            — engine 自有 glTF 2.0/GLB 解析器（JSON 依赖来源见 Tech Stack）
src/engine/asset/model/obj_model.cpp             — engine 自有最小 OBJ 解析器（rhi 无 OBJ 通路，见 §6）
include/engine/asset/model/pmx_model.h          — pmx 派生类（D13：单模型 pmxModel + 目录组 pmxGroupModel，含内容结构）
src/engine/asset/model/pmx_model.cpp            — engine 自研 PMX 2.0/2.1 解析（UTF-16LE/UTF-8 字符串 → UTF-8，D13/D16）
src/engine/asset/model/model_dispatcher.cpp
src/engine/CMakeLists.txt                       — 仅追加上述 SOURCES + 按 D12 追加 parser 依赖（其余不变）
docs/开发手册/engine/asset/model/model_format.md
docs/开发手册/engine/asset/model/model.md
docs/开发手册/engine/asset/model/gltf_model.md
docs/开发手册/engine/asset/model/obj_model.md
docs/开发手册/engine/asset/model/model_dispatcher.md
docs/开发手册/engine/asset/model/pmx_model.md
docs/开发手册/engine/README.md                  — 追加 asset 分支条目（依赖树 + 模块分工速查）
tests/engine/test_model_dispatcher.cpp          — 验收用例
tests/engine/res/models/**                     — fixture（D15）：已有 PMX 资源（茜特拉莉_夏日，只读）+ 自写 cube.obj + 最小 .gltf/.bin
tests/engine/CMakeLists.txt                     — 仅追加 test_model_dispatcher 注册 + res→exe 旁复制规则（D15）
```

**命名空间：** `engine::asset`（`asset` 目录 ↔ 命名空间一一对应；`model` 子目录是**分类目录**不进命名空间层级，类名自带 `model` 前缀避免歧义）。类名 camelCase（`model` / `gltfModel` / `modelDispatcher` / `modelCacheStats`），函数与变量 snake_case。

**头文件依赖约束（模型层零 rhi 依赖，D11）：** `include/engine/asset/model/**` 的**任何文件都不 include 任何 rhi 头**；JSON 解析依赖仅进 `gltf_model.cpp`；`model_dispatcher.h` 只依赖 `mylib/result.hpp` + `<cstdint>/<cstddef>/<memory>/<mutex>/<unordered_map>/<list>` 与 `model` **前置声明**；派生类头只依赖 `model.h` 与 STL（内容结构为 engine 自有轻量布局，值成员可安全放头文件）。

**依赖白名单澄清追认（第五轮 2026-10-24，零语义改判）：** ① 派生类头允许 include `mylib/result.hpp`——四条 parse 入口（`parse_gltf`/`parse_obj`/`parse_pmx`/`parse_pmx_group`）须在派生类头中声明且返回 `mylib::result`（q3 R-Q3-1「最小豁免成立」裁定 + 2026-10-24 用户授权追认）；② `model_dispatcher.h` 允许额外依赖 `<string>/<string_view>/<atomic>`（本计划 §3 cacheEntry 的 `std::string path` 成员、§4.4 `std::string_view` 参数、§5.5 `std::atomic<uint64_t>` 计数器所必需，缺一不可编译；q4 裁定「可接受（最小豁免）」+ 用户授权同口径追认）。除该白名单外，§3 约束逐字不变（`model`/`modelFormat` 仍前置声明、零 rhi、零 parser/file/message 进头）。

**cacheEntry 头内完整定义（不走 PIMPL）：** `model_dispatcher.h` 内私有嵌套 `struct cacheEntry`，成员 = `std::unique_ptr<model> content`（允许不完整类型，`modelDispatcher` 析构在 `.cpp` 中 `model` 完整后定义）+ `std::string path` + `modelFormat format` + `size_t borrow` + LRU 链指针/迭代器。理由：条目是分发器私有实现细节，头源分离已足够，PIMPL 反增一层间接。

---

## 4. API 草案

### 4.1 modelFormat（model_format.h）

```cpp
namespace engine::asset {

enum class modelFormat : uint32_t {
    unknown = 0,
    gltf,       // .gltf
    glb,        // .glb（与 gltf 同解析通路，但格式维度独立，进缓存 key）
    obj,        // .obj
    fbx,        // r1 占位：acquire 返回 unsupported
    dae,        // r1 占位：acquire 返回 unsupported
    pmx,        // .pmx（第四轮 D13 新增，追加末位不改既有值）：文件=单模型；目录=模型组（D14）
};

modelFormat from_extension(std::string_view ext);   // ".gltf"/"gltf" 均可；大小写不敏感；无法识别 → unknown
std::string_view to_string(modelFormat fmt);       // "gltf"/"glb"/"obj"/"fbx"/"dae"/"unknown"

} // namespace engine::asset
```

### 4.2 model 基类（model.h）

```cpp
namespace engine::asset {

class model {
public:
    model(modelFormat format, std::string path);
    virtual ~model();

    model(const model&) = delete;
    model& operator=(const model&) = delete;
    model(model&&) = delete;                    // 内容地址被缓存 key 与借出记账依赖，禁移动
    model& operator=(model&&) = delete;

    modelFormat format() const noexcept;        // 谓词口径：裸值
    const std::string& path() const noexcept;   // 规范化后的路径（缓存 key 的路径半区）
    virtual size_t byte_size() const noexcept = 0;   // 内容字节估算（LRU 预算的计量单位，公式见 §5.4）

protected:
    modelFormat format_;
    std::string path_;
};

} // namespace engine::asset
```

### 4.3 派生类（gltf_model.h / obj_model.h，内容结构按格式自有）

```cpp
namespace engine::asset {

struct gltfMesh   { /* vertices/normals/uvs/indices/material_index（STL/POD）*/ };
struct gltfMaterial { /* base_color_texture_index / metallic_roughness ... */ };
struct gltfScene  { std::vector<gltfMesh> meshes; std::vector<gltfMaterial> materials;
                    std::vector<gltfNode> nodes; /* 场景树 */ };

class gltfModel final : public model {
public:
    gltfModel(std::string path, gltfScene scene);
    size_t byte_size() const noexcept override;         // §5.4 公式
    const gltfScene& scene() const noexcept;            // 格式特有内容：向下转型后访问
private:
    gltfScene scene_;
};

struct objDocument { std::vector<objVertex> vertices; std::vector<uint32_t> indices;
                     std::vector<std::string> material_libs; /* mtllib 引用（不解析 mtl 内容）*/ };

class objModel final : public model {
public:
    objModel(std::string path, objDocument doc);
    size_t byte_size() const noexcept override;
    const objDocument& document() const noexcept;
private:
    objDocument document_;
};

} // namespace engine::asset
```

统一使用口径：调用方拿到 `model*` 后按 `format()` 与 `dynamic_cast`（或先验已知格式直接 static_cast）向下转型取格式内容；基类只提供 `format()/path()/byte_size()` 通用查询。

### 4.4 modelDispatcher（model_dispatcher.h）

```cpp
namespace engine::asset {

struct modelCacheStats {
    uint64_t hits;             // acquire 命中缓存次数
    uint64_t misses;           // acquire 未命中次数
    uint64_t loads;            // 加载成功并入缓存次数
    uint64_t load_failures;    // 加载失败次数（含并发重试，见 §5.5）
    uint64_t evictions_lru;    // LRU 淘汰次数
    uint64_t evictions_explicit; // 显式 unload/clear 移除条目数
    size_t   entries;          // 当前缓存条目数
    size_t   bytes;            // 当前缓存字节总量
    size_t   borrowed;         // 当前借出>0 的条目数
};                             // ★ 弱一致观测面：计数器与表项快照可能来自不同时刻，见 §5.5

class modelDispatcher final {
public:
    explicit modelDispatcher(size_t budget_bytes = 512ull * 1024 * 1024); // 0 = 不限制
    ~modelDispatcher();                                  // 清空缓存；所有已发指针立即失效

    modelDispatcher(const modelDispatcher&) = delete;   // 对齐 world「非拷贝非移动」
    modelDispatcher& operator=(const modelDispatcher&) = delete;
    modelDispatcher(modelDispatcher&&) = delete;
    modelDispatcher& operator=(modelDispatcher&&) = delete;

    // 懒加载：命中→借出+1；未命中→锁内按 format 路由 loader 解析，成功入缓存后借出+1
    // 配对契约：每次 acquire 成功必须恰好配对一次 release（见 §5.3）
    mylib::result<model*> acquire(std::string_view path, modelFormat format);
    // 借出归还：按裸指针反查条目减计数；不校验调用方身份
    // borrow==0 或条目已移除 → not_found；nullptr → null_pointer
    mylib::result<void> release(model* m);

    // 显式移除：无视借出直接移除（已发指针立即失效，borrow>0 时打 _war）；不在缓存 → not_found
    mylib::result<void> unload(std::string_view path, modelFormat format);
    // 全清（含借出>0 条目，同 unload 口径并打 _war）；返回移除条目数
    size_t clear() noexcept;

    // 调整预算：缩小时**立即**执行一次 enforce_budget()（淘汰 borrow==0 的超额项）；扩大无动作
    void set_budget(size_t budget_bytes) noexcept;
    modelCacheStats stats() const noexcept;              // 弱一致：计数无锁读、表项锁内读

private:
    struct cacheEntry;                                   // 头内完整定义，见 §3
    void enforce_budget() noexcept;                      // 检查点见 §5.4；调用方必须已持锁
    // 内部路由表：modelFormat → 解析函数（编译期固定）
};

} // namespace engine::asset
```

**RAII 借出薄封装 r1 不提供**：`acquire/release` 成对显式调用，与「持有指针但不持有生命周期」最直白；预留 r2 `model_ref` 薄封装扩展点（析构自动 release，不拥有模型本体）。

---

## 5. 关键语义（精确定义，实现与手册必须逐字对齐）

### 5.1 缓存 key 与路径规范化

- 规范化三步：① 通用分隔符归一（`\` → `/`）；② `std::filesystem::path::lexically_normal()` 消 `.`/`..`/重复分隔符；③ 相对路径基于**当前工作目录**绝对化（经 `file/path.hpp` 口径）——**每次 `acquire` 现场计算，不缓存 cwd 快照**，调用方中途 `chdir` 后同名相对路径视为不同 key（手册注明该边界）。
- **路径大小写不归一**（跨平台保守：Linux 大小写敏感，归一会误合并不同文件）；Windows 上同文件不同大小写的两次 acquire 视为不同条目，手册注明。
- **扩展名推断大小写不敏感**（`.GLTF`/`.Gltf` → `gltf`）：`from_extension` 先把扩展名 ASCII 转小写再查表。与「路径大小写不归一」是两回事，手册并排写明。
- key = `(规范化路径, modelFormat)`；`format == unknown` 时先经 `from_extension(扩展名)` 推断，推断结果即 key 的格式半区（显式传入格式时**不做**内容探测）。

### 5.2 懒加载时序

1. `acquire(path, fmt)`：加锁 → 规范化并解析 `fmt==unknown` → 查表：命中 → `borrow++`、`hits++`、touch LRU → 成功返回前执行 `enforce_budget()`（§5.4）→ 返回裸指针。
2. 未命中 → `misses++` → 按内部路由表取 loader → **锁内**解析文件 → 成功：构造派生类、入表、`loads++`、`borrow++` → `enforce_budget()`；失败：`load_failures++`、**不入缓存**、返回失败（条目集未变，不执行 enforce_budget）。
3. 加载失败或 `unsupported` 一律不产生半成品指针，也不占缓存位。
4. **loader 禁止回调 `modelDispatcher` 的任何公开接口**（锁内重入 = 死锁）；该禁令写入 `gltf_model.cpp`/`obj_model.cpp` 头注与手册。
5. （第五轮 2026-10-24 澄清，零语义改判）路径规范化（§5.1 三步）与 §5.6 1–4 级校验同为**无状态计算**，允许在**锁外**执行（实现如此）；第 1 条的检查顺序、错误码与计数口径逐字不变，§5.5 锁内关键区清单亦不变（q4 Q4-1 + 2026-10-24 用户授权）。

### 5.3 借出计数与失效口径（头注与手册逐字写死）

- `borrow` 是**条目级未归还借出数**，不区分调用方身份；`release` 只按裸指针反查条目减计数，**不校验调用方身份**（裸指针无法验证，属调用方契约）。
- **配对契约：每次 `acquire` 成功必须恰好配对一次 `release`**；同一 `model*` 可被同一或不同组件多次借出（`borrow` 累加）。
- **受保证的有效区间：`acquire` 成功返回后，到「使该条目 `borrow` 归零的那次 `release`」之前。** 该区间内 `borrow>0`，LRU 不会淘汰它；多次借出时，**最后一次 `release` 使指针立即失效**，此前各次 release 后指针仍有效。
- 下列事件使**全部或对应**已发指针**立即失效**（不得继续解引用）：
  1. `borrow` 归零的那次 `release`（再次使用须重新 `acquire`）；
  2. `unload` / `clear` / 分发器析构（强制移除，**含 borrow>0 条目**，打 `_war` 提示越界借出）；
  3. LRU 淘汰——**仅可能发生在 borrow==0 的条目上**，故违约持有（borrow 归零后继续用）才可能踩中。
- 结论口径：**跨帧/跨系统持有必须重新 `acquire`，不要缓存裸指针。**

### 5.4 LRU、预算与 byte_size 计量

- **`enforce_budget()` 检查点（统一口径，消除双解）：**
  1. `acquire` **成功返回前**（无论命中与否）执行一次；
  2. `set_budget` 缩小预算后**立即**执行一次（消除「缩小后长期不生效」的边界）。
- `enforce_budget()` 行为：从 LRU 尾部淘汰 `borrow==0` 的最久未用条目，直至 `total_bytes ≤ budget`；无可淘汰条目时**保留超预算状态**并打 `_war`（不阻断）；`budget==0` 表示不限制，直接返回。
- **`byte_size()` 计量公式（写死，测试可复算）：** 各内容容器按 `size() * sizeof(element)` 计（**非 capacity**）；`std::string` 按 `size()` 计（**非 capacity**）；**不含**对象自身开销、指针与对齐填充。`stats.bytes` = 各条目 `byte_size()` 之和。
- （第五轮 2026-10-24 消双解澄清，零语义改判）公式读法钉死：含 `std::string`/STL 容器成员的**结构体元素按成员递归计量**——`std::string` 按 `size()`、容器按 `size()*sizeof(元素)`、`std::array` 计 `size()*元素宽度`、行内标量与指针/对齐填充不计；避免把 vector 控制块（指针）当作元素字节计入。q3 ⑥ 裁定该读法不偏离本公式原意，2026-10-24 用户授权追认。
- `set_budget` 扩大预算无动作；淘汰路径只做 `erase`/容器析构，不分配。

### 5.5 线程口径与观测一致性

- 单 `std::mutex`：查表、改表、借出记账、LRU 触碰、**加载解析**全部锁内（D9）；同 key 并发首载**成功场景** = 恰好加载一次（后到者锁内命中，`loads` 只增 1）。
- **失败场景（D4 限定）：** 失败不缓存负结果，并发同 key 首载失败时，后到线程在锁内**重新尝试加载**，可能产生多次 `load_failures`；重试 `acquire` 同样重新加载。手册与测试口径据此限定。
- `modelCacheStats` 的计数器为 `std::atomic<uint64_t>`（relaxed）。
- **`stats()` 是弱一致观测面**：计数器无锁读 + 表项锁内读，二者可能来自不同时刻，**不保证** `entries/bytes/borrowed` 与各计数器是同一瞬间快照；只用于观测与测试趋势断言。并发场景测试只断言不撕裂、不崩溃。
- **推论（手册注明）：** 加载期间其他线程的 `acquire`/`release` 会被阻塞；本分发器定位是「资源装配期/非实时路径」，不承诺实时性；实时渲染线程内禁止调用。

### 5.6 错误检查顺序与错误码表（顺序写死，逐级短路）

**检查顺序（上一级命中即返回，不再往下）：**

1. path 为空 → `invalid_argument`；
2. `format` 非法（超出枚举范围）→ `unsupported`；
3. `format == unknown` → 经扩展名推断：无法识别 → `unsupported`；
4. **格式为 fbx/dae（r1 占位）→ `unsupported`（此时尚未做任何文件系统检查）**；
5. 文件不存在 → `not_found`；
6. 解析失败（含解析器内部异常）→ `unavailable`。

| 条件 | error_code | message 要点 |
|---|---|---|
| path 为空 | `invalid_argument` | 模型路径为空 |
| format 超出枚举 / unknown 且扩展名无法识别 | `unsupported` | 无法识别模型格式（含扩展名） |
| 格式为 fbx/dae（r1 占位，**先于文件存在性检查**） | `unsupported` | 该格式为 r2 扩展点，当前版本未实现 |
| 文件不存在 | `not_found` | 模型文件不存在：`<path>` |
| 文件存在但解析失败（含异常） | `unavailable` | 模型解析失败：`<path>`（解析器错误详情进 message） |
| `release(nullptr)` | `null_pointer` | 归还的模型指针为空 |
| `release` 反查无条目 / borrow==0 | `not_found` | 指针无对应缓存条目 / 无未归还借出 |
| `unload` 目标不在缓存 | `not_found` | 目标模型不在缓存 |

### 5.7 边界行为表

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
| `set_budget` 缩小至低于当前 total | 立即淘汰 borrow==0 的超额项；全为借出中则保留超预算 + `_war` |
| 加载失败后重试 `acquire` | 重新尝试加载（失败不缓存负结果） |
| `stats()` 与并发加载并存 | 弱一致：不撕裂、不保证同一瞬间快照 |

### 5.8 异常安全（「不抛异常」口径的落地）

- `acquire` 锁内加载阶段整体 `try/catch`：捕 `const std::exception&` → `failure(unavailable, e.what())`；捕 `...` → `failure(unavailable, "模型解析发生未知异常")`；两种情况均 `load_failures++`、不入缓存；锁由 `std::lock_guard` RAII 保证释放，异常不外泄出公开接口。
- `release`/`unload`/`clear`：只做减计数、`erase`、容器析构，**不做可能失败的分配**；实现若引入分配须在手册注明并评审。
- `noexcept` 成员（`clear`/`stats`/`set_budget`）：`std::mutex::lock` 理论可抛 `std::system_error`，按 **terminate 口径接受**并写入手册（与仓库其他 noexcept 口径一致）。
- 模型析构链（内容容器）全部为 STL 析构，天然 noexcept。

---

## 6. 与先例的差异说明（口径不混用）

| 先例 | 关系与差异 |
|---|---|
| `rhi/asset/gltf_loader`（已弃用，D11） | 核实其为纯 CPU 同步加载器后，按第三轮裁决**仍不复用**——模型解析归 engine 自研；本次仅给它加 deprecated 头注（含移交说明），代码不动。`gltf_model.cpp` 不 include 它。 |
| `rhi/asset/asset_manager`（已弃用，D11） | rhi 侧 GPU 资源缓存（key=path+mesh 名、异步、`shared_ptr` 对外），职责移交本层（CPU 侧格式解析 + 共享分发）。已核实全仓无其他使用方（仅模块内互引），本次**仅加 deprecated 头注**，代码不删不迁；「rhi/asset 退役/回归后端抽象层」另立 backlog 任务。 |
| `rhi/asset/mesh_data.h` + `material_data.h` | **不在弃用范围**：被 `rhi/scene/mesh_node.h`、`rhi/material/**`、`rhi/error_recovery.h` 等渲染侧在用，属 rhi 数据结构而非加载器逻辑；本次一并不动，去留随退役 backlog 另议。 |
| **OBJ 解析（已核实缺口）** | **rhi 无 OBJ 解析器**：`asset_manager.h:436` 的 `.obj/.fbx/.dae` 只是扩展名白名单字符串，`include/rhi` 与 `src/rhi` 均无 `load_obj`/`parse_obj` 实现。⇒ **T3 由 engine 自写最小 OBJ 解析器**（子集见 §8 T3），**不为复用去改 `rhi/asset/**`**。 |
| `AI/inference/model_adapter` + `model_registry` | ML 语义、单例分发、静态注册宏、`find` 返回 `unique_ptr`（不共享）；本层 3D 语义、上层持 `shared_ptr` 的实例分发器（D8）、内部固定路由表（D7）、缓存共享实例。仅借其「基类存路径/元数据 + 按格式派生」的结构先例。 |
| `engine/core/context_host` | 「多逻辑共享一份物理 + 引用计数归还」语义同构；本层以**借出计数**替代物理池 ref 计数，裸指针观察者与「失效条件写死」口径同款。 |
| `engine/core/engine_registry` | **本次不进 runtime TypeRegistry**：分发器由上层持 `shared_ptr`（D8），无全局条目需求，不新增 `engine.model_*` 分组，不触碰 `register_engine_types()` 唯一入口。 |
| `engine/core/engine_loop` 异步加载 | **不接** `load_async`/内存令牌：本层裁决为同步锁内加载（D4/D9）；异步化列为 r2 扩展点。 |

---

## 7. 全局约束（实现时不可违反）

1. **手册硬约定**：目录↔手册同构（一头一本 `.md`）、无聚合头、类 camelCase/函数 snake_case、`#pragma once` + 中文大块头注（含用途/语义要点/线程口径/API 口径）、头源分离（非模板核心落 `.cpp`）。
2. **零 rhi 依赖（D11）**：模型层任何文件不 include rhi 头（连实现 TU 也不）；`rhi/asset/**` 本次只允许对加载器/缓存三头追加 deprecated 头注，不动逻辑、不删代码。
3. **API 口径**：操作类返回 `mylib::result`（含 `result<void>`），谓词/查询返回裸值；公开接口不抛异常（§5.8 落地）；错误日志走 `print(MES::_war/_err, ...)`。
4. **不改禁改文件**：`rhi/asset/**`、`AI/**`、`engine/core/**`、`engine/ecs/**` 现有实现零改动；`engine/README.md` 仅追加条目；`tests/engine/CMakeLists.txt` 仅追加测试注册。
5. **CMake**：仅在 `src/engine/CMakeLists.txt` 的 SOURCES 追加新 `.cpp`；`DEPENDS` 按 **D12** 在 `rhi message runtime` 基础上追加 `parser`（第四轮用户授权，其余不变）。
6. **loader 禁重入**：解析函数不得回调 `modelDispatcher` 公开接口（锁内重入死锁），见 §5.2。
7. **设计分叉 D1–D10**（§1）为用户已裁决项，实现与质量轮不得擅自改判；语义以 §5 为准，发现矛盾须上报用户。

---

## 8. 实现任务拆解（路线 1：模块内共享，收尾统一质量轮）

- [x] **T1 modelFormat**：`model_format.h/.cpp` + `model_format.md`；枚举/`from_extension`（**大小写不敏感**）/`to_string`，覆盖 `.gltf`/`gltf`/`.GLTF`/未知后缀。
- [x] **T2 model 基类**：`model.h/.cpp` + `model.md`；非拷贝非移动、`byte_size()` 纯虚、格式与规范化路径存取。
- [x] **T3 派生类**：`gltf_model.h/.cpp`、`obj_model.h/.cpp`、`pmx_model.h/.cpp` + 各自 `.md`：
  - glTF/GLB：**engine 自有解析器**（D11，不复用 rhi）；**r1 支持子集写死** = 场景/mesh/accessor/bufferView + 外部 `.bin` 缓冲，**不含** Draco/压缩贴图/动画/骨骼；
  - OBJ：engine 自写最小解析器，**r1 支持子集写死** = `v`/`vn`/`vt`/`f`（含多边形三角化与负索引）+ `mtllib`/`usemtl` 名称引用，**不解析 mtl 内容**（材质留扩展点）；
  - **PMX（第四轮 D13/D14/D16 新增）**：engine 自研 PMX 2.0/2.1 解析（二进制；字符串块按头部 encoding 标志 UTF-16LE 或 UTF-8，**统一转 UTF-8**；中文路径经 `file` 模块宽路径读取）；**r1 支持子集写死** = 头 / 顶点 / 面 / 材质 / 材质纹理路径，**骨骼、IK、morph、刚体、关节不实现但结构预留接口**（如实标注扩展点）；`format=pmx` 且路径为**目录** → 扫描目录下全部 `.pmx` 装配 `pmxGroupModel`（组 = 一个缓存条目；目录存在但无任何 `.pmx` → `unavailable`）；`format=pmx` 且路径为文件 → 单模型 `pmxModel`
  - 各解析 TU（glTF/OBJ/PMX）头注写明「禁止回调 `modelDispatcher`」；
  - fbx/dae **不建头**，仅以 D7 路由表缺项 + `unsupported` 如实标注扩展点。
- [x] **T4 modelDispatcher**：`model_dispatcher.h/.cpp` + `model_dispatcher.md`；cacheEntry 头内完整定义、单锁双查、借出记账（配对契约 §5.3）、`enforce_budget()` 两检查点（§5.4）、`stats` 弱一致、错误检查顺序（§5.6）、异常安全（§5.8）、失效口径头注逐字。
- [x] **T5 构建与手册同步**：`src/engine/CMakeLists.txt` 追加 SOURCES、按 D12 追加 `parser` 依赖（DEPENDS 其余不变）；`docs/开发手册/engine/README.md` 追加 asset 分支条目（模块定位 + 依赖树）。
- [x] **T6 验收测试**：`tests/engine/test_model_dispatcher.cpp` + `tests/engine/CMakeLists.txt` 注册；用例 13 条：
  - `share.same_key_returns_same_instance`（D2/D8 共享语义）
  - `lazy.first_use_only_loads`（懒加载：构造不加载，首次 acquire 才加载）
  - `concurrent.double_check_loads_once`（**成功场景**：同 key 并发首载 `loads==1`、两线程同指针）
  - `concurrent.failure_retries`（**失败场景**：不崩溃、各自拿到 failure、允许多次 `load_failures`、不入缓存）
  - `borrow.multiple_acquire_pairs`（两次 acquire 两次 release：第一次 release 后 `borrow==1` 且指针仍受保证，第二次后失效——以「再次 release 返回 `not_found`」断言，不解引用悬空指针）
  - `borrow.block_lru_eviction`（借出>0 不被淘汰）
  - `borrow.release_then_invalid`（可测化：release 归零后条目可被 LRU 淘汰；unload 后 release 返回 `not_found`；**不**解引用悬空指针）
  - `lru.budget_evicts_oldest_unborrowed`（两检查点各一组断言：acquire 返回前触发 + `set_budget` 缩小立即触发）
  - `explicit.unload_removes_and_warns`（**只断言移除结果与 `evictions_explicit` 计数，日志不作强断言**）
  - `format.route_and_unknown_fallback`（D7 路由 + unknown 扩展名兜底含大小写 + fbx/dae unsupported）
  - `error.code_table`（§5.6 顺序全分支，含「fbx/dae 且文件不存在 → unsupported」）
  - `stats.counters_consistent`（**串行无并发**场景断言严格关系；并发场景仅断言不撕裂/不崩溃）
  - `error.exception_safety`（损坏文件/解析器抛异常路径 → `unavailable`、不入缓存、锁可继续使用）
  - 第四轮增补（D13/D15/D16）：fixture 全套入库（自写 `cube.obj`、最小 `.gltf+.bin` 置 `tests/engine/res/models/`）；`tests/engine/CMakeLists.txt` 追加 res → exe 旁 `res/` 复制规则；新增 pmx 用例（单模型加载、目录组加载、中文路径 UTF-8、空目录组 → `unavailable`）

- [x] **T7 rhi/asset 废弃标注（D11）**：`asset_manager.h`、`gltf_loader.h`、`rhi_asset_tests.h` 三头各追加 deprecated 头注（注明职责已移交 `engine::asset` 模型层、退役见 backlog），**不改任何代码逻辑**；`mesh_data.h`/`material_data.h` 不动。

**依赖关系：** T1 → T2 → T3 → T4 → T6；T5 随 T4 一起收口；T7 独立、可随时执行（建议随 T5 收口）。串行推进，每轮结束写检查点。

---

## 9. 验收标准

**本阶段（设计）：** 本文档覆盖用户目标全部要件（基类存格式+位置、按格式派生存内容、分发器非拥有指针、懒加载、多实例共享、路径+格式入参）；D1–D10 全部裁决且无「待定」残留；评审提出的 7 项语义缺口与 6 项次要建议全部落进 §3/§4/§5/§8（见 §10）。

**实现阶段：** ① 新增文件编译通过、`ctest tests/engine` 全绿（含 T6 的 13 条基线用例与第四轮增补的 pmx 用例）；② 手册同构——每个新头有同名 `.md`，`engine/README.md` 已更新；③ 质量轮只读验收通过（口径与手册一致性、失效口径与配对契约逐字落地、禁改文件零改动）；④ `git status` 中本次路径之外无意外变更；⑤ `rhi/asset/**` 仅三头追加 deprecated 头注、零逻辑改动（D11）。

---

## 10. 评审修订记录（2026-10-23 第二轮：有条件通过 → 语义补洞）

评审判定「有条件通过」，要求进入 T1 前补齐语义口径；D1–D10 裁决不变。逐项处置：

| # | 评审问题 | 处置（落点） |
|---|---|---|
| R1【高】 | `release`/重复 `acquire` 配对语义不精确 | §5.3 写死：borrow 为条目级计数、配对契约、多次借出**最后一次 release 后失效**、release 不校验身份；新增测试 `borrow.multiple_acquire_pairs` |
| R2【高】 | `set_budget` 与淘汰触发点双口径矛盾 | §4.4/§5.4 统一为 `enforce_budget()` 两检查点（acquire 成功返回前 + set_budget 缩小立即），消除「缩小后长期不生效」 |
| R3【中高】 | 「恰好加载一次」对失败不成立 | D4/§5.2/§5.5 限定为成功场景；新增测试 `concurrent.failure_retries` |
| R4【中高】 | `stats()` 非一致快照 | §2/§4.4/§5.5 写死「弱一致观测面」；`stats.counters_consistent` 拆串行严格/并发不撕裂两口径 |
| R5【高】 | rhi loader 复用边界未核实 | 已核实 `gltf_loader` 为纯 CPU 同步、`rhi` 无 OBJ 解析器；**后经 D11 改判：一律不复用**，模型解析归 engine 自研（见第三轮），loader 禁回调分发器口径保留（§5.2/§7） |
| R6【中】 | 错误检查顺序未写死 | §5.6 六级顺序 + fbx/dae **先于**文件存在性；`error.code_table` 测试覆盖 |
| R7【中高】 | 异常安全未写 | 新增 §5.8：锁内 try/catch 转 `unavailable`、noexcept terminate 口径、无分配路径 |
| R8【中】 | tests CMake 范围 + 失效测试可测化 | §范围/§3 补 `tests/engine/CMakeLists.txt` 仅追加；`release_then_invalid` 改为可判定断言；`explicit.unload...` 日志不作强断言 |
| M1–M6（次要） | byte_size 公式 / 扩展名与路径大小写区别 / cwd 现场计算 / clear·析构 `_war` / cacheEntry 头内完整定义 / noexcept 与锁 | 分别落 §5.4、§5.1、§5.1、§5.7、§3、§5.8 |

### 第三轮（2026-10-23 用户裁决：rhi 回归后端抽象层，D11）

| # | 用户裁决 | 处置（落点） |
|---|---|---|
| D11 | 抛弃 rhi 加载器逻辑，模型解析/加载由 engine 接管 | §1 增 D11；Tech Stack/§2/§3/§6/§7/T3 改为 **engine 自研解析、模型层零 rhi 依赖**；新增 T7「rhi/asset 加载器/缓存三头 deprecated 标注（仅加注）」；`mesh_data.h`/`material_data.h` 经查被 `rhi/scene`、`rhi/material`、`error_recovery` 在用，**不在弃用范围**；「rhi/asset 退役」列 backlog 另立任务 |

**backlog（另立任务，不在本次范围）：** rhi/asset 退役——`asset_manager`/`gltf_loader` 代码迁移或删除、`mesh_data`/`material_data` 归属重划（engine 模型层 ↔ rhi 渲染侧数据结构）、rhi 手册同步。

### 第四轮（2026-10-24 用户裁决：PMX 模型与模型组、JSON 走自研 parser、测试资源）

用户原话要点：「json现在库正在逐步替换外部到现有的paser中」「自研解析器添加 pmx模型与pmx模型组的加载。资源位于 tests\engine\res 下的 models\茜特拉莉_夏日，构建时 cmake 复制 res 到输出目录」「注意 utf-8兼容性，另外 obj需要自行编写一个立方体文件做测试」。逐项裁决：

| # | 裁决 | 处置（落点） |
|---|---|---|
| D12 | **JSON 来源 + DEPENDS 授权**：glTF 的 JSON 用自研 `parser::json::json_value`（`mylib_parser`，非 nlohmann）；经核查 `mylib_parser` 不在 `rhi message runtime` 传递链内（rhi 只 PUBLIC 传 nlohmann），用户**明确授权 engine `DEPENDS` 追加 `parser`**，豁免原「DEPENDS 不变」约束 | §范围/§Tech Stack/§3/§7.5/T5 改为「追加 SOURCES + 追加 parser」；glTF 实现不 include nlohmann |
| D13 | **PMX 支持**：`modelFormat` 追加 `pmx`（末位，既有值不动）；PMX 2.0/2.1 由 engine 自研解析；**r1 子集 = 头/顶点/面/材质/材质纹理路径**，**骨骼/IK/morph/刚体/关节不实现但留接口**（用户：「骨骼不是当前阶段，但注意留接口」） | §4.1 枚举、§3 文件清单（`pmx_model.h/.cpp` + `pmx_model.md`）、§8 T3 |
| D14 | **模型组 = 目录**：`format=pmx` + 目录路径 → 扫描目录全部 `.pmx` 装配 `pmxGroupModel`（组是一个缓存条目）；单文件 → `pmxModel`；目录存在但无 `.pmx` → `unavailable` | §3/§8 T3/T6 增补用例 |
| D15 | **测试资源**：PMX 资源 `tests/engine/res/models/茜特拉莉_夏日/` 已在库（只读，不改）；**自写 `cube.obj`**（用户点名）与**最小 `.gltf+.bin`** 入库 `tests/engine/res/models/`；构建时把 `tests/engine/res/` 复制到 **exe 旁 `res/`**（与 `config/language.h` 的 `exe_dir/res` 惯例一致），规则只追加在 `tests/engine/CMakeLists.txt` | §范围/§3/§8 T6 |
| D16 | **UTF-8 兼容**：PMX 字符串（UTF-16LE/UTF-8 双编码标志）统一转 UTF-8；中文文件名路径经 `file` 模块宽路径读取（`mylib_file` 已经 `rhi PUBLIC` 传递，在链内）；fixture 中文目录名同口径 | §8 T3、手册与头注注明 |

**与原约束的冲突处置（记录在案）：** ①「engine CMake `DEPENDS rhi message runtime` 不变」→ 被 D12 用户授权覆盖（仅追加 `parser`）；②「`tests/engine/CMakeLists.txt` 仅追加测试注册」→ 被 D15 覆盖（增 res 复制规则）；③ §4.1 枚举定稿 → 被 D13 追加 `pmx`（末位追加，不改既有值）。其余 D1–D11 与 §5 逐字语义不变。

### 第五轮（2026-10-24 质量轮收口澄清：三处授权追认，零语义改判）

T1–T4 交付后经 q3/q4 独立验收提出的三处「计划字面 vs 实现口径」收口，均经 2026-10-24 用户授权追认；仅在原条款处**追加澄清文字**，D1–D16 与 §5 其他语义零改动：

| # | 澄清 | 处置（落点）与出处 |
|---|---|---|
| E1 | 派生类头允许 include `mylib/result.hpp`（parse 入口须在派生类头中声明且返回 `mylib::result`）；`model_dispatcher.h` 允许额外依赖 `<string>/<string_view>/<atomic>`（cacheEntry `std::string path` / §4.4 `string_view` 参数 / §5.5 `atomic` 计数器所必需） | §3 头依赖约束句后追加「依赖白名单澄清追认」一段；出处：q3 R-Q3-1（最小豁免裁定）+ q4 计划外决策①「可接受（最小豁免）」+ 2026-10-24 用户授权追认 |
| E2 | 路径规范化为**无状态计算**，允许在**锁外**执行（实现如此；§5.2 第 1 条的检查顺序、错误码与计数口径逐字不变） | §5.2 追加第 5 条；出处：q4 Q4-1（行为等价、§5.5 关键区清单不含规范化）+ 2026-10-24 用户授权 |
| E3 | byte_size 消双解：含 `std::string`/STL 容器成员的结构体元素按**成员递归**计量（string 按 `size()`、容器按 `size()*sizeof(元素)`、`std::array` 计 `size()*元素宽度`、行内标量与指针/对齐填充不计） | §5.4 公式后追加澄清行；出处：q3 ⑥ 裁定「逐成员递归是公式唯一自洽读法、不偏离原意」+ 2026-10-24 用户授权 |
