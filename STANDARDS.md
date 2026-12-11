# My_lib 开发规范 STANDARDS

> 适用范围：本仓库 include/、src/、tests/、examples/ 与开发手册的新增、变更内容；历史存量按 §0 渐进整改条款处置。
> 权威样式：开发手册编写规范（§6）以 docs/开发手册/engine/ 为母本；测试框架说明见 include/debug/test.hpp 与 tests/README.md。
> 关联入口：README.md（本文件的入口链接）、CHANGELOG.md（版本变更）、CONTEXT.md（工作态上下文）。四文档职责划分见 §9。

## 目录

- [0 渐进整改总则](#0-渐进整改总则)
- [1 命名规范](#1-命名规范)
- [2 文件编排](#2-文件编排)
- [3 注释规范](#3-注释规范)
- [4 测试规范](#4-测试规范)
- [5 examples 目录规则](#5-examples-目录规则)
- [6 开发手册编写规范](#6-开发手册编写规范)
- [7 提交前自查清单](#7-提交前自查清单)
- [8 功能复用与反哺](#8-功能复用与反哺)
- [9 根文档职责范围](#9-根文档职责范围)

## 0 渐进整改总则

历史惯性长期存在，本规范对新增与存量区别处置；该口径对 §1–§6 全部条款生效。

| 对象 | 处置 |
|---|---|
| 新建文件（含新增测试、示例与手册页） | 必须全套遵守本规范 |
| 变更历史文件 | 变更内容向本规范靠拢，不扩大历史违规面；能顺手整改的不留待以后 |
| 未触碰的历史文件 | 暂时容忍，不主动重排 |

已定整改方向（收敛集中在 src；include 侧编排大体合规，无平行兄弟目录问题，不作重排）：

| 现状（src/） | 目标 |
|---|---|
| src/rhi 与 src/rhi_dx12 | src/rhi 与 src/rhi/dx12 |
| src/ui_core | src/UI/core |
| src/ui_rhi | src/UI/rhi |
| src/ui_sdl2 | src/UI/sdl2 |

其余与主分支平行的 src 顶层兄弟目录（rhi_opengl、rhi_vulkan 等）按同一方向逐步收敛为 src/主分支/子分支，逐个在被变更时处理；收敛时同步更新 CMake 源列表、include 路径与手册页，不遗留双份编排。

## 1 命名规范

### 1.1 标识符速查

| 类别 | 规则 | 正例 | 反例 |
|---|---|---|---|
| 变量、函数、方法、参数、局部 | 蛇形小写 | table_name、run_all_tests | tableName、Table_Name |
| 类、结构体、联合体、枚举类型、模板参数 | 大驼峰 | FooBar、MainThread、TensorType | foo_bar、fooBar |
| 成员变量 | 蛇形 + 尾下划线 | table_name_、result_mutex_ | m_tableName、tableName |
| 全局变量 | g_ 前缀 + 蛇形 | g_passed、g_table_name | passed、gPassed |
| 常量 | k 前缀 + 大驼峰 | kMaxFragmentBody、kUpAxis | max_fragment_body、MAX_FRAGMENT_BODY |
| 宏 | 全大写下划线 | MYLIB_BUILD_TESTS、LOG_INFO | mylib_build_tests |
| 枚举值 | 蛇形小写 | clip_space::directx12、mode::fast_path | Directx12、FAST_PATH |
| 文件名 | 蛇形 + 扩展名 | rhi_ui_renderer.cpp、print.h | rhiUiRenderer.cpp |
| 命名空间 | 见 §1.2 | MES::node、comm::adb | Comm::adb |

### 1.2 命名空间：嵌套 主分支缩写::子分支

- 形式为两级嵌套：主分支::子分支，主分支一级优先用 §1.3 登记的缩写。
- 新主分支默认用全小写全名，不自造缩写；确需缩写先在 §1.3 登记再使用。
- 正例：comm::adb（communication/adb）、engine::core（engine/core）、MES::node（message/node）。
- 第三级仅用于确有需要的内部细分（如 detail），不得用多级嵌套规避本规则。

### 1.3 主分支缩写登记表

| 主分支目录 | 命名空间 | 说明 |
|---|---|---|
| communication | comm | 已登记缩写 |
| message | MES | 大写沿用历史惯性；message:: 全名视为笔误，见 §1.4 |
| AI | AI | 沿用既有大写缩写 |
| CV | CV | 沿用既有大写缩写 |
| UI（目录大写，沿用） | ui | 双分支：ui::terminal（控制台）、ui::window（窗口） |
| engine、runtime、network、parser、rhi、debug、config、file、audio、thread 等 | 同名全小写 | 默认全名，不缩写 |

### 1.4 历史命名容忍

| 历史形态 | 例 | 处置 |
|---|---|---|
| message:: 全名（偏离 MES 惯性） | message::node、message::core | 视为笔误；变更时迁 MES::node / MES::core，MES:: 本体为正统不迁 |
| 裸 ui:: 的窗口侧代码 | window_titlebar.h 的 namespace ui | 容忍；变更时迁 ui::window；ui::terminal 现状正确 |
| 其他既有 ui:: 子命名空间 | ui::widget、ui::render、ui::declarative | 维持现状容忍，不在双分支整改范围 |
| communication 子分支用顶层命名空间 | whisper::、ffmpeg::、python::、docker_ipc:: | 容忍；变更时向 comm:: 嵌套靠拢（comm::adb 为已整改样板） |
| module_loader 挂 mylib:: | mylib::module_loader | 容忍 |
| 类名蛇形或小驼峰存量 | test_case、engineLoop | 容忍；新类一律大驼峰 |

## 2 文件编排

### 2.1 头源分离与路径约定

- 头文件只进 include/，实现只进 src/，同名单元两侧同构：

| 侧 | 路径 |
|---|---|
| 头 | include/<主分支>[/<子分支>]/文件.h（或 .hpp） |
| 源 | src/<主分支>[/<子分支>]/文件.cpp |

- 层级两侧一致：include/message/node/transport.h 对应 src/message/node/transport.cpp。
- 无子分支的模块只到主分支层：include/message/print.h 对应 src/message/print.cpp。

| 正例 | 反例 |
|---|---|
| include/message/print.h + src/message/print.cpp | src/message/print.h（头混入 src） |
| include/engine/ecs/world.h + src/engine/ecs/world.cpp | include/engine/world.h（丢子分支层级） |

### 2.2 目录收敛

历史平行兄弟主分支与 src 侧 ui_* 目录按 §0 表逐步收敛；新建子分支一律放在主分支之下（src 侧进大写 UI/ 等既有主分支目录），不再新开平行顶层目录。

### 2.3 头文件扩展名

- 新头文件扩展名随所在主分支既有约定（如 message 用 .hpp、engine 用 .h），同模块内保持一致。
- 不因本规范在同模块内混推两种扩展名。

## 3 注释规范

### 3.1 允许

- 行注释与块注释；Doxygen 风格头注（@file、@brief、///）。
- 中英文混写。
- 整行分隔线：连续的 =、-、* 字符串（如 =====、-----、*****）。

### 3.2 禁止（.h/.hpp/.cpp 的注释内容）

| 禁用 token | 说明 | 合规做法 |
|---|---|---|
| `**` | Markdown 加粗标记 | 直接写文字，不加排版标记 |
| 反引号 | Markdown 行内代码标记 | 直接写标识符原文 |
| 三反引号 | Markdown 围栏代码块 | 用块注释与缩进组织示例 |
| UTF-8 emoji | 表情符号 | 用文字描述 |

- 仅约束注释内容；字符串字面量、#include 路径等代码内容不受限。
- 整行分隔线（=====、-----、*****）明确允许，与 `**` 禁令不冲突——禁止的是作为排版标记使用的 `**`。
- 头文件的 @file/@brief 头注与分隔线是既定风格，保留。

### 3.3 适用与历史

- 适用仓库全部 .h / .hpp / .cpp 的注释。
- 历史文件中的违规注释容忍，变更该处注释时整改。

## 4 测试规范

### 4.1 强制程度

| 情形 | 要求 |
|---|---|
| 新增库功能（include/src 新接口或新行为） | 必须配对应测试 |
| 变更库行为 | 必须补/改测试钉住新口径，既有相关测试回归绿 |
| 纯重构（行为不变） | 无须新用例，既有相关测试须全绿 |
| 确无法测试（纯声明头、无运行环境的平台专有代码等） | 在提交说明中写明理由 |

### 4.2 测试类型与命名

tests/ 下只保留两类可执行测试：

| 类型 | 文件名与目标名 | 说明 |
|---|---|---|
| 单元测试 | test_<单元名称>.cpp，目标 test_<单元名称> | 断言行为正确性 |
| 基准测试 | bench_<名称>.cpp，目标 bench_<名称> | 输出性能读数 |

- 单元名称、基准名称用蛇形小写。
- 非必要不设 demo：demo 是「项目未到交付标准但需完整验证」的过渡产物，数量从严；非必要不留于 tests/；demo 非明确交付产物，不得写入 examples/（见 §5）。既有 demo 测试容忍，逐步处置。
- 逐步删除腐化测试：长期红、断言空转、无断言纯打印的测试，修复或删除，不留僵尸目标。

### 4.3 目录编排

- 路径：tests/<主分支>[/<子分支>]/test_<单元名称>.cpp，层级镜像 include/src 的目录。
- 正例：src/engine/ecs/storage.cpp 的验收测试放 tests/engine/ecs/test_storage.cpp。
- 历史平铺（tests/message/test_message.cpp）容忍，新文件不再平铺。

### 4.4 框架：新测试强制 debug::test

| 项 | 约定 |
|---|---|
| 引入 | #include "debug/test.hpp" |
| 用例 | DEBUG_TEST(套件, 用例名)；带夹具用 DEBUG_TEST_F(夹具, 用例名) |
| 非致命断言 | DEBUG_EXPECT_TRUE/FALSE/EQ/NE/LT/LE/GT/GE/STREQ/STRNE/FLOAT_EQ/THROW/NO_THROW/DEATH |
| 致命断言 | DEBUG_ASSERT_ 同套（失败即终止当前用例） |
| main | init(&argc, argv) 取 runner_config，再 run_all_tests(config) |
| 退出码 | 0 = 全部通过，1 = 存在失败或崩溃 |

- 历史手写 TEST_ASSERT 宏 + 计数器 + 手写 main 的测试容忍；变更该测试文件时改写为 debug::test。
- 基准测试（bench_）允许直接 main 输出读数，无须 debug::test 断言。

### 4.5 构建注册与输出

- 每个测试文件一个目标并注册 CTest：优先用 tests/CMakeLists.txt 提供的 mylib_add_simple_test（源固定为 <目标名>.cpp）或 debug_add_test；外部依赖缺失时按既有先例 find_package QUIET + 告警跳过，不阻断全仓配置。
- 输出路径（新约定）：
  - Windows：build/tests/<Release|Debug>/<主分支>[/<子分支>]/<目标名>.exe
  - Linux：build-linux/tests/<Release|Debug>/<主分支>[/<子分支>]/<目标名>.exe
- 历史输出（tests/release/<模块> 平铺等）容忍，新目标按新路径。

### 4.6 聚合构建目标与回归

| 目标 | 构建范围 |
|---|---|
| test_<主分支>（既有 test_ai 先例，前缀沿用 test_） | tests/<主分支>/ 下全部产物 |
| examples（需补建） | examples/ 下全部产物 |

- 用途：库代码改动后的回归构建——构建受影响的 test_<主分支> 与 examples，确认不引入编译回归。
- 腐化处置：聚合构建会连带历史腐化测试项目并可能报错；允许直接摘除腐化项目（源与目标），但仅限文件最后改动时间明显久远者；近期改动的失败须查明修复，不得摘除。

### 4.7 测试资源

- tests/ 可以共享 examples/ 下的 res 资源；新增测试资源优先放 examples 的 res。
- example 不得再直接引用 tests/ 下的 res；既有引用在变更该 example 时迁出。
- 截图等运行产物落 build 侧目录并由 .gitignore 排除，不入库。

### 4.8 资产缺失口径（沿用现状）

- 依赖外部资产的测试：资产缺失按 CTest SKIP_RETURN_CODE 跳过不判失败；严格模式 MYLIB_REQUIRE_ASSETS 另行开启。详见 tests/README.md。

## 5 examples 目录规则

examples/ 为交付路径：可兼作技术选型展示，但非明确交付产物禁止写入。

结构（分文件编写，不写单文件巨石）：

| 形态 | 路径 |
|---|---|
| 单交付物 | examples/交付物名称/文件 |
| 交付物集 | examples/交付物集/交付物1 … 交付物n/文件 |

- 输出目录：Windows `build/bin/<Release|Debug>/<交付物名称>/`；Linux `build-linux/bin/<Release|Debug>/<交付物名称>/`（与既有产物 build/bin/Release/网关/… 同构）。
- 库代码变更后，必须保证 examples/ 下全部目标正常编译（经 §4.6 的 examples 聚合目标回归）。

## 6 开发手册编写规范

### 6.1 母本

新开发手册一律按 docs/开发手册/engine/ 的样式编写（下称 engine 样式）：其 README.md 为分支总览页、子目录 .md 为单模块页，是可直接对照的实例。

### 6.2 结构要素（engine 样式）

| 要素 | 要求 |
|---|---|
| 页首引言 | 标题后用引用块写适用范围、模块文件路径、职责、交叉链接 |
| 目录 | 编号章节的锚点链接列表 |
| 分支 README | 必须含「最小开始」章节与明确的分册索引（如 engine/README.md） |
| 章节编号 | ## 1、## 2 顺序编号，子节 ### 1.1 |
| 表格化 | 参数、约定、文件清单、测试清单优先用表格，不写流水段落 |
| 路径写法 | 一律自仓库根写作 include/...、src/...、tests/... |
| 交叉链接 | 相对链接到同手册树其他页与验收测试文件 |
| 代码示例 | 可编译的最小示例 + 预期输出 |
| 易错点 | 单独小节列警示提示（md 文档中允许） |
| 手册树 | 镜像源码树：一个头文件对应一本同名 .md，纯实现 TU 单独成册 |

### 6.3 同步要求

- 手册与代码同轮变更：接口、路径、测试清单变动时同步修改手册页。
- 新模块先建 README 总览页（含最小开始与分册索引）再建分册，索引表登记全部分册。

### 6.4 历史容忍

- 既有手册（message、network、ai 等）样式不一，暂时容忍；变更某页时向 engine 样式靠拢。

## 7 提交前自查清单

新增/变更代码逐项过一遍：

- [ ] 变量/函数蛇形，类大驼峰，成员带尾下划线，常量 k 前缀，宏全大写
- [ ] 命名空间为主分支缩写::子分支；message 用 MES（message:: 视为笔误）、窗口侧用 ui::window，新缩写已登记 §1.3
- [ ] 头源分离，include 与 src 同构，文件名蛇形；src 新子分支入既有主分支目录（如 src/UI/core）
- [ ] 注释中不出现加粗标记、反引号、代码围栏与 emoji；分隔线用 =====、-----、*****
- [ ] 新测试为 test_ / bench_ 命名，放 tests/<主分支>[/<子分支>]/，用 debug::test 并注册 CTest
- [ ] 新增或变更的库行为已有测试覆盖，相关测试回归绿
- [ ] 库变更后受影响的 test_<主分支> 与 examples 聚合目标构建通过
- [ ] examples 仅收明确交付产物，结构符合 §5，产物落 bin/<cfg>/<交付物名称>/
- [ ] 新手册页按 engine 样式；分支 README 含最小开始与索引；手册与代码同轮同步
- [ ] 根文档分工符合 §9：详载只进 CHANGELOG；CONTEXT 只存进行时；README 不另写规范；仓库内链接无死链；版本指针三处一致

## 8 功能复用与反哺

- 所有的功能，优先拉取本项目含有的功能完成，且针对通用性泛化功能缺失下，允许反哺项目。

## 9 根文档职责范围

根目录四份文档各有单一任务属性，内容不得越界；越界即重复，重复即腐化。判定一句：同一事实只允许在一处作为权威记载，其他处只允许引用或摘要并标注源。

### 9.1 职责总表

| 文件 | 任务属性 | 回答的问题 | 权威记载 | 禁止承载 |
|---|---|---|---|---|
| README.md | 对外入口 / 门面 | 这是什么库、能做什么、怎么上手 | 库定位、版本指针、构建方式、模块清单、目录结构、快速开始、各示例交付物入口 | 完整变更历史、过程态进度、验证台账、ADR、个人 TODO |
| CHANGELOG.md | 变更流水（已发生事实） | 什么时候改了什么、验收结果如何 | 按日期倒序的逐任务变更记录（Added/Fixed/Changed/Removed/验证/挂账） | 前瞻性计划、状态快照、规范条文 |
| CONTEXT.md | 工作态上下文（进行时） | 现在到哪了、接下来做什么、坑在哪 | 当前版本指针、活跃方向、里程碑进度、进行中/待完成、已知问题、ADR 摘要 | 已完成任务的完整叙述（迁 README/CHANGELOG）、构建步骤、模块清单 |
| STANDARDS.md | 规范（约束性） | 代码、测试、手册、文档应该怎么写 | 命名、编排、注释、测试、examples、手册、提交自查、文档职责 | 项目动态、历史记录、功能说明 |

### 9.2 边界细则

- 版本与日期：README / CHANGELOG / CONTEXT 顶部的版本指针必须三处一致，权威值取 `cmake/Variables.cmake` 的 `MYLIB_VERSION`；正文均为 `[Unreleased]` 时，顶部「更新日期」取最新 `[Unreleased]` 条目日期，不得停留在旧版本发布日。
- 里程碑叙述分工：一条里程碑在四文档中的形态——CHANGELOG 记完整流水（唯一详载源）；CONTEXT 的里程碑表记「阶段 + 状态 + 一句话要点」；README 仅在需要对外展示时记一句话摘要并链接 CHANGELOG；STANDARDS 不记。
- 引用有效性：文档中指向仓库内路径的链接（方案、检查点、手册页）必须指向实际存在的文件；载体被删除时改链到固化台账所在的提交或后继方案，不留死链。
- 规范一致性：README「开发规范」节只允许指向 STANDARDS，不得另写一份可能冲突的规范表述；冲突时以 STANDARDS 为准。
- 压缩与减负：CONTEXT 表格单元格只承载「现在时状态」，验证台账级细节（逐用例计数、SHA、plan_hash、时长）归 CHANGELOG；README「当前要点」每条目不超过摘要级，超出即压。

### 9.3 体量约束

| 文件 | 上限 | 超限处置 |
|---|---|---|
| README.md | 2000 行 | 里程碑叙述迁 CHANGELOG，只留摘要 |
| CONTEXT.md | 600 行 / 单格 4000 字符 | 已完成条目迁 CHANGELOG，进行中条目瘦身 |
| CHANGELOG.md | 单条目 120 行 | 超出部分归对应方案文档，条目留结论 + 链接 |
| STANDARDS.md | 500 行 | 细则拆分到 docs/，本文件留条款 |

### 9.4 维护时机

| 事件 | 动哪个 |
|---|---|
| 任务收尾提交 | CHANGELOG 增条目（Added/Fixed/验证/挂账）；CONTEXT 里程碑表更新状态；README 仅对外可见的新交付物增摘要 |
| 新缺陷 / 挂账 | CHANGELOG 条目挂账节 + CONTEXT 已知问题，两处口径一致 |
| 立项 / 排期 | CONTEXT 进行中/待完成；方案文档进 docs/compose/plans/，不得写进 CHANGELOG |
| 架构决策 | CONTEXT ADR 摘要节（一行一条，详情链方案文档） |
| 规范变更 | STANDARDS，同轮更新 §7 自查清单 |

