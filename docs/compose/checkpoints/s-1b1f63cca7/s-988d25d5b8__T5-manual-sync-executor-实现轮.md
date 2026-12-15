# T5-manual-sync-executor-实现轮

生成时间：2026-11-22T06:42:38.686Z
> 会话：s-988d25d5b8

## 本轮目标
开发手册同步（executor.md 单文件）：写入 T2 调试层开关/产物/字段口径与 T5 profile 取证结论，并给既有过时结论加时效限定。

## 变更文件
- docs/开发手册/ai/neural_network/v3/executor.md — §10 末尾新增 ### 10.1（MYLIB_V3_PROFILE 开关唯一途径 profile_switch.h:18、无 CMake option/-D、入口需 MYLIB_V3_PROFILE_DECLARE_LAYER、bench 已挂 :145、用完改回 0 重建；产物 JSON+13 字段 CSV+6 字段 frames CSV 直写 cwd、控制台只有 stderr 汇总行、[row]/[frame]/[gate] 仅 test_v3_profile_layer.cpp :474/:543/:592、方案前置条件 4 属方案侧偏差；wall_ms/peak_concurrency(裁定 C)/dispatched_tasks/path/frame_ms 口径；next_seq_ 帧号撞车、CPU+GPU 双臂、timeline 恒空(裁定 D)；关闭态 strings 0 命中 + V3R1003 灵敏度对照)
- docs/开发手册/ai/neural_network/v3/executor.md — §10 末尾新增 ### 10.2（环境 9955HX/Silent/office@640/latency 1；逐算子 c2f 73.2% 且前三 31.6%、BN 17.9%、sppf 4.2%、detect_head 4.1%、conv2d pool 0.49%；inline 30 节点占 wall 99.5%、dispatched=1/peak=1、有效并行度 0.9957-0.9999；帧分段 99.1-99.5%；观察者效应 1.0089/0.9436 均值 0.9762 且 <6% 只是上界；门位 CPU 2309.5ms 带外 54%、V3man/V1 0.98-1.03、DX12 195.7ms=0.085x；候选 4 项按证据强度，inline_intraop 缺省翻不翻待裁定）
- docs/开发手册/ai/neural_network/v3/executor.md — §3.1 末尾与 §10 A/B 表后各加「时效限定」注：1~3 ULP 结论是 T4 前的实测，T4 已改 16 列 tile+尾部单列并证 memcmp==0（parity.md §5），inline_intraop=true 经 v3 内联通道的位级复验尚未做、缺省仍 false、待用户裁定；历史数字保留
- docs/开发手册/ai/neural_network/v3/executor.md — §10「算子内 intraop 实测不能开」改为「T4 前实测不能开」+指向时效限定；电源段注明 T4 复跑窗口 Turbo，T5 为 Silent
- docs/开发手册/ai/neural_network/v3/executor.md — §11 第 1 条「仍需 T3/T5 展开」改「T5 已展开：c2f 73.2% 且全在 inline 单线程，块级并行仍未落地，下一步见 §10.2」；第 4 条加「并行度≈1.0，省的是池任务交接不是核数」

## 关键决策
- 只改 executor.md，不重编号：10.1/10.2 作为 §10 的三级小节追加在 §11 之前（§3.1 已有先例，目录只列 h2 故不动目录）
- T5 数字全部来自 T5_evidence.md，不写未取证量；node 0 wall=0.000 明确标「成因未取证、不参与热点排序」
- 「门都过但没有性能进步」如实写成 CPU 侧无收益，性能目标按 C12 明确为方向门
- 历史结论一律保留 + 只加时效限定段落，不删旧数字

## 验证方式与结果
重读改动段落并与 old/t5_logs/T5_evidence.md 逐数核对：73.2/17.9/4.2/4.1/0.49/31.6/99.5/0.9957-0.9999/99.1-99.5/1.0089/0.9436/0.9762/6.6%/2309.5/2184.7-2420.5/54%/0.98-1.03/195.7/0.085/518 行/65.9MB/8.0MB/0.35GB/s/22.8% 全部一致；profile 字段数 13/6 与 schema 常量一致；测试行号 :474/:543/:592 与 grep 一致；全文无「池占用率/池未被用满」类断言（只有裁定 C 的禁止性限定）；inline_intraop 三处均写「缺省 false、待裁定」；git diff 仅该文件 65+/4-，章节序号未动、未删历史结论。

## 未完成项
- inline_intraop=true 经 v3 内联通道的位级复验（九档 parity + 13 键台账）未做，待用户裁定后才可动缺省
- parity.md §8 / gpu_backend.md 的 T4/T5 同步不在本子代理范围（由并行子代理负责）
- node 0 conv2d wall=0.000 ms 成因未取证

## 遗留风险
- §3.1 时效限定引用的 parity.md §5 是「conv2d 块内核位级专项」，parity.md §8（operator intraop 残余）尚未随 T4 更新，两处措辞可能在后续手册同步轮出现口径重叠
- 工区内 parity.md/gpu_backend.md 正被其它子代理并行修改，本文件引用的 §5/§10.2 若被重排章节号需回查
- T5 结论依赖无干净窗的 A/B（<6% 仅上界），文档已按此限定，但读者可能误读 0.9762 为「ON 更快」
- inline_intraop 翻缺省与 executor.h:90-95「1~3 ULP」描述更新均为用户裁定项，本轮只标注未决

## 下一步建议
父会话汇总本文件与其它手册同步结果，交质量轮复核；两项用户裁定（inline_intraop 缺省是否翻 true、executor.h:90-95 描述是否更新）保持挂账。
