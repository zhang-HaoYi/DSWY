# engine ECS 组件 · 实施指导文档

日期：2026-10-21。当前阶段：**指导文档（实现未开始）**。阶段编号：**r5**（承接 r1 坐标 / r2 宿主 / r3 承接桥 / r4 注册表+主循环）。

## 0. 任务与已确认决策

| # | 任务 | 范围 |
|---|------|------|
| 1 | 为 engine 分支添加 ECS 组件（实体-组件-系统） | `include/engine/ecs/`、`src/engine/ecs/`、`tests/engine/` |
| 2 | 落实注册表预留扩展点 `register_engine_ecs_types()` | `src/engine/engine_registry.cpp`、`include/engine/core/engine_registry.h`（注释更新） |
| 3 | 手册树同构 + 分支 README 导航 | `docs/开发手册/engine/ecs/`、`docs/开发手册/engine/README.md` |

已与用户确认的决策：

1. **范围：四层全做**——核心数据层（实体分配/回收、组件存储、world）、查询/视图层、系统调度层、注册表接线。基建阶段，**必须留出未来增添接口**（新组件类型 / 新系统 / 查询条件扩展均可随后增添，不锁死当前设计）。
2. **存储架构：方案 B = Archetype/Chunk**（用户拍板）。理由：**3D 引擎**（无 2D 规划，rhi 与 r1–r4 基建均面向 3D），3D 场景实体组件相似度高、系统按组合批量遍历，Archetype 的桶内连续存储吞吐最优；云杼架构设计文档亦以 Unity DOTS Archetype/Chunk 为远期参考。
3. **头源分离**（不走 r1 的 header-only）：头文件在 `include/engine/ecs/`，实现在 `src/engine/ecs/*.cpp`，编入静态库 `mylib_engine`（r2 起既有 target，无需新库）。
4. **落位与手册树**：新建 `include/engine/ecs/` 子目录，多头文件 ↔ 多手册（`docs/开发手册/engine/ecs/*.md`，参照 ui 先例的逐级镜像）；**README 共用一个**——engine 是独立分支，ecs 子树入口并入 `docs/开发手册/engine/README.md` 导航，不另开 `ecs/README.md`（区别于 ui 的多 README，ui 是多分支聚合）。
5. **本指导文档落位**：`docs/compose/plans/`（对齐 2026-10-16 tool 方案文档惯例）。
6. **流程**：本阶段只产出文档；代码实现待用户逐阶段授权（r5 各子阶段），每轮「实现 → 质量门 → 修复 → 文档 → 提交」。

## 1. 现状盘点（事实来源）

