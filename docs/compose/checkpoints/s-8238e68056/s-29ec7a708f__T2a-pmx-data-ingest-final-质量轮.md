# T2a-pmx-data-ingest-final-质量轮

生成时间：2026-12-14T14:55:34.730Z
> 会话：s-29ec7a708f

## 本轮目标
对当前最新代码独立重新验收 T2a（=P-T1 engine PMX 数据入库），替代已过期的前一份质量轮检查点。不复用任何前轮输出：自行按 C1 在固定 build 目录构建 8 目标、自行复跑 ctest 与 dispatcher、自写 Python 探针从 fixture 字节独立复算 byte_size 双金标与旧金标、自建注释违规「当前−HEAD」集合差并把残留行号映射到 diff hunk 区间、逐条核对 P-T1 六项与总方案 §6 T2a 质量门、终检手册 §5.2/§5.5 一致性、复核四项遗留项登记是否充分。只读，不改代码/测试/文档/构建脚本。

## 变更文件
- 无：本轮为只读质量轮，未修改工作区任何文件。git status --porcelain 项数验收开始 577 → 结束 577（无增减），T2a 三文件（pmx_model.h / pmx_model.cpp / test_model_dispatcher.cpp）与 test_context_host.cpp 状态全程未变，均为 M。
- 唯一写入是本检查点文件本身（longrun checkpoint）与仓库外临时探针 %TEMP%\t2a_qa_probe_final.py / %TEMP%\t2a_qa_final_check.py / %TEMP%\t2a_emoji2.py / %TEMP%\t2a_old.py / %TEMP%\t2a_detail.py（均在系统临时目录，不入仓库）

