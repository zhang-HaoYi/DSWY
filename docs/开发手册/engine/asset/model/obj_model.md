# obj_model 开发手册

> 模块文件：`include/engine/asset/model/obj_model.h` + `src/engine/asset/model/obj_model.cpp`
> 职责：定义 OBJ 内容结构（`objVertex` / `objDocument`）与派生类 `engine::asset::objModel`，并提供 **engine 自写最小 OBJ 解析入口 `parse_obj`**（D11：rhi 无 OBJ 通路，由 engine 自写；零 rhi 依赖、零第三方 OBJ 库）。
> 交叉链接：[../README.md](../../README.md)（engine 分支总览）、[./model.md](./model.md)（基类格式/位置口径）、[./model_format.md](./model_format.md)（`modelFormat::obj` 枚举）、[./gltf_model.md](./gltf_model.md)（同轮 glTF 派生类）、[./model_dispatcher.md](./model_dispatcher.md)（loader 调用方与禁重入，T4）

目录

1. [模块定位](#1-模块定位)
2. [引入方式与依赖](#2-引入方式与依赖)
3. [类结构与状态](#3-类结构与状态)
4. [API 参考](#4-api-参考)
5. [行为详解](#5-行为详解)
6. [验收点对照（计划 §8 T3 前半）](#6-验收点对照计划-t3-前半)
7. [常见问题](#7-常见问题)

## 1. 模块定位

| 相邻模块 | 分工 | 与本模块的关系 |
|---|---|---|
| [./model.md](./model.md) | 基类 `model`（格式 + 位置） | 本类继承它；`byte_size()` 在此实现、`document()` 只加在派生类 |
| [./model_format.md](./model_format.md) | 格式枚举 `modelFormat` | `format_` 恒为 `modelFormat::obj` |
| [./gltf_model.md](./gltf_model.md) | glTF 派生类（同轮 T3 前半） | 同构的「内容结构 + 派生类 + 解析入口」形态 |
| [./model_dispatcher.md](./model_dispatcher.md) | 懒加载共享缓存分发器（T4） | loader 在其单 mutex **锁内**调用 `parse_obj` 并构造本类；**本模块禁止回调其公开接口** |
| [../README.md](../../README.md) | 分支公共硬约定 | 目录↔手册同构、一头一本 .md、类 camelCase/函数 snake_case、头源分离 |

**分工边界（计划 §2 边界 1、D11、§6 OBJ 缺口）：**

1. 基类只存格式与位置；**OBJ 顶点/三角索引/mtl·usemtl 名称引用只存在于 `objDocument`**，随 `objModel` 实例持有。
2. **解析归 engine 自写**（D11/§6）：`rhi` 无 OBJ 解析通路（`asset_manager.h` 的 `.obj` 只是扩展名白名单），本 TU 自写最小解析器，不为复用去改 `rhi/asset/**`，不 include 任何 rhi 头。
3. **不解析 mtl 内容**：`mtllib` 只登记文件名、`usemtl` 只登记材质名（材质参数与分派是扩展点，随 r2+ 另议）。
4. 解析产物为 engine 自有 CPU 侧内容结构（STL/POD 轻量布局，值成员放头文件）。
5. fbx/dae 不建头（D7 路由表缺项 + `unsupported`）；PMX 为 T3 后半（下一轮），本模块不涉。

## 2. 引入方式与依赖

```cpp
#include <engine/asset/model/obj_model.h>
```

头文件内部引入：

```text
obj_model.h
├── model.h                    → 基类（构造入参格式 + 路径）
├── ../../../mylib/result.hpp  → mylib::result（parse_obj 返回类型）
└── <array> / <cstdint> / <string> / <vector> → 内容结构与成员
    （file 重依赖不进本头——仅实现 TU 引入）

src/engine/asset/model/obj_model.cpp（实现 TU）
├── engine/asset/model/obj_model.h → 本头
├── file/file.hpp                  → read_text 宽路径/UTF-8 读取 + io_error
└── <charconv> / <cmath> / <cstdint> / <string> / <string_view> /
    <unordered_map> / <utility> / <vector>
```

| 依赖 | 用途 |
|---|---|
| `model.h` / `model_format.h` | 基类与 `modelFormat::obj` |
| `mylib/result.hpp` | `parse_obj` 的操作类返回（§7.3 API 口径） |
| `file/file.hpp` | 宽路径读取（`read_text` UTF-8 + 剥 BOM；路径经 `std::u8string` → `fs::path`，中文路径安全） |
| parser / rhi / nlohmann | **不需要**（本模块无 JSON；零 rhi、零 nlohmann，D11/D12） |

编译标准 C++20。头源分离：构造/`byte_size()`/`document()`/`parse_obj` 与全部解析内部组织落 `obj_model.cpp`。

## 3. 类结构与状态

```cpp
namespace engine::asset {

struct objVertex {
    std::array<float, 3> position{0, 0, 0};  // v（必有）
    std::array<float, 3> normal{0, 0, 0};    // vn；该角无 vn → 零（r1 不做 has-flag）
    std::array<float, 2> uv{0, 0};           // vt；该角无 vt → 零（同上）
};                                           // 32 字节 = 8 个 float，无对齐填充

struct objDocument {
    std::vector<objVertex> vertices;         // f 角标 (v,vt,vn) 组合去重展开（首现顺序）
    std::vector<uint32_t> indices;           // 扇形三角化后的三角形索引（每 3 个一角）
    std::vector<std::string> material_libs;  // mtllib 引用的 .mtl 文件名（不解析 mtl 内容）
    std::vector<std::string> material_names; // usemtl 材质名（首次出现去重登记；分派为扩展点）
};

class objModel final : public model {
public:
    objModel(std::string path, objDocument doc);
    size_t byte_size() const noexcept override;
    const objDocument& document() const noexcept;
private:
    objDocument document_;
};

mylib::result<objDocument> parse_obj(const std::string& path);

} // namespace engine::asset
```

| 成员 | 语义 | 可变性 |
|---|---|---|
| `document_`（private） | 解析产物文档（`objModel` 唯一自有状态） | 构造后只读 |
| `format_`（protected，基类） | 恒为 `modelFormat::obj`（构造时传入） | 构造后只读 |
| `path_`（protected，基类） | 分发器规范化的路径（原样接管，不归一） | 构造后只读 |

**`material_libs` vs `material_names`（两者不混）：** 前者是 `mtllib` 行列出的 **.mtl 文件名**（可能一行多个，按出现顺序全量登记）；后者是 `usemtl` 引用的 **材质名**（按首次出现去重，给出稳定下标）。mtl 文件内容一律不读。

## 4. API 参考

**API 口径总则（计划 §7.3）：** 查询类返回裸值（`const objDocument&` / `size_t`），操作类（解析）返回 `mylib::result`；公开接口不抛异常、不打日志（错误日志归分发器）。

### 4.1 `objModel(std::string path, objDocument doc)`

| 项 | 口径 |
|---|---|
| 参数 | `path` 按值接管（`format_` 恒为 `obj`，不做扩展名推断）；`doc` 按值接管进 `document_` |
| 可见性 | 公开（分发器 loader 在锁内构造，T4；测试/冒烟可直接构造） |

### 4.2 `size_t byte_size() const noexcept override`

见 §5.4 公式；`noexcept` 只读估算，无分配。

### 4.3 `const objDocument& document() const noexcept`

返回文档的 const 引用（裸引用口径；有效期 = 实例生命周期）；调用方通常经 `dynamic_cast<objModel*>` 后调用。

### 4.4 `mylib::result<objDocument> parse_obj(const std::string& path)`

| 项 | 口径 |
|---|---|
| 参数 | UTF-8 路径字符串（分发器规范化路径原样传入） |
| 成功 | `ok()==true`；**空文件/纯注释文件 = 成功的空文档**（不是错误） |
| 失败错误码 | `invalid_argument`（空路径）；`io_error`（读文件失败，含 not_found 语义）；`parse_error`（语法损坏，message 带**行号**，如「第7行：f 的 v 索引 99 越界（当前 v 表 3 个）」） |
| 异常 | **不抛**：装配过程可能抛出的 `std::exception` 在实现内捕获转 `parse_error`；未知异常转同码（计划 §5.8 口径） |
| 线程 | 无共享态，可并发调用（各自独立读文件） |
| T4 映射 | 按计划 §5.6：文件不存在由分发器**存在性预检**先判 `not_found`；本函数任何失败 → `unavailable`，message 带本层详情 |

## 5. 行为详解

### 5.1 解析通路

```text
parse_obj(path)
 ① UTF-8 路径 → std::u8string → fs::path（宽路径；非法 UTF-8 → io_error）
 ② file::read_text(UTF-8) 读文本（失败 → io_error；自动剥离 UTF-8 BOM）
 ③ 逐行：去 '\r' → 行内 '#' 起注释截断 → 跳过前导空白 → 空行跳过
 ④ 行尾 '\' → parse_error（r1 不支持行续接，不静默截断几何）
 ⑤ 取指令词 + 参数 token，分派：
      v  x y z [w|色…]   → ≥3 个数值，取前 3（第 4 列起忽略）
      vn x y z            → ≥3 个数值
      vt u [v] [w]        → ≥1 个数值（v 缺省 0；第 3 列起忽略）
      f  v/vt/vn …        → ≥3 角；索引 1 基、负值按当前表长、0 非法；
                            (v,vt,vn) 组合去重展开顶点；扇形三角化 (0,i,i+1)
      mtllib a.mtl b.mtl  → 逐个登记文件名（不读内容）
      usemtl <名称>       → 名称可含空格，取整行余文；首次出现去重登记
      其余（o/g/s/l/p/vp…）→ 跳过不报错（OBJ 宽容惯例）
 ⑥ 数值一律 from_chars + 有限性校验（拒绝 nan/inf），失败 → 行号 + token 详情
```

### 5.2 r1 支持子集（写死，计划 §8 T3）

| 支持 | 语义细节 | 不在 r1（明确口径） |
|---|---|---|
| `v` / `vn` / `vt` / `f` | 多边形**扇形三角化**；**负索引**按当前表长解析；`v/vt`、`v//vn`、`v/vt/vn` 三种角标 | mtl **内容**（材质留扩展点） |
| `mtllib` / `usemtl` 名称引用 | mtllib 一行多个全量登记；usemtl 首现去重 | 材质按面/按三角的**分派**（`material_names` 只是名称表，扩展点） |
| 未知指令跳过 | `o`/`g`/`s`/`l`/`p`/`vp` 等静默忽略 | 行续接（行尾 `\`）→ **明确失败** |
| 缺 vn/vt 的角 | 零值填充（不做 has-flag，`objVertex` 保持 32B 无填充） | 顶点色 / `v` 第 4 列 w（忽略） |
| 编码 | 内容按 UTF-8（剥 BOM）；路径宽字符打开（中文路径安全） | GBK/UTF-16 内容不转换（可能乱码） |

### 5.3 禁重入与线程口径（计划 §5.2 第 4 条、§7.6，逐字写死）

> **本 TU 的解析函数（loader）禁止回调 `modelDispatcher` 的任何公开接口**（`acquire`/`release`/`unload`/`clear`/`set_budget`/`stats`）——loader 在分发器单 mutex **锁内**执行，锁内重入 = 死锁。该禁令同时写在 `obj_model.cpp` 头注与本手册。

| 项 | 口径 |
|---|---|
| `parse_obj` | 无全局态、无可变静态，可并发调用 |
| `objModel` 实例 | 构造后只读；`document()`/`byte_size()` 可多线程并发读 |
| 构造/析构 | 由分发器单 mutex 锁内管理（D9，T4 落地） |
| 失效口径 | 归分发器（§5.3 借出/失效，T4）；本类不提供存活校验 |

### 5.4 `byte_size()` 计量（计划 §5.4 公式，测试可复算）

```text
byte_size = vertices.size() * sizeof(objVertex)     // 32B，无对齐填充，整块计
          + indices.size()  * sizeof(uint32_t)
          + Σ material_libs[i].size()               // std::string 按 size()（非 capacity）
          + Σ material_names[i].size()
```

不含对象自身开销、指针与对齐填充。冒烟手算样例（立方体 fixture：24 顶点 / 39 索引 / `"cube.mtl"` 8B / `"front"`5B+`"back"`4B）= 768 + 156 + 8 + 9 = **941**。

### 5.5 索引与三角化语义

| 规则 | 定义 |
|---|---|
| 索引基 | OBJ 恒 1 基；`0` 非法 → parse_error |
| 负索引 | `-k` = 当前行为止对应表的第 `count-k+1` 个（相对当前表长）；越界 → parse_error（带行号与表长） |
| 顶点展开 | 以 `(v, vt, vn)` 三元组去重（缺项记 -1）；同一几何角在多面复用同一展开顶点 |
| 三角化 | n 角面 → 扇形 `(0, i, i+1)`，`i = 1..n-2`；索引按展开顶点序写入 |
| 一致性 | `indices` 中的值恒 `< vertices.size()`（展开时构造保证） |

### 5.6 边界行为

| 情形 | 行为 |
|---|---|
| 路径为空 | `invalid_argument`（先于一切文件系统访问） |
| 文件不存在 / 不可读 | `io_error`（message 含「文件不存在」语义；T4 预检时归 `not_found`） |
| 空文件 / 纯注释 | 成功，空文档（`vertices/indices` 空） |
| `f` 不足 3 角 / 角标 0 或越界 / v·vn·vt 数值非法 | `parse_error` + 行号定位 |
| 行尾 `\`（行续接） | `parse_error`（r1 不支持，明确失败） |
| 含 `#` 的行 | 行内截断（`#` 起注释；含 `#` 的材质名会被截，罕见场景如实注明） |

## 6. 验收点对照（计划 §8 T3 前半）

T3 验收点原文（OBJ 部分）：`OBJ：engine 自写最小解析器，r1 支持子集写死 = v/vn/vt/f（含多边形三角化与负索引）+ mtllib/usemtl 名称引用，不解析 mtl 内容（材质留扩展点）；各解析 TU 头注写明「禁止回调 modelDispatcher」。`

| 验收点 | 本模块对应口径 | 手册/头注位置 |
|---|---|---|
| `obj_model.h` / `.cpp` / `.md` 三件套 | 头源分离，解析内部与实现全落 `.cpp` | §2 引入方式与依赖 |
| engine 自写最小解析器（D11，rhi 无 OBJ 通路） | 零 rhi include；不改 `rhi/asset/**` | §1 边界 2 + §2 依赖表 |
| r1 子集：`v`/`vn`/`vt`/`f` | 指令分派 + 数值/行号校验 | §5.1 + §5.2 |
| 多边形三角化 | 扇形 `(0,i,i+1)` | §5.5 |
| 负索引 | 相对当前表长、0 非法、越界报行号 | §5.5 |
| `mtllib`/`usemtl` 名称引用 | 两个独立名称表（文件名 vs 材质名去重） | §3 + §5.2 |
| 不解析 mtl 内容（材质留扩展点） | 只登记名称，零文件读取 | §1 边界 3 + §5.2 |
| UTF-8 / 宽路径口径（D16 同款） | `std::u8string` → `fs::path` → `file::read_text` | §2 + §5.1 步骤 ①② |
| `byte_size()` §5.4 | 四行公式 + 手算样例 941 | §5.4 |
| 头注写明禁重入与 r1 子集边界 | `obj_model.cpp` 头注 + 本手册逐字 | §5.3 |
| 中文四段式头注 | 用途 / 语义要点 / 线程口径 / API 口径 | `obj_model.h` 头部横幅 |

配套测试：计划 T6 `tests/engine/test_model_dispatcher.cpp` + 自写 `cube.obj` fixture（归 T6 入库）；**本轮不建测试、不动 CMake**，验证为 %TEMP% 行为冒烟（见检查点）。

## 7. 常见问题

> ⚠️ 解析函数（loader）**禁止回调 `modelDispatcher` 公开接口**：它在分发器单 mutex 锁内执行，重入 `acquire`/`release`/`unload`/`clear` = 死锁（计划 §5.2 第 4 条）。见 §5.3。

> ⚠️ 不要"顺手"解析 mtl：`mtllib`/`usemtl` 只做名称引用（计划写死「不解析 mtl 内容，材质留扩展点」）；需要材质参数时应另立任务扩子集，并同步改本手册 §5.2 与头注。

> ⚠️ `objVertex` 缺 vn/vt 的角是**零值**，没有 has-flag——这是 r1 口径（保持 32 字节无填充 POD，让 `size()*sizeof` 计量干净）。需要区分「法线为 0」与「无法线」时再扩结构（`byte_size` 公式须同步改）。

> ⚠️ `material_names` 只是 usemtl 名称表，**不含按面/按三角的材质分派**（扩展点）；拿 `indices` + `vertices` 渲染时不要假设存在材质边界信息。

> ⚠️ 内容按 UTF-8 读取（剥 BOM），路径按 UTF-8 → 宽字符打开：中文路径安全，但 **GBK 编码的 .obj 内容不转换**（非 ASCII 材质名可能乱码）；`#` 起行内注释，含 `#` 的材质名会被截断。

> ⚠️ 行尾 `\`（行续接）r1 **明确失败**而不是静默只取半行——长 `f` 行请拆行或换写法；`byte_size()` 同样是内容字节估算（§5.4），别拿它对 RSS。
