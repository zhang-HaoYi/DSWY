# T10-exec-doc-修复轮

生成时间：2026-11-20T14:34:10.398Z
> 会话：s-6be2ea3dcb

## 本轮目标
T10.3 文档收口：把质量轮指出的 4 处口径/证据缺陷改正，并把用户 2026-11-20 22:50 的两条裁定原样落盘到 gpu_backend.md 与方案（只改文档，零代码/零 git）。

## 变更文件
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:13 — TOC §2 去掉「（计划中）」，链接改 #2-设备能力查询-api（与标题 `## 2. 设备能力查询 API` 锚点一致）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:366 — §11.4 良态 ULP 行：ONNX 由「34/37 行超门」改为「超门 37/37 行」，JSON 保留 34/37
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:375 — 新增行数台账：71 条 ROW-FAIL = 37(ONNX)+34(JSON)
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:332/396 — 禁读 gpu_output_cache_ 的证据命令改 `git grep -n --untracked`（等价 rg -uu），并记为 3 条注释命中（gpu_executor.h:13、gpu_executor.cpp:9/:355）⇒ v3 树内仅注释提及、无代码读取；注明旧不带 --untracked 对本轮 4 个未跟踪新文件是盲区
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:147-160 — §4.2 改为「层级 × 档」门表：算子级（官方门，fp32 max_abs≤1e-4 + 良态 ULP≤256；fp16 max_abs≤5e-3、ULP 只打印）/ 链级（fp32 max_abs 仍设门、max_ulp 只诊断；fp16 不设门不承诺）+ 两段「为什么链级不设 ULP 门/为什么 fp16 只按算子级验收」（含 9.5e-7 ≈ 紧 100× 的理由）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:377-385 — §11.4 把「两条未达门的分析与口径建议（待裁定）」改为「已裁定为诊断」，原样落盘用户 22:50 裁定 a/b 原文，保留归因分析不改数值
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:298-301 — §10 新增第 6 行（链级 ULP/链级 fp16 是否设门 → 已裁定 22:50，含两档口径与理由）与第 7 行（混合精度策略未立项）
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:394 — §11.5 门状态：max_abs 门 PASS、链级良态 ULP 改为诊断（不再写 FAIL 待裁定）；:401 待办改为三条例未实测遗留 + 明确链级 ULP/fp16 已裁定不再待办
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:307/205 — 锚点修正：registry.cpp:243-245 补全路径为 src/AI/neural_network/v3/registry/registry.cpp:243-245（原裸名 NOTFOUND）；§7 的 lower.cpp:335/:354 改为 :348/:366（T10.3 新增 gpu_capable_key 后行号位移）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:181-201 — §6 T10.3 标题改「已完成 2026-11-20」，门状态逐条重写：PASS 的门（office 两前端+设备自证、分流 32/5 按 arity 判定、max_abs 4.959e-05/5.7e-05、回退 memcmp=0 两臂、plan_hash 四值、禁读缓存、零改动面、inflight 确定性）+ 两条改为诊断（链级 ULP 2848/2176、链级 fp16 0.25）+ 三条未实测遗留（混合计划真实回退节点逐字节对拍、异常降级计数实测、DXC 不可用路径）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:187 — 口径修正入文：任务书原写 single_device_calls==11，实测 office single=32/multi=5（4 concat arity=2 + detect_head arity=3），13 键分类 11/2、运行期 10/2（dfl_anchor 编译期折叠 0 派发）⇒ 判定改为「每节点按 arity 分流 + 计数可解释」
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:36 — §1 G2 追加「验收层级（用户 2026-11-20 22:50 裁定）」：只卡算子级、链级 max_abs 仍设门、链级 max_ulp 诊断、fp16 只按算子级、链级 fp16 不承诺
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:320/327 — §10 第 1 项改为「T10.3 已完成，T10.4 待实施（补 21 个 test_gpu_* + 三条遗留）」；已关闭项加第 ⑥ 条（链级 ULP/fp16 是否设门 → 已裁定 22:50，含落点）
- docs/compose/plans/2026-11-18-t10-dx12-gpu-execplan.md:253-260 — 锚点修正 4 处（T10.3 源码位移）：exec_plan.h :109/:112/:117 → :117/:120/:125；lower.cpp :59/:234 → :66/:243；lower.cpp :335/:354 → :348/:366

## 关键决策
- 门的口径改为「层级」维度：算子级 = 官方门（T10.4 13 键逐算子对拍），链级只延续 fp32 max_abs 门；链级 ULP 与链级 fp16 全部降为诊断，原文数值一个不改
- 禁读缓存证据固定为 `git grep -n --untracked`（或 `rg -uu`），并把「仅注释提及」的 3 处行号写进正文，避免再次用会跳过未跟踪文件的命令自证
- 方案侧不只改 T10.3 门块：同步 §1 G2（层级口径的来源）与 §10 已关闭项 ⑥，避免方案内部出现「G2 仍写链级 ULP 门」的自相矛盾
- 锚点修正按「T10.3 源码位移」处理：exec_plan.h 因新增 backend 字段后移、lower.cpp 因新增 gpu_capable_key 后移，全部按当前工作树实测行号重写，不改文档语义

## 验证方式与结果
锚点：`pwsh docs/compose/tools/check_anchors.ps1 -Md <file> -Root "E:\文档\work_space\C++\My_lib"` → gpu_backend.md `SCALE=81 OK=81 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`（收口前 SCALE=75 OK=73 MISMATCH=1 NOTFOUND=1 VERDICT=FAIL）；方案 `SCALE=276 OK=276 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS`（收口前 SCALE=273 MISMATCH=4）。残留 grep：两文档均已无「（计划中）」「34/37 行超门」（ONNX）；「single_device_calls == 11」仅作为「不再硬写」的说明性提及出现在方案 :187，不作为门。语义抽查 ≥3：①gpu_backend :13 `#2-设备能力查询-api` 与 :34 标题 `## 2. 设备能力查询 API` 锚点一致；②:366 ONNX「超门 37/37 行」+ :375「71 = 37+34」与质量轮实测一致，JSON 保留 34/37；③:379-381 裁定 a/b 原文数值未改（1e-4 / 5e-5 档 / 9.5e-7 / 100× / 5e-3 / 0.25）；④:332 证据命令 `git grep --untracked` 实跑回 3 条注释（h:13、cpp:9、cpp:355），与正文「仅注释提及、无代码读取」一致；⑤方案 :181 标题「已完成 2026-11-20」+:187 分流口径（32/5、11/2、10/2、dfl_anchor N/A）与质量轮检查点第 4 条逐项相同。零构建、零源码改动、零 git 写（仅 2 份文档）。

## 未完成项
（无）

## 遗留风险
- 链级 ULP/fp16 改为诊断后，若后续要求链级门，须先改 ULP 定义（幅度归一化），属口径变更而非实现修复
- 方案 :187 保留「single_device_calls == 11」字样作为「不再硬写」的说明，若后续自动 grep 门禁按字面匹配会误报，需人读上下文
- 锚点修正依赖当前工作树行号（含 T10.3 未提交改动与并行 vk 会话改动）；一旦这些改动提交/变基，行号会再次位移

## 下一步建议
交付给 lead 复核；T10.4 承接三条未实测遗留（混合计划真实回退节点逐字节对拍、异常降级计数实测、DXC 不可用路径）并把 13 键算子级对拍做成官方门。
