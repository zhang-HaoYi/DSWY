# T2a-pmx-data-ingest-质量轮

生成时间：2026-12-14T14:01:25.572Z
> 会话：s-29ec7a708f

## 本轮目标
只读独立验收 T2a（=P-T1 engine PMX 数据入库）：不复用实现轮任何输出，独立构建+复跑 ctest、独立 Python 探针复算 byte_size 双金标、逐条核对 P-T1 六项质量门与总方案 T2a 质量门、核查实现轮自报遗留项定性、手册 §5.2/§5.5 与代码实况一致性、C2 测试目标口径、C8/C12 改动归属；并追加父会话补入的仓库 STANDARDS.md（314 行）八项验收（§3.2 注释禁令、§4.1–§4.5 测试规范、§6.2/§6.3 手册规范、§9 文档职责仅登记）。不修改工作区任何文件。

## 变更文件
- 无（只读质量轮，未修改工作区任何文件；工作区 git status --porcelain 项数前后均为 576，T2a 三文件仍为 M 状态未被我触碰）
- 唯一例外：longrun checkpoint 本身写入本检查点文件
- 临时复算探针写在仓库外：%TEMP%\t2a_qa_probe.py 与 %TEMP%\t2a_qa_probe_out.json（QA 自写，未复用实现轮已删除的 pmx_probe.py）

## 关键决策
- 实现轮自报「17→19」与源码 k_case_total=21 的差额已查清：T2a 实际新增 2 个用例（⑱ pmx.tail_blocks_ingest、⑲ pmx.error_semantics_unchanged）使 17→19；随后无关提交 28a1dfd3（STL 入库）又新增 2 个 stl.* 用例使 19→21。T2a 自报数字在其自身时间点成立，非造假
- byte_size 双金标（8672109 / 9641659）由 QA 自写探针从 fixture 字节独立复算，逐项与测试注释手算式、手册 §5.5 公式三方一致，且能同时复现旧金标 2946163 与旧组金标 3313037，互证公式口径无误
- ctest 目标数实为 8 而非 7：第 8 个 test_depth_backproject_cv 由 2026-12-03 提交 84113e31（CV RealSense 深度相机）新增，与 T2a 无关；为使 ctest 结论干净，我构建了该目标，最终 8/8 全绿。C2 的「7 个固定目标」口径需在后续任务中重新校准
- T2a 的测试改动（tests/engine/test_model_dispatcher.cpp）已被卷入无关提交 28a1dfd3 并固化，当前工作区该文件不在未提交列表；这是提交卫生问题（C8/C12 归属），不是实现缺陷
- 判定：整体通过，但登记 2 类必须整改的 STANDARDS 违规（§3.2 注释禁令新增违规 39 行；§4.2/§4.5 无关提交夹带）与若干遗留风险

## 验证方式与结果
【构建】按 C1 用 build 工具（非 pwsh 直调，规避 BUILD-EXEC-GUARD）构建 7 个固定目标，exit 0，零错误（仅 C4530/LNK4075 既有警告）；另构建第 8 个 test_depth_backproject_cv 亦 exit 0。全程未改 ACL/未换构建目录/未关安全策略。

【ctest 实测】ctest --test-dir build/tests/engine -C Release --output-on-failure → 100% tests passed, 0 failed out of 8，Total 41.73s。逐目标：test_coordinate 0.10s Passed｜test_context_spike 3.43s Passed｜test_context_host 17.93s Passed｜test_ui_canvas_bridge 15.71s Passed｜test_engine_runtime 0.82s Passed｜test_ecs 1.11s Passed｜test_depth_backproject_cv 0.25s Passed｜test_model_dispatcher 2.29s Passed。直跑 test_model_dispatcher.exe：21 tests ran / 21 PASSED，与 k_case_total=21 一致。

