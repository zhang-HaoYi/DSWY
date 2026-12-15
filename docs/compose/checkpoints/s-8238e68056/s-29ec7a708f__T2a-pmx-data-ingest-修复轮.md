# T2a-pmx-data-ingest-修复轮

生成时间：2026-12-14T14:12:41.788Z
> 会话：s-29ec7a708f

## 本轮目标
只整改质量轮所列三项问题（STANDARDS §3.2 注释禁令新增违规、emoji、war_capture_guard_t 全局回调还原），不做顺手优化、不改行为、不动已通过的数值与断言；改完实跑 ctest 8/8 与 dispatcher 21/21 证明零回归。

## 变更文件
- include/engine/asset/model/pmx_model.h — 清理本次新增注释中的 ** 与反引号共 33 处（质量轮清单列 30 处；另 3 处 L33/36-37/78 位于同一批新增 hunk 内、按「当前行集 − HEAD 行集」同属本次新增，一并清零）：头注 r2 支持范围块、D14 目录组块、D16 UTF-8 块、宽松校验块、解析入口块、byte_size 块、pmxVertex P-T1 口径、P-T1 结构块 sizeof、pmxVertexDeform/pmxBoneIkLink/pmxBone/pmxMorphMaterialOffset/pmxMorph/pmxDisplayElement/pmxDisplayFrame/pmxRigidBody/pmxJoint/pmxSoftBodyAnchor/pmxSoftBody 各结构注、pmxBoneIkLink::limit_flag 行注。只去标记，措辞与注释块边界未变（无合并/拆分/改写）
- include/engine/asset/model/pmx_model.h — emoji 2 处改文字：L293 「⚠️ 步进差额」→「注意 步进差额」；L313 「///< ★ 步进差额字节」→「///< 重点 步进差额字节」
- src/engine/asset/model/pmx_model.cpp — 清理本次新增注释中的 ** 与反引号共 9 处（与质量轮清单逐行一致）：头注解析通路块、尾部块入库块 L750-756 六行、L1325 尾部块失败语义行注；emoji 1 处 L1079 「+ ★步进差额 1 字节」→「+ 重点 步进差额 1 字节」
- tests/engine/test_model_dispatcher.cpp — war_capture_guard_t 改为构造时 saved_ = MES::get_output_callback() 保存原值、析构时 set_output_callback(std::move(saved_)) 还原原值（原为置空）；补 #include <functional>（std::function 作成员类型，不再依赖传递包含）；守卫自身注释中的 ** 与反引号同步清理。未改任何断言、未改用例数、未动 k_case_total

## 关键决策
- 以「当前行集 − HEAD 行集」集合差作为「本次新增」的唯一判据，而非死行号；据此发现质量轮清单的 .h 30 处少算 3 处（L33/36-37/78 同属新增 hunk），一并清理，符合「凡是本次新增的必须清零」
- 清理时严格保留整行分隔线（=====/-----）与 @file/@brief 头注风格；只删除作为排版标记的 ** 与反引号，字符串字面量与 #include 路径未触碰
- 首次编辑 .h 头注时误把历史存量行（D14/D16/宽松校验/解析入口/禁止回调/byte_size 块）一并去标记，超出授权范围；已立即回滚该批历史行至 HEAD 原文，改用 git diff 删除行集合比对验证恢复精确（.h diffstat 保持 254/234+/20-、.cpp 保持 525/406+/119-，与质量轮基线一致）
- war_capture_guard_t 采用保存-还原而非「保存后置空」，语义等价但消除全局回调踩踏隐患；用 std::move 转移已保存回调，避免 std::function 深拷贝
- 按指令不碰 docs/开发手册/ 与 tests/engine/test_context_host.cpp；手册 §5.2/§5.5 中「25 vs 24 步进差额」「入库 ≠ 驱动动画」「byte_size 量级」等措辞与整改后注释语义仍一致，无需变更（仅登记，不动文件）

## 验证方式与结果
【构建】按 C1 用 build 工具（非 pwsh 直调，规避 BUILD-EXEC-GUARD）构建 8 个目标，Release，exit 0，零错误（仅 C4530/C4267/LNK4075 既有警告）。首次构建 test_engine_runtime 时遇 LNK1104「无法打开 build/src/parser/Release/mylib_parser.lib」（外部工作流并发占用 build/），按指示稍候重试同一命令后通过，未换构建目录、未改 ACL、未关安全策略。

【ctest 实测】ctest --test-dir build/tests/engine -C Release --output-on-failure → 100% tests passed, 0 tests failed out of 8，Total 28.44s。逐目标：test_coordinate 0.43s Passed｜test_context_spike 2.65s Passed｜test_context_host 8.21s Passed｜test_ui_canvas_bridge 14.68s Passed｜test_engine_runtime 0.81s Passed｜test_ecs 0.72s Passed｜test_depth_backproject_cv 0.20s Passed｜test_model_dispatcher 0.71s Passed。

