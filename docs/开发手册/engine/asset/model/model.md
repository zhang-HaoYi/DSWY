# model 开发手册

> 模块文件：`include/engine/asset/model/model.h` + `src/engine/asset/model/model.cpp`
> 职责：定义模型层抽象基类 `engine::asset::model`——**只存「什么格式、在哪」**（`format_` + `path_`），不持有格式内容；提供通用查询 `format()` / `path()` / `byte_size()`（纯虚），并以「非拷贝非移动」钉死实例地址稳定性。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model_format.md](./model_format.md)（format_ 字段的枚举口径）、[./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) / [./pmx_model.md](./pmx_model.md)（格式内容派生类）、[./model_dispatcher.md](./model_dispatcher.md)（唯一 owner 与借出/失效口径，T4）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类结构与状态](#3-类结构与状态)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T2）](#6-验收点对照计划-t2)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model_format.md](./model_format.md) | 格式枚举 `modelFormat` + 扩展名推断 | 本类 `format_` 字段的类型与取值口径（`unknown/gltf/glb/obj/fbx/dae/pmx`） |
| [./gltf_model.md](./gltf_model.md) / [./obj_model.md](./obj_model.md) / [./pmx_model.md](./pmx_model.md) | 各格式**内容**派生类（T3） | 继承本类，`byte_size()` 在此实现、格式特有访问器只加在派生类 |
| [./model_dispatcher.md](./model_dispatcher.md) | 懒加载共享缓存分发器（T4） | 以 `unique_ptr<model>` 作缓存唯一 owner、构造/析构在锁内、对外发非拥有裸指针 |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

**分工边界（计划 §2 边界 1，用户设计原话）：**

1. `model` 基类**只管「这是什么格式、在哪」**，不持有格式内容；格式内容（glTF 场景树/网格/材质、OBJ 顶点/面/mtllib 引用）**只存在于派生类**，且随派生类各自布局（`gltfScene` / `objDocument`）。
2. 基类**不做**格式推断、不做路径归一、不做文件系统访问：`unknown` 推断与三步路径规范化（§5.1）发生在分发器 `acquire`，规范化结果作为构造参数传入。
3. 基类**不参与**缓存与借出记账本身，但通过「非拷贝非移动」为记账提供地址稳定性前提（见 §5.1）。
4. 本层**零 rhi 依赖**（D11）：`model.h` 只依赖同目录 `model_format.h` 与标准库，不 include 任何 rhi 头，实现 TU 同样如此。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/model.h>
```

头文件内部引入（全部为标准库 + 同目录头，无仓内重依赖）：

```text
model.h
├── model_format.h → modelFormat（format_ 字段类型 / 构造入参）
├── <cstddef>      → size_t（byte_size 返回类型）
└── <string>       → std::string（path_ 字段 / 构造入参）

src/engine/asset/model/model.cpp（实现 TU）
├── engine/asset/model/model.h → 本头
└── <utility>      → std::move（构造按值接管 path 参数）
```

| 依赖 | 用途 |
|---|---|
| `model_format.h` | `modelFormat` 枚举（唯一格式口径） |
| `<cstddef>` / `<string>` | `size_t` 返回类型、`std::string` 路径成员 |
| `mylib_engine` | 编译进该静态库（T5 构建轮追加 SOURCES 后生效） |
| rhi / message / runtime | **不需要**（零 rhi 依赖，D11；无日志、无 result、无注册表） |

编译标准 C++20（仓库变量 `MYLIB_CXX_STANDARD`）。头源分离：构造/析构与两个查询的实现落 `model.cpp`（虚析构为 vtable key function，必须在 TU 定义）。

## 3. 类结构与状态

```cpp
namespace engine::asset {

class model {
public:
    model(modelFormat format, std::string path);
    virtual ~model();

    model(const model&) = delete;                    // 内容地址被缓存 key 与借出记账依赖，禁移动
    model& operator=(const model&) = delete;
    model(model&&) = delete;
    model& operator=(model&&) = delete;

    modelFormat format() const noexcept;             // 谓词口径：裸值
    const std::string& path() const noexcept;        // 规范化后的路径（缓存 key 的路径半区）
    virtual size_t byte_size() const noexcept = 0;   // 内容字节估算（LRU 预算的计量单位，公式见 §5.4）

protected:
    modelFormat format_;
    std::string path_;
};

} // namespace engine::asset
```

| 成员 | 类型 | 语义 | 可变性 |
|---|---|---|---|
| `format_` | `modelFormat`（protected） | 本实例的格式（缓存 key 的格式半区） | 构造后只读 |
| `path_` | `std::string`（protected） | **规范化后**的模型路径（缓存 key 的路径半区） | 构造后只读 |

- 基类状态就这两个字段，**不持格式内容、不持解析产物、不持任何锁或全局态**。
- `protected` 而非 `private`：派生类的 `byte_size()` 实现按格式内容计量时无须回读基类字段（各自有自己的内容成员），字段开放仅为派生类构造时经基类构造函数传入、口径统一。
- 抽象类：`byte_size()` 纯虚 ⇒ **不可直接实例化**，只能以派生类实例存在、以 `model*` 观察。

## 4. API 参考

**API 口径总则（计划 §7.3）：** 本类三个查询全部是**谓词/查询类 → 返回裸值**（`modelFormat` / `const std::string&` / `size_t`），不返回 `mylib::result`（`result` 留给分发器 `acquire/release/unload` 等操作类接口）、不抛异常、不打日志；无任何操作类接口。

### 4.1 `model(modelFormat format, std::string path)`

| 项 | 口径 |
|---|---|
| 参数 | `format` —— 该实例的格式（枚举值原样存入，**本类不校验、不推断**，`unknown` 亦可原样存入）；`path` —— **已规范化**的路径，按值传入、构造时 `std::move` 接管进 `path_` |
| 前置条件 | `path` 应当是分发器 §5.1 规范化三步之后的结果（`/` 归一、`lexically_normal`、cwd 绝对化；大小写不归一）；直接手工构造时该前置由调用方保证，本类不补做归一 |
| 语义 | 只存两个字段；**不读文件、不探测内容、不打日志、不分配格式内容** |
| 可见性 | 公开（派生类构造函数经基类初始化列表调用；分发器 loader 在锁内构造派生类实例，T4） |

### 4.2 `virtual ~model()`

| 项 | 口径 |
|---|---|
| 形态 | **虚析构**，定义落在 `model.cpp`（key function：vtable 在本 TU 发出） |
| 语义 | 经基类 `model*` 删除派生类实例走完整析构链（内容容器均为 STL 析构，天然 noexcept）——分发器以 `unique_ptr<model>` 持有唯一实例（T4），该删除路径依赖此虚析构 |
| 失效联动 | 分发器析构/清缓存时逐条目删除实例；已发裸指针随实例销毁失效——**失效条件以分发器手册为准**（§5.3 预告，见 §5.4） |

### 4.3 `modelFormat format() const noexcept`

| 项 | 口径 |
|---|---|
| 返回 | 裸枚举值（谓词口径，不返回 `result`） |
| 语义 | 构造时传入什么返回什么，**恒定不变**；不推断、不回查扩展名、不探测文件内容 |
| 副作用 | 无 |

### 4.4 `const std::string& path() const noexcept`

| 项 | 口径 |
|---|---|
| 返回 | `path_` 的 const 引用（裸引用口径，不返回 `result`；引用有效期 = 实例生命周期） |
| 语义 | **规范化后的路径**（缓存 key 的路径半区）；本类只原样持有，归一动作发生在分发器 `acquire`（计划 §5.1，每次现场计算、不缓存 cwd 快照） |
| 大小写 | 路径半区**大小写不归一**（跨平台保守）；与 `from_extension` 的扩展名大小写不敏感是两回事，见 [./model_format.md §5.1](./model_format.md) |
| 副作用 | 无 |

### 4.5 `virtual size_t byte_size() const noexcept = 0`

| 项 | 口径 |
|---|---|
| 形态 | **纯虚**，基类**无实现体** |
| 返回 | 该实例格式内容的字节估算（裸 `size_t`，不返回 `result`） |
| 角色 | **LRU 预算的计量单位**：`stats.bytes` = 各缓存条目 `byte_size()` 之和，`enforce_budget()` 以它对比预算淘汰（计划 §5.4，T4 分发器） |
| 计量归属 | **公式与实现全部归派生类**（T3 `gltfModel`/`objModel` 的 override）；基类不提供默认值、不代为计量（基类本就没有内容可计量） |
| 副作用 | 无（`const noexcept`，只读快照式估算） |

### 4.6 拷贝/移动四函数（全部 `= delete`）

拷贝构造、拷贝赋值、移动构造、移动赋值一并删除——理由见 §5.1；编译期即拒绝，不产生运行期分支。

## 5. 行为详解

### 5.1 为什么非拷贝非移动（计划 §4.2 注释 + §3 + §5.3）

| 理由 | 展开 |
|---|---|
| **地址 = 借出记账的钥匙** | 分发器 `release(model*)` / 借出计数按**裸指针反查缓存条目**（`cacheEntry.content.get()`），`borrow` 增减、LRU 可淘汰性判定全系于「同一个地址」；实例一旦被移动，`unique_ptr` 指向的地址与记账对象分离，记账错乱 |
| **地址 = 共享缓存的「同一份」语义** | 多个外部组件经同一分发器 `acquire` 同 key 拿到**同一个 `model*`**（D2/D8 共享语义）；若实例可移动/拷贝，「同一份实际模型」就不成立（拷贝会造出第二份内容、移动会让已发指针悬空） |
| **唯一 owner 是分发器** | 缓存以 `unique_ptr<model>` 持有唯一实例，构造/析构是分发器的记账动作（T4 锁内）；基类层面留出拷贝/移动通道等于绕过 owner |
| **对齐仓库先例** | 同 `modelDispatcher` 自身「非拷贝非移动」（计划 §4.4，对齐 world 先例）——有状态、持资源的类型一律不拷不移 |

> 注：`model` 自身可移动**并不**让派生类自动可移动的语义（隐式移动会被 `= delete` 抑制），此处直接在基类封死，不给派生类留口子。

### 5.2 `byte_size()` 计量语义与 §5.4 公式预告（实现归派生类）

- **角色**：LRU 预算（`enforce_budget()`）的计量单位；分发器 `stats.bytes` 为条目 `byte_size()` 之和（计划 §5.4）。
- **公式预告（计划 §5.4 写死，测试可复算；本模块只预告，实现落 T3 派生类）**：
  1. 各内容容器按 `size() * sizeof(element)` 计，**非 capacity**；
  2. `std::string` 按 `size()` 计，**非 capacity**；
  3. **不含**对象自身开销、指针与对齐填充。
- 基类**不提供默认实现**：基类无内容，任何默认值都是谎报；派生类按各自格式内容结构（`gltfScene` / `objDocument`）逐容器套公式求和。
- 口径边界：这是**内容字节估算**，不是实例的进程内存增量（不含 vtable/成员字符串对象开销），别拿它对 RSS。

### 5.3 线程口径

| 项 | 口径 |
|---|---|
| 只读访问 | 基类实例**构造后只读**（`format_`/`path_` 恒定）；`format()` / `path()` / 派生类实现的 `byte_size()`（`const noexcept` 只读）**可被多线程并发调用**，安全 |
| 构造/析构 | 由**分发器在单 mutex 锁内管理**（计划 D9：单锁护表 + 加载在锁内）——**T4 预告措辞**，锁粒度、加载时序、失败重试等细节以分发器头注与手册为准，本手册不越权定义 |
| 本类自身 | 无锁、无共享可变状态、无全局态、不加 `mutable` 缓存 |
| 边界 | 本类不承诺「同一实例被并发构造两次」之类的用法——实例只应由分发器 loader 在锁内构造一次（T4）；绕过分发器手工并发构造同一派生类属调用方契约问题 |

### 5.4 失效与借出（计划 §5.3 铺垫，细节以分发器为准，不越权）

本头/本手册**只约定基类侧前提**，完整失效口径归 T4 分发器：

- **前提（本模块钉死）**：地址稳定（非拷贝非移动）+ 构造后只读。
- **预告（分发器 T4 定稿）**：每次 `acquire` 成功须恰好配对一次 `release`；有效区间 = `acquire` 成功返回后到「使该条目 `borrow` 归零的那次 `release`」之前；`unload`/`clear`/分发器析构/LRU 淘汰使已发指针失效；**跨帧/跨系统持有必须重新 `acquire`，不要缓存裸指针**。
- 本类不提供任何「自证存活」手段（无 generation、无 token）——防悬空靠 D3 裸指针 + 写死失效口径（对齐 `engineLoop::token()` 先例）。

## 6. 验收点对照（计划 §8 T2）

T2 验收点原文：`model.h/.cpp + model.md；非拷贝非移动、byte_size() 纯虚、格式与规范化路径存取。`

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| `model.h` / `model.cpp` / `model.md` 三件套 | 头源分离，虚析构与查询实现落 `.cpp` | §2 引入方式与依赖 |
| 非拷贝非移动 | 拷贝/移动构造与赋值全部 `= delete`，四条理由写死 | 头注「语义要点」第 1 条 + §5.1 + §4.6 |
| `byte_size()` 纯虚 | 纯虚、基类无实现体、计量归派生类 | §4.5 + §5.2 + 头注「语义要点」第 4 条 |
| 格式存取 | `format() const noexcept` 谓词返回裸值，构造后恒定 | §4.3 + 头注「语义要点」第 2 条 |
| 规范化路径存取 | `path() const noexcept` 返回 const 引用，本类只持不归一 | §4.4 + 头注「语义要点」第 3 条 |
| 头依赖约束 | 仅 `model_format.h` + `<cstddef>`/`<string>`，零 rhi（D11） | §2 依赖表 + 头注「API 口径」段 |
| 中文四段式头注 | 用途 / 语义要点 / 线程口径 / API 口径 | `model.h` 头部横幅 |

配套测试：计划 T6 `tests/engine/test_model_dispatcher.cpp` 覆盖（含格式/路径存取与向下转型取内容）；**本轮 T2 不建测试文件**（测试随 T6 落地，CMake 亦不动）。

## 7. 常见问题

> ⚠️ `model` 是抽象类，不能直接实例化（`byte_size()` 纯虚）；要拿实例只能经分发器 `acquire`（T4）拿到派生类对象的 `model*`，再按 `format()` 向下转型取格式内容。

> ⚠️ 不要拷贝、不要移动 `model`（编译期直接拒绝）：实例地址是借出记账与「同一份共享模型」语义的钥匙，地址一变 `release` 反查与共享判定全部错乱。见 §5.1。

> ⚠️ `path()` 返回的是**规范化后的路径**，但归一动作**不在本类**：分发器在 `acquire` 时现场计算（含 cwd 绝对化，调用方中途 `chdir` 后同名相对路径视为不同 key）；绕过分发器手工构造时，传入什么存什么，前置由调用方保证。

> ⚠️ 不要缓存裸 `model*` 跨帧/跨系统使用：有效区间与失效事件（borrow 归零的 release、unload/clear、分发器析构、LRU 淘汰）由分发器写死（计划 §5.3，T4 落地），本类不提供存活校验；跨帧持有必须重新 `acquire`。

> ⚠️ `byte_size()` 是内容字节**估算**（§5.4 公式：容器 `size()*sizeof(element)`、string 按 `size()`、不含对象自身开销/指针/对齐填充），不是实例的内存增量，别拿它对 RSS 或做精确分配记账。
