# T2a-pmx-data-ingest-修复审查轮

生成时间：2026-12-14T14:36:24.780Z
> 会话：s-29ec7a708f

## 本轮目标
只读复核 T2a 修复轮是否真正闭环质量轮所列三项（§3.2 注释禁令 39 行、emoji 2 处、war_capture_guard_t 保存/还原），并独立判断修复本身有无越界或引入行为变更；不采信修复轮自述，全部以自跑命令与自建集合差为证据。未修改工作区任何文件。

## 变更文件
- 无（只读修复审查轮，未修改工作区任何文件；git status --porcelain 项数验收开始 577 → 结束 577，T2a 三文件与 test_context_host.cpp 状态未变）
- 唯一例外：longrun checkpoint 本身写入本检查点文件

## 关键决策
- A1 注释禁令：新增行零违规成立。git diff -U0 HEAD 取 + 行后筛 **|`|```|⚠|★，.h 234 行 / .cpp 406 行 / .test 7 行命中均为 0
- A2 集合差自建（多重集口径，非行号口径）：整文件违规行数 .h 当前 54 / HEAD 57、.cpp 当前 11 / HEAD 18、.test 当前 18 / HEAD 19；「当前 − HEAD」三者均为空集 ⇒ 残留 100% 为历史存量。算术自洽：57−删除3=54、18−删除7=11
- A3 残留归属再验证（更强判据）：把整文件违规行号映射到 diff 的 + hunk 区间，.h（hunks 21-32/63-65/94-98/103-102/126-319/332-351）inside=0 outside=54；.cpp（52 hunks）inside=0 outside=11；.test（6 hunks）inside=0 outside=18 ⇒ 无一条残留落在本次新增行内
- A4 emoji：.h L293「注意 步进差额」、L313「重点 步进差额字节」、.cpp L1079「+ 重点 步进差额 1 字节」；三文件全文件 ⚠/★ 命中 0。指令只列 .h:293，实际 .h 有 293 与 313 两处，313 落在 + hunk 126-319 内属本次新增，清理正确不算越权
- A5 war_capture_guard_t：成员 std::function<void(MES::print_type,const std::string&)> saved_（L233），构造 saved_ = MES::get_output_callback()（L235，该 API 返回 std::function&，赋成员即拷贝），析构 set_output_callback(std::move(saved_))（L242）；#include <functional> 已补（L92）；与 print.hpp:54-55 签名逐字自洽。断言未动、k_case_total 仍 21（L101）、21 个 DEBUG_TEST 实跑 21/21
- B1 diffstat 实测：.h +234/-20（stat 254 行）、.cpp +406/-119（stat 525 行）、.test +7/-3；与质量轮 .h「+254 行」口径一致。质量轮原文记 .cpp 为「+525/-165」，与实测 +406/-119 字面不符但总数 525 一致 —— 判定为质量轮记录笔误（525 被误写在 + 位），修复轮自述「525/406+/119-」准确，不构成回归
- B2 行结构零变化的硬证据：.h 20 条、.cpp 119 条删除行逐条做多重集比对，全部逐字存在于 HEAD（notInHead = 0）；两文件行数增量 .h +214（=234−20）、.cpp +287（=406−119）与 numstat 精确吻合
- B3 金标与静态断言未动：8672109 在 test L928 与手册 §5.5，9641659 在 test L965；对 test 文件的 git diff 中无这两个数字（grep 零命中）⇒ 修复轮未碰。static_assert 11 条全在 pmx_model.cpp L62-75（1 条 pmxVertex==36 + 10 条 P-T1 POD）；sizeof(pmxVertex)==36 仍在 L62；min_stride 公式仍在 L489；未知 deform→parse_error 仍在 L577-583；byte_size() 定义仍在 L1181 / L1260，逐项计法（R1 整块 / R2 逐成员）与质量轮 L1181-1253 口径逐行吻合
- B4 未新增测试目标：tests/engine/CMakeLists.txt 对 HEAD 零 diff，add_test 实测 8 个（coordinate/context_spike/context_host/ui_canvas_bridge/engine_runtime/ecs/depth_backproject_cv/model_dispatcher）
- B5 未碰禁改文件：docs/开发手册/ 下无本会话新改动，pmx_model.md mtime 2026/11/17 21:51:24（早于本会话），其 M 状态属 T2a 实现轮存量（numstat +141/-26，与质量轮记录一致）；tests/engine/test_context_host.cpp mtime 2026/11/15 14:47:55，属用户并行编辑，未被本会话触碰；仓库内无 *.orig/*.rej/*.bak 残留
- B6 「+1 项 git status」解释成立：实测 577，test_model_dispatcher.cpp 确为未提交 M，且 28a1dfd3 确实提交过该文件（HEAD 版本即含 28a1dfd3 的 T2a 内容）⇒ 修复前该文件 clean、修复后变 M，+1 来源唯一。修复窗口（21:50 后）mtime 更新的其余 5 个文件均为 ?? 未跟踪（4 个 AI/v3 文件 + 1 个 plan 文件），本就计入 577 的未跟踪项，不增加项数
- C 裁定（明确）：修复轮自报的 .h「L33/36-37/78 共 3 处（4 行）也一并清零」不成立 —— 这 4 行当前内容与 HEAD L28/L31/L32/L71 逐字完全相同（IDENTICAL-TO-HEAD），且仍含 ** 与反引号（STILL-VIOLATING），在 diff 中是 context 行而非 + 行。故：(1) 不存在「超范围整改」，结果是安全的；(2) 但修复轮「按集合差同属本次新增、一并清零」的判定是错的（它们是 HEAD 存量、位于 hunk 间隙），其「变更文件」段与最终文件状态自相矛盾（「关键决策」段又写已回滚至 HEAD 原文，该段才是实况）。修复轮对此的自我怀疑（「若算历史存量则属轻微越权」）应被纠正为：不是越权，是根本没改，且新增判定错误
- D 独立重跑（不复用修复轮输出）：按 C1 用 build 工具在固定 build 目录构建 8 个目标，exit 0、零错误（仅既有 LNK4075/C4530 类警告）；未换构建目录、未改 ACL/完整性级别、未关安全策略

## 验证方式与结果
【结论】对质量轮所列三项：闭环。对「修复轮自述准确性」：1 处不实（C 项）。对「T2a 新增注释全面清零」：仍有 2 行残留（见未完成项 1）。

【构建】cmake --build build --config Release --target 8 目标 → exit 0，零错误。全程未改 ACL、未换目录、未关安全策略（C1 合规）。

【ctest 实测】ctest --test-dir build/tests/engine -C Release --output-on-failure → 100% tests passed, 0 failed out of 8，Total 26.77s。逐项：test_coordinate 0.13s｜test_context_spike 1.56s｜test_context_host 7.17s｜test_ui_canvas_bridge 14.99s｜test_engine_runtime 1.14s｜test_ecs 1.02s｜test_depth_backproject_cv 0.05s｜test_model_dispatcher 0.68s，全 Passed。

【dispatcher 直跑】build\tests\Release\engine\test_model_dispatcher.exe → 「21 tests ran」「PASSED 21」「真空跑 0/21（N=0 ⇒ 用例真跑）」，EXIT=0；k_case_total=21 未变，用例数未变。

【A 组】新增行违规 0（.h 234 / .cpp 406 / .test 7 行 + 行全零命中）；集合差「当前−HEAD」三文件均空集；残留行 insideAddedHunks 三文件均为 0；emoji 三文件 0 命中且两处改文字到位；war_capture_guard_t 保存-还原实现与 std::function 成员类型、#include <functional>、get/set_output_callback 签名自洽，断言与 21 用例未动。→ 闭环。

【B 组】diffstat .h +234/-20、.cpp +406/-119 与质量轮基线口径一致（质量轮 .cpp「+525/-165」为笔误，总数 525 相同）；20+119 条删除行逐字存在于 HEAD（notInHead=0）；金标 8672109/9641659 未动；11 条 static_assert 在位；byte_size 位置与公式未挪未改；CMakeLists.txt 零 diff、add_test 8 个；docs/开发手册/ 与 test_context_host.cpp mtime 早于本会话、未触碰；+1 项 git status 解释成立。→ 无越界、无回归。

【C 组】L33/L36/L37/L78 四行：与 HEAD 逐字相同 + 仍违规 + 落在 context 行 ⇒ 修复轮「一并清零」自述不实，但实际未改动它们，故无越权后果。其「同属本次新增」判定错误。

【D 组】8/8 ctest 全绿 + 21/21 直跑，独立复跑与修复轮自述数字一致。

【行为变更判断（我自己判断）】修复轮未引入产品行为变更。依据：①全部删除行逐字存在于 HEAD（多重集 0 差），行数增量与 numstat 精确吻合，说明没有夹带结构性改写；②新增的非注释行全部是 T2a 本身的结构体定义/解析字段/byte_size 计法，不是修复轮新增；③产品行为由测试钉住：金标 8672109/9641659、11 条 POD static_assert、min_stride 公式、未知 deform→parse_error、尾部块 _war 停走语义全部通过；④唯一语义性改动是 war_capture_guard_t 析构从「置空」改为「还原原值」，属质量轮明确要求的整改项，且仅存在于测试辅助代码（测试文件内匿名 namespace），不进产品二进制。故「无行为变更」的判断成立，但不是照抄其自述——是我用删除行多重集比对 + 金标/断言/实现位置三路复核得出的。

【工作区未改动证明】git status --porcelain 项数：验收开始 577 → 结束 577；T2a 三文件（pmx_model.h/.cpp、test_model_dispatcher.cpp）与 test_context_host.cpp 状态未变，均为 M；docs/开发手册/engine/asset/model/pmx_model.md mtime 仍为 2026/11/17 21:51:24。

## 未完成项
- T2a 新增注释仍有 2 行 §3.2 违规未清理：tests/engine/test_model_dispatcher.cpp L1085「// 补充扫描：fixture 目录下**全部** .pmx（含 …）」与 L1170「// ── D5-a：尾部块截断 → `_war` 停走、已解析核心内容照常返回成功 ──」。经核实这两行由 28a1dfd3（T2a 载体提交）新增，属「本次新增」；质量轮清单只统计了 .h 30 行 + .cpp 9 行、漏列测试文件，修复轮按清单执行故未处理。期望：去 ** 与反引号；实际：仍在
- 修复轮自述 C 项不实需在台账更正：.h L33/L36-37/L78（4 行）实际未被清理、与 HEAD 逐字相同且仍违规，「变更文件」段「一并清零」与「关键决策」段「已回滚至 HEAD 原文」自相矛盾，应以后者为准，并撤回「同属本次新增」的错误判定
- 提交卫生：tests/engine/test_model_dispatcher.cpp 的 T2a 原改动已被 28a1dfd3 夹带固化，本修复轮又在其上叠加守卫改动，现为未提交 M；提交归属须由父会话在 CHANGELOG 如实记载（C8/C12）
- C2「tests/engine 7 个固定目标」口径与实测 8 个（test_depth_backproject_cv）不符，待 T6/T7 校准

## 遗留风险
- test_model_dispatcher.cpp L1085/L1170 两行违规注释已被 28a1dfd3 固化进 HEAD，无法通过回退提交消除，只能靠后续触碰该文件时整改；若长期无人触碰，将作为「T2a 新增的 §3.2 违规」长期挂账
- 修复轮自述存在自相矛盾（变更文件段 vs 关键决策段），若父会话只读「变更文件」段会误以为那 4 行已被清理并据此结项，导致 §3.2 核查口径失真
- war_capture_guard_t 已改为保存/还原原回调，消除了「析构把别人的回调抹成空」这一种破坏，但仍操作进程级全局状态且无互斥；若日后 debug::test 框架自身设置该回调、或该目标被并行执行，仍可能互相踩踏（本轮未引入互斥，属已登记的既有风险）
- 质量轮记录的 .cpp diffstat「+525/-165」为笔误（实测 +406/-119），若后续轮次直接引用该数字做基线比对，会产生假的「改动量偏差」告警
- 软体物理头 25 vs 24 差额、QDEF 与 2.1 软体块无真样本、未知 morph type>10 消费方判型责任等既有风险本轮未触碰，状态不变

## 下一步建议
建议父会话：(1) 判定 T2a 修复轮对质量轮三项已闭环，可启动 T2b（rhi 多贴图）；(2) 把 test_model_dispatcher.cpp L1085/L1170 两行注释违规补入遗留清单，在 T6 文档收口轮或下一次触碰该文件时按 §3.3「变更该处注释时整改」一并清掉（不阻塞 T2b）；(3) 在检查点/CHANGELOG 更正修复轮 C 项自述（那 4 行未清理、非本次新增），避免后续轮次据此误判为「已清零 3 处越权」；(4) 提交时把 test_model_dispatcher.cpp 的守卫改动与 pmx_model.h/.cpp 注释整改归属 T2a 修复轮。