【dispatcher 直跑】build\tests\Release\engine\test_model_dispatcher.exe → 「21 tests ran」「PASSED 21」「真空跑 0/21（本套纯 CPU 无环境依赖：N=0 ⇒ 用例真跑，预期 21/21）」，EXIT=0；源码 k_case_total 仍为 21（L101），用例数未变。

【注释违规复核（命令与命中数）】
- git diff -U0 HEAD -- include/engine/asset/model/pmx_model.h | Select-String '^\+' | Select-String '\*\*|`|⚠|★' → 0 行
- git diff -U0 HEAD -- src/engine/asset/model/pmx_model.cpp | Select-String '^\+' | Select-String '\*\*|`|⚠|★' → 0 行
- git diff -U0 HEAD -- tests/engine/test_model_dispatcher.cpp | Select-String '^\+' | Select-String '\*\*|`|⚠|★' → 0 行
- 整文件残留：.h 54 行（HEAD 57，本次替换掉 3 行历史违规）、.cpp 11 行（HEAD 18，替换掉 7 行）；逐行字符串比对「当前违规行 − HEAD 违规行」两者均为空集 ⇒ 残留 100% 为历史存量，无新增
- emoji 专项：Select-String -Path 两文件 -Pattern '⚠|★' → 0 命中

【未改行为证明】git diff --stat：.h 254 行（+234/-20）、.cpp 525 行（+406/-119），与质量轮记录的 T2a 基线完全一致（仅注释文本替换，行结构零变化）；static_assert 11 条（L62-75）全部在位；byte_size() 定义仍为 L1181 / L1260；金标 8672109 与 9641659 断言（L928/L965）未动；tests/engine/CMakeLists.txt 零 diff、add_test 仍 8 个（C2 未新增目标）；docs/开发手册/ 与 tests/engine/test_context_host.cpp 的 mtime 分别为 2026/11/17 21:51 与 2026/11/15 14:47，均早于本轮会话，未被我触碰。

【git status】修复前 576 项 → 修复后 577 项。差额 +1 唯一来源：tests/engine/test_model_dispatcher.cpp 由「已提交（被无关提交 28a1dfd3 夹带）」变为未提交 M 状态（本轮按指令修改了该文件的守卫），其余 576 项不变，无基线外意外改动。

## 未完成项
- 提交卫生遗留：T2a 的 tests/engine/test_model_dispatcher.cpp 原改动已被卷入无关提交 28a1dfd3（STL 入库），无法从该提交剥离；本轮又在该文件新增守卫改动，提交归属须由父会话在 CHANGELOG/检查点如实记载
- C2「tests/engine 7 个固定目标」口径与现实的 8 个（新增 test_depth_backproject_cv）仍不符，待 T6/T7 收口时校准
- docs/开发手册/ 本轮无变更需求；已核对 §5.2/§5.5 中引用「步进差额」「入库 ≠ 驱动动画」「byte_size 量级」的措辞与整改后注释语义仍一致，无需回填（若后续要求注释与手册逐字对齐，仅属措辞优化，不阻塞）

## 遗留风险
- war_capture_guard_t 现为保存/还原原回调，但仍是进程级全局状态；若日后 debug::test 框架自身或其它测试并发设置该回调，同一进程内多测试目标并行执行仍可能互相踩踏（本轮只消除了「守卫析构把别人的回调抹成空」这一种破坏，未引入互斥）
- 注释整改只动标记不动措辞，但 .h 中 3 处超清单清理（L33/36-37/78）属我按集合差判定的「本次新增」；若父会话口径认为该 3 行应算历史存量，则属轻微越权整改（已在此登记，可随时回退）
- 软体物理头 25 vs 24 差额、QDEF 与 2.1 软体块无真样本、未知 morph type>10 的消费方判型责任等既有风险本轮未触碰，状态不变
- byte_size 由 2946163 → 8672109（≈2.9×），按 byte_size 卡 LRU 预算的调用方仍需复核 512MB 默认预算的实际可用条目数

## 下一步建议
建议父会话：(1) 以本轮证据（ctest 8/8、dispatcher 21/21、新增违规 0 命中、diffstat 与基线一致）判定 T2a 整改通过，可启动 T2b（rhi 多贴图）；(2) 提交时把 test_model_dispatcher.cpp 的守卫改动与 pmx_model.h/.cpp 注释整改归属到 T2a 修复轮，并在 CHANGELOG 记「§3.2 注释整改 + 全局回调还原」；(3) T6/T7 收口时把 C2 的「7 目标」校准为 8 目标；(4) 若需进一步降低全局回调风险，可在 T3 结构治理中评估给 message 回调加互斥或改为测试作用域隔离。
