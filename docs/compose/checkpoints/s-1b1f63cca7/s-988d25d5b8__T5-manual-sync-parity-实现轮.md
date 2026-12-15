# T5-manual-sync-parity-实现轮

生成时间：2026-11-22T06:42:41.835Z
> 会话：s-988d25d5b8

## 本轮目标
开发手册同步（parity.md 单文件）：把 T4 最终口径（conv 列单元对齐闭环）与 T5 取证事实写入 docs/开发手册/ai/neural_network/v3/parity.md 的 §5/§8/§10，不改代码/不构建/不跑 bench/不动其它文档。

## 变更文件
- docs/开发手册/ai/neural_network/v3/parity.md §5 → 追加 5.1「T4 闭环结果（2026-11-22，第 2 棒）」：病根（行单元 j0=oh0*Wout 非 16 倍数⇒微核路径分叉）、改法（列单元=16 列 tile+尾部单列，u0/u1→j0/ncols，N>1 ⇒ units=N*(ntiles+tail)）、改动面恰 4 文件、位级门（两态 memcmp==0/三跑逐字相同 SHA 64ABF55B…/对拍 54·parallel_calls=32·peak_blocks=16·最大绝对差 0.000·非逐位档 0）、plan_hash 三档逐字（dc1972e3b1876bbb / bb0067336ec62d80+00d2fec441a14819+nodes=37 / 5952f002b21f1ab6+1d023c569bc19417）、3 字段收敛（D0F75D01… 等价）、口径更正（144 组合 83 更松/49 更紧，非单向放松）、与 §8 关系（缺省仍 false、待裁定）
- docs/开发手册/ai/neural_network/v3/parity.md §8：导语注明「缺省 false 的原因是 T4 前结论」；把「通道仍缺的条件」拆成已落地（列对齐）/未做（翻缺省+全量门）两步；新增「T4 之后（2026-11-22）的通道状态」4 段（office@640 memcmp/对拍/plan_hash 未复验、pooling/concat/BN intraop 未复验、翻缺省须用户裁定+全量回归）+「收益上限为什么最大」（T5：30 inline 节点占 99.5% wall、有效并行度 0.9957~0.9999 ⇒ 执行链≈单线程、c2f 73.2%）；历史三次观测表与 T4 前归因段原样保留
- docs/开发手册/ai/neural_network/v3/parity.md §10：第 2 条改为「conv 侧对齐已落地、全链路复验未做」；新增第 11 条（inline_intraop 缺省待用户裁定，翻 true 需 office@640 全链路 memcmp+对拍+plan_hash 台账+v1/v2 回归；executor.h:90-95 描述待裁定后改）与第 12 条（T5 2026-11-22：V3/V1 0.98–1.03 无收益，c2f 73.2% 单线程是主战场，引 executor.md §10.2 / old/t5_logs/T5_evidence.md §4/§7.1）

## 关键决策
- 只改 parity.md 一个文件：git diff --stat 显示 1 file changed, 31 insertions(+), 3 deletions(-)；无代码/构建/bench/其它文档改动
- 数字与口径逐字照抄方案 §8.1 与 T4 修复轮/修复审查轮检查点，不新增未取证数字；T5 三个数字（99.5%/0.9957~0.9999/73.2%）与同日落地的 executor.md §10.2 交叉核对一致
- §5 新增小节用「### 5.1」而非改 top-level 序号：目录（只列 1~12 章）保持原样，与 §7.1/§12.1 的既有风格一致
- T4 前结论（inline_intraop=true ⇒ 1~3 ULP、三次观测表、归因段）全部保留，只在其后追加「T4 之后」的限定，避免读者把 T4 前结论当现状

## 验证方式与结果
重读 §5（含新增 5.1）/§8/§10：①历史结论无删除——§8 三次观测表（53913~59510 / 59911~61111 / 53836）与 T4 前归因段逐字保留，§10 第 1、3~10 条未动；②「待用户裁定」始终写成待裁定（§5.1 末段、§8 三处、§10 第 11 条），未写成已决；③83/49 写成「83 组更松 / 49 组更紧，方向依形状而变」，并显式否定实现轮「更松」的误述；④改动面/位级门/plan_hash 与方案 §8.1 逐字一致（4 文件、54/32/16/0.000/0、三个 hash 对）；⑤交叉引用可解析：./executor.md §4/§10.2（§10.2 于 2026-11-22 14:42 由同级实现轮落地，已实测存在）、../operators/conv2d_operator.md §5.7（存在）、executor.h:90-95/conv2d_operator.cpp 为仓内真实路径；⑥目录与 1~12 章序号未变。

## 未完成项
- inline_intraop 缺省是否翻 true —— 待用户裁定（本轮只写「待裁定」，不含倾向性结论）
- executor.h:90-95「1~3 ULP」注释是否更新 —— 待用户裁定
- 全链路复验（office@640 的 memcmp/对拍/plan_hash、pooling/concat/BN intraop 位级）—— 未做，已在 §8/§10 挂账

## 遗留风险
- §8「T4 之后」段的「office@640 未复验」是**未取证现状**而非否定结论：若将来实测通过，需按同一口径改写成台账，不能直接引用本轮措辞当验收
- T5 的 99.5% 是「30 个 inline 节点占逐算子 wall 总量」的口径，不是「帧时间占比」；本文照抄 T5 口径并标注来源，避免被误当成池占用率或算子内线程可观测（裁定 C）
- §5.1 的位级门数字引用 T4 修复轮的 test_intra_op_parallel 汇总；脚本/测试钩子（feed_work_sample）若变动，54/32 会变，需随台账重录
- 同一工作区有并行子代理在改 executor.md/gpu_backend.md：本轮只读引用 executor.md §10.2，未改该文件（git status 中该文件的 M 不是本轮所为）

## 下一步建议
父会话：①把两种「待裁定」项提交用户（inline_intraop 缺省、executor.h:90-95 描述）；②若用户裁定翻 true，另立轮次做 office@640 全链路位级门 + plan_hash 台账 + v1/v2 回归；③质量轮可只读复核本文与方案 §8.1 的逐字一致性（改动面、54/32/16、三个 plan_hash、83/49）。