【byte_size 独立复算】QA 自写探针（20 个 .pmx 全量逐字节解析，EOF delta 全 0，0 失败）：
- 主模型 茜特拉莉_夏日.pmx：旧段 2121372(58927×36)+821904(205476×4)+121(Σ纹理)+1452(108+56×24 材质)+1314(Σ文档串)=2946163 精确命中旧金标；新容器 add_uv 942832(235708×4)+deform 4242744(58927×72)+bones 32598(名6066+439×60+6×32)+morphs 430754(名1346+26838×16)+frames 3434(名82+419×8)+rigid 16649(名4589+335×36)+joints 56935(名8647+503×96)+soft 0=5725946；合计 8672109，与测试断言 8672109 完全一致，且 2946163+5725946=8672109 成立。
- 组目录 Σ5 成员：杯 46069 + 书 76992 + 武器 458264 + 茜特菈琳 388225 + 主模型 8672109 = 9641659，与断言一致。
- 口径自洽：R1 纯值 POD（pmxVertexDeform 72/BoneIkLink 32/Morph*Offset/DisplayElement 8/SoftBodyAnchor 12）按 size()*sizeof 整块；R2 含 string 结构（bone/morph/frame/rigid/joint/soft）按 string size()+array 字节+vector<U> size()*sizeof(U) 逐成员，行内标量不计；与 byte_size() 实现（pmx_model.cpp:1181-1253）逐行吻合。
- 交叉核对实现轮测试注释数值：deform 分型 16811/19278/21748/1090/0、morph 26838 偏移、IK 链 6、显示帧元素 419 全部由探针独立复现一致。

【P-T1 六项质量门】①5 fixture 全量 parse 成功且 EOF delta=0：通过（测试⑱断言 + 探针 20/20 eof=0 双向互证）。②各 *_count==容器 size()、vertex_deforms.size()==vertices.size()：通过（测试⑭⑱断言 + 探针一致）。③static_assert(sizeof(pmxVertex)==36) 保持 + min_stride=38+adduv*16 未动：通过（pmx_model.cpp:62、:489 均在 diff 外，pmxVertex 结构体零 hunk）。④byte_size 非零且随入库增长、手册公式逐项对齐：通过（8672109 复算一致、手册 §5.5 公式与实现逐项对应）。⑤尾部块失败语义不变（_war 停走保核心）：通过（测试⑲实测日志「尾部块…不完整…核心内容已完整解析，继续加载」）。⑥未知 deform 类型仍 parse_error：通过（pmx_model.cpp:577-583 仍 return parse_error）。

【T2a 质量门 + 三子轮公共条目】P-T1 验收项逐条通过 ✓；pmxDocument 出现已入库容器（bones/morphs/display_frames/rigid_bodies/joints/soft_bodies/add_uv/vertex_deforms）✓；跳过计数口径同步更新（七个 *_count 注释均改「条目数==size()」）✓；byte_size 手算金标更新且测试通过 ✓；手册 §5.2 与代码一致 ✓；ctest 全绿 ✓；新用例均在现有目标内、未新增测试目标 ✓（tests/engine/CMakeLists.txt 仅 8 个 add_test，T2a 零 hunk）。

【实现轮遗留项定性核查】软体物理头 25 vs 24：定性成立，已如实登记于 pmxSoftBody 结构注（pmx_model.h:293-299）与手册 §5.2:375，且代码确实「读规范 24 字段 + 1 字节 reserved」保持 25 步进（pmx_model.cpp:1078-1090）。软体/QDEF 无真样本：成立，探针实测 20 个 fixture 全部 version=2.00、soft_bodies 恒 0，QDEF 分型 hist[4]=0。未知 morph type>10：成立，手册 §5.3:395-396 已注两种情形（偏移数>0 停走 / =0 静默通过）。两处受控偏离（tests 按父指令改、morph 分列 6 结构）已在检查点登记，morph 6 个偏移结构 + pmxMorph 实测存在（pmx_model.h:180-232）。

【手册一致性】§5.2 已由「r1 跳过清单」改为「支持清单（P-T1 入库后；原「r1 跳过清单」作废）」，逐条列头/顶点+add_uv/顶点+deform/面/材质/纹理/骨骼含IK/morph 11类/显示帧/刚体+关节/软体，容器名与代码实况一一对应；§5.1 步骤⑤⑨、§5.5 公式+新金标+量级警示、§5.3 恢复表新增「未知 morph + 0 偏移」行、§7 FAQ 两条（*_count、byte_size）均同步。grep 无「整体跳过只计数」类残留过期措辞——现存「跳过」字样均为「原跳过清单作废」「偏移推进与旧跳过版逐字节相同」等正确对比表述。