| 文件 | 关键现状 |
|---|---|
| [engine_registry.cpp](file:///e:/文档/work_space/C++/My_lib/src/engine/engine_registry.cpp#L127-L133) | `register_engine_ecs_types()` 恒成功占位，注释明言「后续 ECS 落地时在此按 `engine.ecs_*` 登记」；`register_once<T>` 幂等辅助（already_exists 归一为成功）已可复用 |
| [engine_registry.h](file:///e:/文档/work_space/C++/My_lib/include/engine/core/engine_registry.h#L125-L132) | ECS 扩展点 API 已声明；`register_engine_types()` 三分组结构即最终形态，**ECS 接入无需改总入口** |
| [engine_loop.h](file:///e:/文档/work_space/C++/My_lib/include/engine/core/engine_loop.h#L145) | `register_update(update_callback)`，回调 `void(uint64_t frame_index)`，每回调一个 task_token 并行进线程池、帧末收齐 |
| [type_registry.hpp](file:///e:/文档/work_space/C++/My_lib/include/runtime/registry/type_registry.hpp) | 仅存 creator_fn、无类型指纹（如实挂账口径不变）；`register_type<T>` / `create_typed<T>` / `has` / `names` |
| [src/engine/CMakeLists.txt](file:///e:/文档/work_space/C++/My_lib/src/engine/CMakeLists.txt) | `_ENGINE_SOURCES` 列表 + `mylib_add_library(NAME engine DEPENDS rhi message runtime)`；ECS 源追加进列表即可（纯 CPU 无门禁） |
| [tests/engine/CMakeLists.txt](file:///e:/文档/work_space/C++/My_lib/tests/engine/CMakeLists.txt) | 测试目标范式：`mylib_add_executable` + `add_test`；r4 的 `_ENGINE_RT_CAN_BUILD` 门禁是因桥接条目符号面，ECS 纯 CPU **无需门禁** |
| [test_engine_runtime.cpp](file:///e:/文档/work_space/C++/My_lib/tests/engine/test_engine_runtime.cpp) | `DEBUG_TEST(namespace, case)` / `DEBUG_ASSERT_TRUE` / `DEBUG_EXPECT_TRUE` 宏范式（snake_case 命名空间+用例名）、真空跑汇总行口径 |
| [result.hpp](file:///e:/文档/work_space/C++/My_lib/include/mylib/result.hpp#L26-L41) | `error_code` 可用：`invalid_argument / not_found / already_exists / not_initialized / out_of_range / unsupported` |
| [rhi/scene/scene_node.h](file:///e:/文档/work_space/C++/My_lib/include/rhi/scene/scene_node.h) | 既有 OOP 场景树（继承 + shared_ptr 层级 + 递归脏标记）——**ECS 与其并存不侵入**，r5 不做场景树迁移（另轮议题） |
| [ui 手册树](file:///e:/文档/work_space/C++/My_lib/docs/开发手册/ui/Window/README.md) | 目录-文件双层同构先例：`include/UI/Window/{core,control,...}` ↔ 手册同名子树、一頭一手册、子目录 README 导航 |

## 2. 架构设计

### 2.1 数据模型

**实体句柄（entity.h）**

```cpp
namespace engine::ecs {

/// 实体句柄：index 槽位 + generation 代数（销毁重用时递增，防悬挂）
struct entity {
    uint32_t index = 0;       ///< 槽位下标（0 保留为 null）
    uint32_t generation = 0;  ///< 代数：销毁→重用时 +1，旧句柄经代数判失效
    // 全序比较（view 交集排序、std::map 键均可用）
    auto operator<=>(const entity&) const = default;
};

/// 空实体（= entity{}，index 0；create_entity 不产出 index 0）
inline constexpr entity k_null_entity{};

}
```

- **代数防悬挂**：`world::is_valid(e)` 比对槽位当前 generation；销毁实体 = 槽位进自由链表 + generation++。
- 实体数量上限 2^32-1（uint32 index），基建阶段足够；签名携带 generation 使「复制旧句柄」天然失效。

**组件类型 ID**

- `component_type_id = uint32_t`，由 `component_type_of<T>()` 模板静态局部变量在**首次实例化**时分配（进程内单调递增，`0` 保留为无效）。
- 未来增添：新组件类型 = 新 `T` 首次使用即自动获得 ID，**无需改 ECS 核心**（这就是增添接口的第一落点）。
- 组件要求：可拷贝/可移动（存储层按值构造+迁移）；无继承多态需求（POD-ish struct，与 DOTS 口径一致）。

**Archetype / Chunk（storage.h）**

```text
archetype（桶）= 组件签名（sorted vector<component_type_id>）→ chunk 链
chunk（块）    = 固定行数（如 512 行）的 SoA 列存储：
                 每组件类型一列（连续数组，type-erased：data/stride/construct/move/destroy 函数表）
                 行号 = 实体在本 archetype 内的下标
entity 定位    = world 内查找表 index → { archetype*, row }（销毁/迁移时更新）
```

- **SoA 列存储**（非行式 AoS）：3D 系统批量遍历（如遍历全部 transform+mesh）按列连续扫描，缓存与 SIMD 友好——这是选 B 的核心收益。
- **增删组件 = archetype 迁移**：源行逐列 move 到目标桶 chunk，签名哈希查/建目标 archetype；行内尾元素回填（swap-remove 保持行紧凑）。
- **签名→archetype 映射**：`unordered_map<签名哈希, archetype>`；签名比较用完整 sorted id 列表（哈希碰撞桶内逐个比对，对齐仓库 descriptor cache 的先例口径）。
- 组件列的构造/移动/销毁经**类型擦除函数表**（首次注册组件时填充），archetype 核心不 include 任何具体组件类型——头源分离下模板只暴露在薄封装层。

**查询（view.h）**

- `world::view<A, B, ...>()` → 返回匹配签名**包含**查询集的 archetype 集合的迭代器（chunk 内逐行产出实体 + 组件引用）。
- 支持排除（`exclude<T>`）与任意匹配（`any<T...>`）作为查询修饰（后续增添，接口先预留）。
- 多组件查询从「匹配 archetype 集」驱动，不做逐实体交集——Archetype 架构的天然优势。

**系统（system.h）**

```cpp
/// 系统执行元数据（当前串行执行，读写声明为未来并行调度预留）
struct systemInfo {
    std::string name;      ///< 系统名（world 内唯一，重名 already_exists）
    int order = 0;         ///< 执行序（小者先；同 order 按注册序，稳定）
    // 【预留】read/write 组件签名集：并行调度轮次据此做冲突分组，本轮不消费
};
```

- `world::register_system(name, fn, order)` + `world::run_systems()`（按序串行执行）。
- **与 engineLoop 打通**：`world::update(uint64_t frame_index)` 签名对齐 `update_callback`，用户 `loop.register_update(std::bind(&world::update, &w, std::placeholders::_1))`（或提供薄辅助 `world::bind_loop(engineLoop&)` 封装注册）。
- **线程口径（硬约束）**：engineLoop 每个回调是**独立并行 task**，多个回调可能同时触达同一 world——**world 的实体/组件变更必须外部串行**（同一时刻至多一个回调写 world），与 `engineLoop::start/stop` 外部串行口径一致；查询只读同理。systems 本轮一律在 `run_systems()` 内串行执行，**并行 system 调度不在 r5 范围**（读写声明已预留）。

**世界门面（world.h）**

```cpp
class world {
public:
    // ── 实体生命周期 ─────────────────────────────────────
    mylib::result<entity> create_entity();
    mylib::result<void>   destroy_entity(entity e);   // 级联移除全部组件 + 槽位回收
    bool is_valid(entity e) const;                    // 谓词裸 bool（代数比对）

    // ── 组件存取（模板薄封装，实现落 storage.h/.cpp）────
    template<class T, class... Args>
    mylib::result<void> add_component(entity e, Args&&... args);   // 重复添加 already_exists
    template<class T>
    mylib::result<void> remove_component(entity e);                // 不存在 not_found
    template<class T>
    T* get_component(entity e);                    // 不存在返回 nullptr（谓词/查询裸值口径）
    template<class T>
    bool has_component(entity e) const;

    // ── 查询 ─────────────────────────────────────────────
    template<class... Ts> view<Ts...> view_of();   // 见 view.h

    // ── 系统 ─────────────────────────────────────────────
    mylib::result<void> register_system(std::string name,
                                        std::function<void(world&, uint64_t)> fn,
                                        int order = 0);
    mylib::result<void> run_systems(uint64_t frame_index);   // 按序串行
    mylib::result<void> update(uint64_t frame_index);        // = run_systems（engineLoop 回调签名）
    bool has_system(const std::string& name) const;

    // ── 观测面 ───────────────────────────────────────────
    size_t   entity_count() const;        // 存活实体数
    size_t   archetype_count() const;     // 当前桶数（迁移建桶可观测）
    uint64_t migration_count() const;     // 累计 archetype 迁移次数（性能/正确性观测）
    uint64_t invalid_handle_count() const;// is_valid=false 的判别次数（悬挂句柄观测）

    // ── 未来增添接口（本轮只留签名/扩展点，不实现）────────
    // 组件类型：component_type_of<T>() 自动分配（新组件零改动接入）
    // 系统：register_system 随时增添，order 排序天然支持后注册
    // 查询：view 修饰词（exclude/any）预留
    // 存储策略：列构造函数表 type-erased，未来可并存第二种池实现
};
```

- 所有操作类返回 `mylib::result`，谓词/查询返回裸值；类名 camelCase（`world`、`archetype`、`chunk`、`systemInfo`），函数/变量 snake_case——对齐 engine 既有约定。
- world **非拷贝非移动**；线程模型见 2.1 系统节（外部串行）。

### 2.2 文件与手册树（严格同构）

```text
include/engine/ecs/                       docs/开发手册/engine/ecs/
├── entity.h        实体句柄/代数/null     ↔  entity.md
├── storage.h       组件ID/签名/chunk/桶   ↔  storage.md
├── view.h          组合查询与迭代器       ↔  view.md
├── system.h        系统注册/排序/执行      ↔  system.md
└── world.h         门面（对外主入口）      ↔  world.md

src/engine/ecs/
├── storage.cpp     桶/chunk/迁移核心（无模板，type-erased 列）
├── view.cpp        archetype 集筛选
├── system.cpp      系统表与排序执行
└── world.cpp       实体槽位/生命周期/观测面 + 模板薄封装的非模板部分

docs/开发手册/engine/README.md             ← 唯一 README：§2.1 表加 ecs 头、
                                              §2.3 导航加 ecs 子树、§6 速查加 ECS 行
src/engine/CMakeLists.txt                  ← _ENGINE_SOURCES 追加 ecs/*.cpp
src/engine/engine_registry.cpp             ← register_engine_ecs_types() 占位 → 真登记
tests/engine/test_ecs.cpp + CMakeLists.txt ← 新测试目标（纯 CPU 无门禁）
```

- **手册内容结构**对齐 `engine_registry.md` 七章式：模块定位 / 引入方式与依赖 / 概念模型 / API 参考 / 行为详解 / 测试清单 / 常见问题（测试清单章节在实现完成后回填实测结果）。
- 头文件内部相对引入对齐 `engine_loop.h` 先例：`../../mylib/result.hpp` + 标准库；重依赖仅实现 TU 引入。
- 聚合入口头（`ecs.h`）**不建**——r1–r4 已确立「无聚合入口头」口径。

### 2.3 注册表接线

- 条目名：`engine.ecs_world`（常量 `kEcsWorldEntry`，加进 [engine_registry.h](file:///e:/文档/work_space/C++/My_lib/include/engine/core/engine_registry.h#L54-L57) 条目名区）。
- `register_engine_ecs_types()` 实现从「恒成功占位」改为 `register_once<world>(kEcsWorldEntry)`——**幂等、不覆盖、`engine.` 前缀口径零变化**；`register_engine_types()` 总入口一行不改。
- 条目语义可判定：`create_typed<world>(kEcsWorldEntry)` 得到独立 world 实例（**每个条目实例是独立世界**，与 `contextHostSubsystem` 操作同一静态门面不同——world 是有状态实例类型，如实写进手册 §概念模型）。
- 头注里「r4 不提供空壳 ECS 类型」等描述随之更新为 r5 实况；`coordinate.h` 不登记口径不变。

### 2.4 与既有模块的边界（不做什么）

| 边界 | 口径 |
|---|---|
| rhi/scene 场景树 | 并存不侵入，r5 不做 scene_node → ECS 迁移（另轮议题） |
| rhi / UI / SDL | 零依赖，ECS 纯 CPU（编入 mylib_engine 但不新增 DEPENDS） |
| runtime | 不改 runtime 任何文件；类型指纹挂账维持原状 |
| 并行 system 调度 | 不做（读写签名仅预留元数据）；world 变更外部串行 |
| 序列化 / 网络同步 / 脚本绑定 | 不做（未来增添，接口不预占） |
| engineLoop / engine_registry 既有行为 | 零改动（仅 `register_engine_ecs_types` 占位体替换 + 注释更新） |

## 3. 实施步骤（子阶段需逐段授权）

| 子阶段 | 内容 | 交付物 |
|---|---|---|
| r5.1 核心数据层 | `entity.h` + `storage.{h,cpp}` + `world.{h,cpp}`（实体生命周期、组件增删查、archetype 迁移、观测面） | 头源 + test_ecs 前半用例 |
| r5.2 查询/视图层 | `view.{h,cpp}`（archetype 集筛选、迭代器、exclude/any 预留） | 头源 + 视图用例 |
| r5.3 系统调度 + loop 打通 | `system.{h,cpp}` + `world::update` 挂 `engineLoop::register_update` | 头源 + 调度/帧打通用例 |
| r5.4 注册表接线 + 文档收口 | `register_engine_ecs_types()` 落实、`engine.ecs_world` 条目、五本手册 + 分支 README、CHANGELOG/README/CONTEXT | 文档全量 + 全量 ctest 回归 |

每子阶段流程：spawn 实现者子代理 → spawn 质量门审查子代理（全新、提示词自包含）→ 必要时修复轮 → 用户确认后进入下一子阶段。每子阶段结束更新文档并提交 git（用户规则例外条款：顺序任务全流程结束时提交）。

## 4. 测试计划（tests/engine/test_ecs.cpp，目标 `test_ecs`）

纯 CPU 路径，`mylib_add_executable(NAME test_ecs DEPENDS engine runtime debug_test message)`，**无 SDL2/GUI/GPU 门禁**（区别于 r4）。金标用例（供质量门对照）：

| 用例 | 覆盖点 |
|---|---|
| `ecs.entity_lifecycle_recycle_and_generation` | create/destroy 计数闭环；槽位回收重用；**销毁后旧句柄 is_valid==false**（代数防悬挂）；k_null_entity 恒 invalid；destroy_entity(null/过期句柄) 失败口径 |
| `ecs.component_add_get_remove_migration` | add→get 值一致→重复 add 返回 `already_exists`→remove→get nullptr；**迁移正确性**：实体在桶 A（{A,B}）加 C 后迁入桶 {A,B,C}，原桶行回填（尾元素交换后其组件数据仍正确——用多实体钉死）；remove 回迁对称 |
| `ecs.archetype_signature_grouping` | 同签名实体归同桶（archetype_count 可观测）；不同签名分桶；migration_count 随增删组件单调递增 |
| `ecs.view_multi_component_query` | view<A,B> 只产出同时含 A、B 的实体且集合逐名相等（金标：构造含/不含各若干的实体，断言产出集 = 期望集，不多不少）；空匹配返回空集不崩 |
| `ecs.system_order_and_execute` | register_system 三系统 order 乱序注册 → run_systems 按 order 执行（执行序记录逐位比对金标序）；重名 `already_exists`；未注册 has_system 反例 |
| `ecs.loop_bridge_frame_advance` | world::update 挂 `engineLoop::register_update` → loop.run(3) 帧号推进且系统计数 = 3（帧回调每帧一次）；loop stop 后 world 状态不变 |
| `ecs.registry_world_entry` | `register_engine_ecs_types()` 幂等（两次调用 names 无新增）；`create_typed<world>(kEcsWorldEntry)` 创建即空世界（entity_count==0、archetype_count==0）；未登记名 `not_found` |
| `ecs.bulk_entities_smoke` | 3D 规模冒烟：N=100k 实体创建 + 组组件 + view 全遍历计数 + 销毁半数 → 计数金标精确断言（性能观测用 migration_count，不做耗时断言防 CI 抖动） |

口径（与 r2–r4 engine 测试一致）：`main` 末尾打印自描述汇总行；本套用例无环境依赖，**不存在真空跑**（预期 8/8 真跑）。

回归：ctest `tests/engine` 全部目标（coordinate 12 + spike 5 + host 9 + bridge 3 + engine_runtime 9 + **ecs 8**）保持通过。

## 5. 风险与回滚

| 风险 | 应对 |
|---|---|
| archetype 迁移是本架构最易错点（尾元素回填、迁移中途目标桶分配失败、多列 move 语义） | r5.1 用例 ②③ 双钉（值断言 + 回填断言）；迁移失败原子性：先分配目标行再逐列 move、失败不留半状态 |
| 类型擦除列函数表（construct/move/destroy）与模板薄封装的编译冲突 | 对齐仓库先例：模板只在头文件薄层、非模板落 .cpp；「公共头变更须至少一个真实 TU 包含编译」（test_ecs 即该 TU） |
| world 跨回调并发写（engineLoop 并行 submit） | 手册与头注写明外部串行硬约束；测试不构造并发写场景（构造即违反口径）；本轮不加锁（保持轻量，同 engineLoop/start 口径） |
| 注册表 `engine.ecs_world` 是实例型条目（每次 create 独立世界），易被误当全局单例 | 手册 §概念模型显式对比 `contextHostSubsystem`（同一静态门面）差异 + 用例 ⑦ 断言两次创建互不干扰 |
| 与 rhi/scene 关系被误读为替代 | 手册 §模块定位写明并存不侵入、迁移另轮 |
| 回滚 | r5 全部为新增文件 + `register_engine_ecs_types()` 一处占位体替换 + CMake 列表追加；回滚 = 删除新增 + 还原该函数体（既有条目/调用方零改动，天然可回滚）；开工前按惯例打 restore point commit |

## 6. 文档计划（r5.4 收口时执行）

1. `docs/开发手册/engine/ecs/{entity,storage,view,system,world}.md` 五本手册（七章式；测试清单回填实测金标数据）。
2. `docs/开发手册/engine/README.md`：§1 分支描述补 r5、§2.1/§2.3 清单与导航加 ecs、§4 公共约定加 ECS 行（外部串行/代数防悬挂/SoA 迁移口径）、§5 最小开始给 ECS 片段、§6 速查表、§7 依赖树补 ecs、§9 验收口径补 test_ecs。
3. `include/engine/core/engine_registry.h` / `src/engine/engine_registry.cpp` 头注：ECS 预留描述更新为 r5 实况。
4. 根 CHANGELOG.md / README.md / CONTEXT.md 按收尾工序更新；用户规则 2 的「任务完成并收尾」命令下达后统一执行。