## 关键决策
- 判定：通过（最终）。A–F 六组全部通过，未发现阻塞结案的缺陷。
- 注释终检采用比前轮更强的双判据并自行重算：(1) git diff -U0 HEAD 的 + 行逐行筛 **、反引号、三反引号、emoji（emoji 用 [\u2600-\u27BF\u2B00-\u2BFF\uFE0F\U0001F000-\U0001FAFF]，显式排除 ⑱/⑲ 等带圈数字与整行分隔线 =====/-----/*****）命中 0；(2) 「当前违规行集合 − HEAD 违规行集合」多重集差，三文件均为空集（.h 当前 54 / HEAD 57；.cpp 当前 11 / HEAD 18；.test 当前 16 / HEAD 19）；(3) 更强判据：把三文件全部当前违规行号映射到各自 diff 的 + hunk 区间，inside=0、outside 分别为 54/11/16 ⇒ 无一条残留落在本次新增行内。
- 前轮争议的 pmx_model.h L33/36/37/78 四行经本轮独立复核确认仍为历史存量：其内容与 HEAD 逐字相同、仍含 ** 与反引号、在 diff 中位于 hunk 间隙（context 行）而非 + 行，按 STANDARDS §3.3 容忍，不判为本次问题。
- byte_size 双金标由本轮自写探针从 fixture 原始字节独立复算命中：主模型 茜特拉莉_夏日.pmx = 8672109，组 Σ5 成员（杯 46069 + 书 76992 + 武器 458264 + 茜特菈琳 388225 + 主模型 8672109）= 9641659；并同时复现旧金标 2946163（= 2121372 + 821904 + Σ纹理 121 + Σ材质 1452 + 文档串 1314），互证 §5.5 公式口径无误。
- 实现轮/修复轮自述的测试注释数值由探针独立复现：deform 分型 16811/19278/21748/1090/0、morph 偏移总数 26838、IK 链 6、显示帧元素 419、bones 439、morphs 67、frames 12、rigid 335、joints 503 —— 全部与测试断言一致。
- 已知事实复核仍成立：k_case_total=21，DEBUG_TEST 实数 21；T2a 真增量 2（⑱ pmx.tail_blocks_ingest L1039、⑲ pmx.error_semantics_unchanged L1149），17→19，后续无关提交 28a1dfd3（STL 入库）再加 stl.format_and_route / stl.legacy_compat_layer 两个用例使 19→21。ctest 目标实为 8 个（第 8 个 test_depth_backproject_cv 由 84113e31 于 2026-12-03 新增），是方案与现实的时差，不是违规。
- 发现并记录一处口径瑕疵（非本轮新增、不阻塞结案）：手册 §5.2 L371 与头注 L343-344 表述「七个计数字段恒等于对应容器 size()」，但 ik_bone_count 是 bones 中 flags bit5 置位者的**子集计数**（实测 4，bones.size()=439），并非容器大小。该措辞由 T2a 新增（diff 中为 + 行），属表述精度问题；头文件 L346 行注已正确写明「== bones 中 flags bit5 置位者」，测试 L1071-1075 也按子集口径独立断言，故实现与测试无误，仅 §5.2 L371 的「七个」概括过宽。建议 T6 文档收口轮改为「六个条目数计数 + ik_bone_count 子集计数」。
- C2「7 个固定目标」口径与实测 8 个不符，属方案文本待校准项（前轮已登记），本轮确认 tests/engine/CMakeLists.txt 对 HEAD 零 diff、add_test 实测 8 个，T2a 未新增测试目标。

## 验证方式与结果
【A 测试实跑（不复用任何前轮输出）】按 C1 用 build 工具在固定 build 目录构建 8 个目标（Release / VS 18 2026 / x64），首次遇已知的 LNK1104「无法打开 build\src\parser\Release\mylib_parser.lib」（外部工作流并发占用 build/），等待约 25s 后重试同一命令成功，exit 0、零错误（仅既有 LNK4075「忽略 /INCREMENTAL」与 LTCG 提示）。全程未换构建目录、未改 ACL/完整性级别、未关安全策略、未使用 sandbox_permissions。
ctest --test-dir build/tests/engine -C Release --output-on-failure → 「100% tests passed, 0 tests failed out of 8」，Total Test time (real) = 25.97 sec。逐目标耗时：test_coordinate 0.14s｜test_context_spike 1.45s｜test_context_host 8.59s｜test_ui_canvas_bridge 14.28s｜test_engine_runtime 0.44s｜test_ecs 0.40s｜test_depth_backproject_cv 0.24s｜test_model_dispatcher 0.40s，全 Passed。
直跑 build\tests\Release\engine\test_model_dispatcher.exe → 「[==========] 21 tests ran」「[  PASSED  ] 21」「[model_dispatcher] 真空跑 0/21（本套纯 CPU 无环境依赖：N=0 ⇒ 用例真跑，预期 21/21）」，EXITCODE=0。源码 k_case_total=21（L101），DEBUG_TEST 实数 21，非真空跑成立。

【B 质量门逐条】
P-T1 六项（2026-10-27 方案 §6 T1 质量门）：
① 5 fixture 全量 parse_pmx 成功且 EOF delta=0 —— 通过。测试⑱ L1056-1058 DEBUG_ASSERT_TRUE(r.ok())；本轮自写探针独立解析全部 20 个 fixture，EOF delta 全为 0（ALL_EOF_ZERO=True），双向互证。
② 各 *_count == 容器 size()、vertex_deforms.size() == vertices.size() —— 通过。测试⑱ L1061-1070 六个条目数计数逐一断言、L1076 deform 等长断言、L1077-1079 add_uv 长度断言；探针复现 bones 439 / morphs 67 / frames 12 / rigid 335 / joints 503 / soft 0。
③ static_assert(sizeof(pmxVertex)==36) 保持、min_stride 公式不变 —— 通过。pmx_model.cpp L62 在位，另有 L66-75 十条 P-T1 POD 布局断言（共 11 条）；min_stride = 38u + adduv*16u 仍在 L489，L490 预检使用它；pmxVertex 结构体在 diff 中零 hunk。
④ byte_size 非零且随入库增长、手册公式逐项对齐 —— 通过。探针复算 8672109 / 9641659 精确命中测试断言（L928 / L965），旧金标 2946163 亦复现；byte_size() 实现仍在 pmx_model.cpp L1181（pmxModel）与 L1260（pmxGroupModel），计法 R1 整块 / R2 逐成员与手册 §5.5 逐项吻合。
⑤ 尾部块失败语义不变（_war 停走保已解析内容）—— 通过。测试⑲ L1149+ 运行期构造截断样本断言停走且成功返回；实测 dispatcher 全绿即证。
⑥ 未知 deform 类型仍 parse_error —— 通过。pmx_model.cpp L577-583 default 分支仍 return fail(e, parse_error, "顶点 N：未知变形类型 X（无法推进偏移）@偏移 M")；测试⑲ L1167 断言 message 含「未知变形类型 5」。
总方案 §6 T2a 质量门（L116）：P-T1 验收项逐条通过 ✓；pmxDocument 出现已入库容器 ✓（pmx_model.h L334-341 八个容器 add_uv / vertex_deforms / bones / morphs / display_frames / rigid_bodies / joints / soft_bodies）；跳过计数口径同步更新 ✓（L345-351 行注均改「== 容器.size()」）；byte_size 手算金标更新且测试通过 ✓；手册 §5.2 与代码一致 ✓；ctest 全绿 ✓。
公共条目（L119）：三子轮检查点齐全 ✓（实现轮在 docs/compose/checkpoints/s-8238e68056/，质量轮+修复轮+修复审查轮+注释清理修复轮在 %TEMP%/dsh-checkpoints/s-29ec7a708f/，共 5 份）；新用例均在现有目标内 ✓（⑱⑲ 均在 test_model_dispatcher 内）；未新增测试目标（C2）✓（tests/engine/CMakeLists.txt 对 HEAD 零 diff，add_test 实测 8 个）。

【C 注释规范终检（STANDARDS §3.2）】自写脚本 %TEMP%\t2a_qa_final_check.py 三判据：
- + 行筛选：.h 234 行 / .cpp 406 行 / .test 9 行，** 命中 0、反引号 0、三反引号 0、emoji 0（plus_viol 三文件均为 []）。
- 集合差（多重集，按行文本）：「当前违规行 − HEAD 违规行」= 空集，三文件 residual 均为 0。计数 .h 当前 54 / HEAD 57（-3），.cpp 当前 11 / HEAD 18（-7），.test 当前 16 / HEAD 19（-3），说明本轮之前的整改是净减少，无新增。
- hunk 映射（更强判据）：.h 6 个 hunk / .cpp 52 个 hunk / .test 8 个 hunk；当前违规行落在 + hunk 区间内者 inside=0，区间外 outside 分别为 54 / 11 / 16 ⇒ 残留 100% 为历史存量，无一条在本次新增行内。
- 上一轮清理的两行已确认是纯文本：test_model_dispatcher.cpp L1085「// 补充扫描：fixture 目录下全部 .pmx（含 芙宁娜(13) / 明日方舟：终末地_祀(2)」（原 **全部** 已去标记）、L1170「// ── D5-a：尾部块截断 → _war 停走、已解析核心内容照常返回成功 ──」（原 `_war` 反引号已去）。目标模式 grep（\*\*全部\*\*|`_war`）全文 0 命中。
- 全文件 emoji 专项（窄集合）：三文件均 0 命中。

【D 行为零变更交叉验证】
- git diff --stat HEAD 三文件：pmx_model.h 254 行（+234/-20）、pmx_model.cpp 525 行（+406/-119）、test_model_dispatcher.cpp 14 行（+9/-5）。判定：.h/.cpp 为 T2a 结构定义与解析字段（数据入库本体，非本轮改动）；.test 的 +9/-5 全部是注释文本替换（2 行去标记）+ war_capture_guard_t 保存/还原原回调（#include <functional>、saved_ 成员、构造赋值、析构 std::move 还原）——纯注释与测试辅助，无产品行为改动。
- 金标：8672109 在 test L928（注释算式 L927 同值）、9641659 在 L965，数值未变；本轮 git diff 中这两个数字无任何 +/- 行。
- 11 条 static_assert 在位（cpp L62、L66-75）；sizeof(pmxVertex)==36 在 L62；min_stride 公式 L489 未变。
- byte_size() 实现仍在 L1181 / L1260；未知 deform → parse_error 仍在 L577-583。
- tests/engine/test_context_host.cpp 未被本任务触碰：mtime 2026/11/15 14:47:55，早于本会话。
- docs/开发手册/ 本轮无新增改动：pmx_model.md mtime 2026/11/17 21:51:24（未变）；该文件 M 状态属 T2a 实现轮存量（numstat +141/-26，与本轮前记录一致）。
- 仓库内无本任务引入的 *.orig/*.rej/*.bak（唯一 *.bak 是 examples/docker-helper/res/docker-web.html.bak，mtime 2026/7/18，与本任务无关且未被 git 跟踪）。

【E 手册一致性】docs/开发手册/engine/asset/model/pmx_model.md
- §5.2 L354 标题已是「支持清单（P-T1 入库后；原「r1 跳过清单」作废）」，表格 12 行逐条列头/顶点+add_uv/顶点+deform/面/材质/纹理/骨骼含 IK/morph 11 类/显示帧/刚体+关节/软体，与代码实况一致。
- 容器名逐条对得上：add_uv / vertex_deforms / bones / morphs / display_frames / rigid_bodies / joints / soft_bodies 与 pmx_model.h L334-341 完全一致。
- *_count 新口径：§5.2 L371 与 §7 L580 均写「条目数，恒 == 容器 size()」；头注 L343-351 同步。仅 ik_bone_count 一处概括过宽（见 issues）。
- byte_size 计法与金标：§5.5 L417-451 公式与 pmx_model.cpp L1181-1253 实现逐项对应（R1 整块 / R2 逐成员、行内标量不计）；L455-456 金标 8672109 / 9641659 与探针复算完全一致；L458 量级警示（≈2.9×）在位。
- 过期措辞 grep：现存「跳过」字样全部是「原跳过清单作废」「偏移推进与旧跳过版逐字节相同」「不再有任何跳过计数残留」等正确对比/否定表述，无「整体跳过只计数」类残留过期断言。
- §6.2 结构要素：页首引用块（L3-5 模块文件/职责/交叉链接）、编号目录（L7-15）、章节顺序编号、表格化、自仓库根路径写法、§7 常见问题易错小节（L574-590）均保持，本次改动未破坏既有样式。

【F 遗留项定性复核（只判登记是否充分）】
1. 软体物理头 25 vs 24 字节差额 —— 登记充分。pmx_model.h L294-297 结构注写明「规范 24 + 1 字节 reserved = 现行 25」、手册 §5.2 L375 有独立警示块，代码 L1078-1090 确实按「读 24 字节规范字段 + 1 字节 reserved」推进。定性成立。
2. 软体与 QDEF 无真样本 —— 登记充分，且本轮用探针独立证实：20 个 fixture 全部 version=2.00（ALL_VER_2_0=True）、soft_bodies 恒 0（ALL_SOFT_ZERO=True）、QDEF 分型 hist[4]=0（ALL_QDEF_ZERO=True）。手册 §5.2 L375 已写明「全部 fixture 均为 PMX 2.0（软体块从未被执行）」。
3. 未知 morph type>10 且偏移数=0 原样入库 —— 登记充分。pmx_model.cpp L868-871 门控为「oc > 0 才进类型分派」，L951-955 default 报 _war 停走；手册 §5.3 L396 已注「与 r1 相同静默通过，type 原样保留、偏移为空」，消费方须自行判 type<=10 的责任已明示。
4. byte_size ≈2.9× 增长 —— 登记充分。手册 §5.5 L458 警示块 + §7 L590 FAQ 双重登记，明确「按 byte_size 卡缓存阈值的调用方需复核」，并给出 2946163 → 8672109 具体数值。

【工作区未改动证明】git status --porcelain 项数：验收开始 577 → 结束 577。T2a 三文件与 test_context_host.cpp、tests/engine/CMakeLists.txt 状态全程未变。

## 未完成项
- 手册 §5.2 L371 的「七个计数字段恒等于对应容器 size()」概括过宽：ik_bone_count 实为 bones 中 flags bit5 置位者的子集计数（实测 4 vs bones.size()=439）。建议 T6 文档收口轮改为「六个条目数计数（bone/morph/display_frame/rigid_body/joint/soft_body）+ ik_bone_count 子集计数」。不阻塞 T2a 结案（头注 L346 与测试 L1071-1075 均已按正确口径写明）。
- C2「tests/engine 7 个固定目标」与实测 8 个（test_depth_backproject_cv，由 84113e31 于 2026-12-03 新增）不符，属方案文本待校准项，建议 T6/T7 收口时修订 §1 C2 与 §2 验收基线。
- 提交卫生：tests/engine/test_model_dispatcher.cpp 的 T2a 原改动已被无关提交 28a1dfd3（STL 入库）夹带固化，后续守卫改动与注释整改叠加在其上，当前为未提交 M；提交归属须由父会话在 CHANGELOG 如实记载（C8/C12 逐 hunk 归属失效）。

## 遗留风险
- 软体（PMX 2.1）与 QDEF（type=4）解析路径从未被执行验证：本轮探针独立证实 20 个 fixture 全为 2.00、soft_bodies 恒 0、hist[4]=0。取得 2.1 真样本前，这两条分支属未验证代码。
- 软体物理头 25 vs 24 字节差额仍未裁决（现行保持 25 = 规范 24 字段 + 1 字节 reserved）。属行为变更，需 2.1 真样本后单独决策。
- 未知 morph type>10 且偏移数=0 时以 type 原样入库，消费方须自行判 type<=10；下游漏判会静默产生空 morph。
- byte_size 由 2946163 → 8672109（≈2.9×，deform 平行数组 4.24 MB 占大头）；按 byte_size 卡 LRU 预算的调用方需复核 512MB 默认预算的实际可用条目数。
- war_capture_guard_t 已改为保存/还原原回调，消除了「析构把别人的回调抹成空」，但仍操作进程级全局状态且无互斥；若日后 debug::test 框架自身设置该回调、或该目标被并行执行，仍可能互相踩踏。
- 前轮记录存在两处自述不准确，若后续轮次直接引用会得到错误基线：质量轮把 .cpp diffstat 记成「+525/-165」（实测 +406/-119，总数 525 相同）；修复轮自述「.h L33/36-37/78 一并清零」不成立（实际未改、与 HEAD 逐字相同）。

## 下一步建议
建议父会话：(1) 以本轮证据判定 T2a 通过并结案，可启动 T2b（=P-T2 rhi 多贴图绑定）；(2) 把手册 §5.2 L371 的「七个计数」表述精度问题登记为 T6 文档收口项（不阻塞 T2b）；(3) 在 CHANGELOG 记载 test_model_dispatcher.cpp 被 28a1dfd3 夹带的提交卫生事实；(4) T6/T7 收口时把 C2 的「7 目标」校准为实际 8 目标。