【STANDARDS 追加项】§3.2：不通过（新增违规 39 行，见 issues）。§4.1：通过（变更库行为已补/改测试钉新口径 + 既有回归绿）。§4.2：通过（tests/ 未新增文件，无 demo）。§4.3：通过（T2a 未新建平铺文件；test_model_dispatcher.cpp 属历史平铺容忍）。§4.4：通过（⑱⑲ 均 DEBUG_TEST + DEBUG_EXPECT_*/DEBUG_ASSERT_*，main 走 init+run_all_tests，war_capture_guard_t 为合理 RAII 辅助、不绕开框架断言语义）。§4.5：通过（沿用既有 mylib_add_executable+add_test，与 C2 不新增目标一致）。§6.3：通过（手册与代码同轮变更）。§6.2：通过（页首引言引用块、编号目录、表格化、自仓库根路径、§7 常见问题易错小节均保持）。§9：仅登记，未见越界（README/CHANGELOG 无 T2a 流水；CONTEXT 仅既有条目）。

【C8/C12 改动归属】工作区未提交 576 项。T2a 触及 4 文件归属：include/engine/asset/model/pmx_model.h（M，+254 行，全属 T2a）、src/engine/asset/model/pmx_model.cpp（M，+525/-165，全属 T2a）、docs/开发手册/engine/asset/model/pmx_model.md（M，+141/-26，全属 T2a）、tests/engine/test_model_dispatcher.cpp（已提交，不在未提交列表）。无基线外意外改动混入这 3 个 M 文件。

【工作区未改动证明】git status --porcelain 项数：验收开始 576 → 结束 576，T2a 三文件仍为 M 未被我触碰。

## 未完成项
- §3.2 注释禁令新增违规 39 行需修复轮整改（pmx_model.h 30 行、pmx_model.cpp 9 行），明细见 issues
- 提交卫生：T2a 的 tests/engine/test_model_dispatcher.cpp 改动已被卷入无关提交 28a1dfd3（STL 入库），无法再从该提交剥离；后续需在 CHANGELOG/检查点如实记载归属，避免 C8 逐 hunk 归属失效
- C2「7 个固定目标」口径已与现实（8 个）不符，需在 T6/T7 收口时重新校准并写入方案与手册

## 遗留风险
- war_capture_guard_t 覆盖全局 output callback（MES::set_output_callback 为进程级），析构时置空而非还原原回调。当前安全仅因 debug::test 框架本身不设置该回调（已核实 src/debug/test/ 与 include/debug/test.hpp 无 set_output_callback 调用），且 ctest 未配置并行。若日后框架或其它测试设置全局回调，或该目标被并行执行，会出现回调互相踩踏；建议改为保存原回调再还原
- 软体物理头 25 vs 24 字节差额仍未裁决，且 20 个 fixture 全为 PMX 2.0 ⇒ 软体块解析路径从未被执行验证，2.1 真样本到手前该分支属未验证代码
- QDEF（type=4）同样无真样本（分型 hist[4]=0），其字段读取逻辑未经运行验证
- 未知 morph 类型（type>10）且偏移数=0 时以 type 原样入库，消费方须自行判 type<=10；若下游漏判会静默产生空 morph
- byte_size 由 2946163 → 8672109（≈2.9×），按 byte_size 卡 LRU 预算的调用方需复核 512MB 默认预算的实际可用条目数

## 下一步建议
整体判定「通过」，但含 1 项必须整改的 STANDARDS 违规（§3.2）。建议：(1) 派 T2a 修复轮仅做注释整改——把 pmx_model.h 30 行、pmx_model.cpp 9 行新增注释中的 ** 与反引号去掉（保留整行分隔线），改完重跑 ctest 确认零回归；(2) 修复轮顺带把 war_capture_guard_t 改为保存/还原原回调，消除全局回调踩踏隐患；(3) 在检查点与 CHANGELOG 如实记载 tests 文件已被 28a1dfd3 夹带的事实；(4) T6/T7 收口时把 C2 的「7 目标」校准为实际 8 目标。修复轮为纯注释与测试辅助改动，不影响已通过的数据入库行为与金标，故不阻塞 T2b 启动。
