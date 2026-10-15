# fp16/fp32 混合精度 · 接续提示词（阶段3 交接 · P4-r3 起 · 2026-10-14）

> 用法：把本文全文粘贴给下一个会话/子代理。下一会话看不到本会话对话，本文 + 方案文档 + P4 拆解计划 + 本会话完工记录即全部上下文。

## 1. 身份与总目标

你是 My_lib 仓库（`E:\文档\work_space\C++\My_lib`，C++20 训练推理库）的实现者。任务 = fp16/fp32 混合精度：**阶段 A（路线 A：存储 fp16 + fp32 计算）P4 收尾 + P5 性能 A/B**；**阶段 B（P6 路线 B 原生 fp16 计算）须用户明确指令后才开工**。

**首件动作（写任何代码之前）**：
1. 通读三份文档（按序）：
   - `docs/compose/plans/2026-10-11-fp16-fp32-mixed-precision.md`（方案书，必读 §0 硬约束 C1-C8、§9.2 双轨回归、§10 P4-P6、§11 风险）
   - `docs/compose/plans/2026-10-14-p4-breakdown-fp16.md`（P4 拆解计划，你本轮的施工说明书：改动清单 §2、测试门 §3、P2-前置 §4、执行顺序 §5、陷阱 §6、回报格式 §7）
   - 本文 §2-§6（已完战状态与纪律）
2. `git status` 快照 + `git log -1` 记 HEAD。
3. 找回上会话遗留产物（见 §5），确认离群归因子代理是否已交付结论。

## 2. 已完成状态（全部质量门 PASS，未 commit）

### 2.1 方案 P0-P3 + T4（上上会话，见 round-2 交接）

P0 基础设施 / P1 GradScaler / P2 路线 A 存储管线（46 个 fp16 着色器变体 + 14 算子接线）/ P3 BN fp16 4 对变体 / T4 demo 菜单开关——细节见 `docs/compose/plans/2026-10-12-fp16-fp32-handoff-prompt-round2.md` §2（该文仍是 P0-P3 权威记录，不得推翻）。

### 2.2 P4-r1 纯 CPU 批次（2026-10-14，质量门 FAIL→修复→复审 PASS）

| 项 | 结果 |
|---|---|
| c2f ON 臂（`test_gpu_c2f.cpp:1914-2325`） | 6 用例（3 形态×GL/DX12）；DX12 3 PASS（fwd≤0.0065/bwd≤0.0110/param≤0.0302），GL 3 曾因虚拟显示 SKIP（**后证实 GL 可用，须补跑**）；**判定分支未触发**（零编排层改动假设成立） |
| ciou/dfl 双语义对拍（`test_fp16_ops.cpp:1295-1420`） | (a) 两喂法位级一致 mismatch=0、loss bits `0x41cd1882`；(b) vs fp32 rel=2.976e-07 < 6e-7（已收紧，归因注释在位） |
| churn round-trip 臂 | `churn_s5_half_roundtrip_ema_arm` meanJ=0.7490 > 0.7（旧臂断言未动） |
| cand_pool round-trip 臂 | VERDICT ON==OFF 钉死（4/0/5/5 字面量）；membership_diff=0；bucket_drift=29 有逐锚 ratio 证据行（patho=9/mixed=20，ratio_off=4 原子→on=4.0007~4.0055 击穿） |
| targeted F10（min_pos_iou 边界） | same=8 / attributable_flip=0 / unexplained=0；0.25 滤 / 0.36 留金标 |
| OFF 门禁 | 五基线 `test_fp16_ops` **27** / bn_fp16 9 / yolov8_loss 34 / grad_scaler 6 / fp16_convert 8；targeted 55、churn 10、cand_pool 3、batch_grad_scale 4；hex total=`0x41C80FC9` box=`0x3F551B71` dfl=`0x41300FC2`；FNV `0xf14b8c5450fc0b08` |

r1 质量门曾 FAIL（2×P1：cand_pool VERDICT 恒真式断言 + 漂移无归因证据）→ 修复轮 → 复审 PASS。c2f 分轴容差 fwd=1e-2/bwd=2.5e-2/param=3.5e-2（推导在头注，非静默放宽）。

### 2.3 P4-r2 P2-前置真实数据集过闸（质量门 PASS）

- 新建 `tests/ai/neural_network/test_fp16_lowconf_realdataset.cpp`（~1105 行）+ `tests/ai/neural_network/CMakeLists.txt:1636-1661` 登记。
- **G-1**：preflight 复跑 `global_max|diff|=0.000232011 envelope_ok=yes`，**GL fixture 实测可用（RTX 5060 Laptop / GL 4.6.0 / 驱动 617.42）——虚拟显示环境疑虑已解除**。
- **G-2 分桶表**：apple K=139（train 前 64 + val 75 不 shuffle）、batch=4、seed=42、纯前向双臂。表在 `build/tests/Release/neural_network/p2_gate_buckets_apple_gl.md` / `_dx12.md`。
  - 位级同权重断言 PASS（params=240 / floats=3,016,422 / mismatch=0）。
  - 低 conf 四桶（GL）p50/p90 双臂几乎重合（差 ~1e-4）；conf<0.01 桶 n=1,202,663 mean|diff|=0.00908 max=0.5550。
  - **k_dot_eps=5e-3 包络硬断言两臂红（GL worst 86.98 / DX12 123.27）**——断言未放宽。
  - 小目标口径：apple 无 COCO-32² 小框（p25=211934 px²），阈值降级 `max(32²,p25)`——**用户已确认**。
- 质量门 PASS：协议五点（forward_rhi 与 dag_trainer `forward_impl_` 同构、位级权重比对、固定样本、分桶数学、ON 真激活）全实读核实 + 双臂数字逐位复现；3×P2 遗留（md 协议行 `gpu=1295/37` 口径、归因模型 N 适用域标注、）→ 下轮顺手修。

## 3. 用户裁决记录（2026-10-14，不得推翻）

1. **包络红处置 = 先深挖离群再放行**：已派子代理（actor `general-6`，task T4）逐离群元素归因到具体算子层。结论 A=链放大可解释 → 按「实测 worst ×2 一次 + 归因记录」校准全链包络后放行；B=定位到算子异常 → 报告用户不擅修；C=无法定论 → 报告用户。
2. **小目标 p25 降级口径：确认**。
3. **同时间窗 9 处生产 diff 是用户并行工作**（letterbox/dataset class_names/inference_engine/model_manager/src-AI-CMake/train_yolov8/thread_pool + 后续 thread_pool.hpp/cpp、CONTEXT.md、docs 开发手册重组、old/）——**P4 不触碰、不提交、不回滚**。
4. **test_inference AVX512「堆损坏」归因**：父会话复现 = 17/17 内容绿 + 退出阶段 0xC0000005，签名匹配已知问题（2026-10-05 取证：线程池×日志析构竞态）；P4 零触碰 inference。若用户后续报 CRT 堆损坏对话框（非普通 AV），另案 CRT 调试堆归因。
5. **环境**：当前虚拟显示屏——显示驱动报错属正常，记录并等真实显示环境；**但 r2 实测 GL 4.6 正常可用**，GPU 用例 GL/DX12 双臂都应跑。
6. **阶段 B（P6）**：等用户明确指令，不自行开工。

## 4. 施工纪律（硬红线，沿用）

1. autocast=0 位级一致铁律；分支隔离，禁改缺省路径运算顺序。
2. **生产代码 `src/`、`include/` 零改动**（P4 剩余轮次全部是测试侧；发现生产 bug 只回报）。用户并行路径零触碰（§3-3 清单 + `dx12_context.h`/`multi_gpu.h`/`vcpkg.json`/`detect_head_operator.cpp` DFL 注释）。
3. 不 git add/commit（除非用户明确下令；提交时须与用户并行改动拆分）。
4. loss 白名单 24 键不加精度键；RHI 公有接口不动；方案书与 round-2 交接文档不改。
5. 每轮「实现者子代理 → 质量门子代理 →（必要时）修复轮」；用户自定义约束=每步只发一个工具块。
6. 容差：紧容差起步、逐超限归因、**禁止第二次放宽**（ε/包络首轮 ×2 校准一次留归因记录）。
7. `tmp_ckpt_bn*.onnx` 是临时产物不入库；`old/` 归用户。
8. 既有范围外失败按已知口径判读：`test_conv_bn_silu_fusion`/`test_yolov8_e2e` 退出 0xC0000005（线程池×日志析构，内容绿）、`test_gl_command_batch.batch_release_reacquire` 预存红、`test_gpu_c2f.tensor_router_single_authority`（`:1535` 无条件 EXPECT available，显示环境敏感）。

## 5. 上会话遗留产物与找回

| 产物 | 位置 |
|---|---|
| **离群归因结论（已交付 2026-10-14）** | **A=链放大可解释**：diff≥0.5 实测 GL 37/DX12 134 个（4.8e-7/1.7e-6，「≤0.6%」是错口径勿引用）；全 37 层三分量恒等分解 **SELF-DOMINANT=0**，终端差 99%+ = 上游输入差×fp32 增益（首层 BN 4-6× 起、无单层跳变）；ON 终端 100% 半格点、写端串道/双写签名全 0；两后端元素级 Jaccard=0 但样本级重合 99.8%（数值形态非 bug）。**包络校准建议值 = worst 0.9245×2 = 1.85**（等效 k_chain≈0.37；现行 k_dot_eps 低估 ~74×）；归因文案在报告 §4（照抄入测试头注）。门用例仍原样红未放宽；探针用例 `outlier_attrib_gl/dx12` 两后端绿。全表 `build/tests/Release/neural_network/p2_outlier_census_{gl,dx12}.md` |
| G-2 分桶表 | `build/tests/Release/neural_network/p2_gate_buckets_apple_{gl,dx12}.md` |
| 测试 exe | `build/tests/Release/neural_network/`（VS18 生成器 Release；重建 `cmake --build build --config Release --target <名>`） |
| 任务清单 | T1✅ T2✅ T3✅(r1) T4⏳(r2 收尾/离群归因) T5☐(r3 三闸) |

## 6. 执行顺序（P4 计划 §5 第 4-7 步接续）

```
接续1  离群归因结论已到=A（§5）→ 用户确认后落校准：门用例包络改 1.85（实测 worst 0.9245×2）
       + 归因记录文案写入测试头注（仅此一次，禁二次放宽）；r2 的 3×P2 顺手修
接续2  G-3 放行判定（校准后 envelope_ok 转绿 + 用户点头）→ 进 r3
接续3  r3 实现者·真机批次（P4 计划 §3.2/§3.3 层b）：
       新建 test_yolov8_fp16_e2e.cpp（档A SynthDet/zhizhi 快臂进 CTest + 档B apple smoke）
       先 OFF-OFF 复现性地板 → OFF/ON 双臂三闸（ε₁=5e-3 / ε₂=1e-2 / mAP<2% + 无 NaN + PR 不塌）
       + 探针层(b) min_pos_iou 同数据对照 + r1 遗留的 c2f ON GL 臂补跑
       首轮实测 → ε ×2 校准一次 + 归因记录
接续4  r3 质量门复审（三闸/探针/校准记录 + OFF 轨终跑五基线+hex+FNV）
接续5  完工回报（P4 计划 §7 模板）→ 用户裁决是否进 P5
之后   P5 性能 A/B（同 exe 同构建、预期管理写死：A 达不到 1.6s 是正常结论）
       P6 阶段 B ← 等用户指令
```

## 7. 关键坐标速查（2026-10-14 实况，行号可能漂移）

| 用途 | 坐标 |
|---|---|
| TrainConfig 三字段 | `dag_trainer.h:62-65`（autocast / loss_scale_init / loss_scale_growth_interval） |
| precision_scope / GradScaler | `dag_trainer.cpp:273` / `:281-282`；缩放 `:1704/:1784`；解除 `:1802`；opt_step `:1810` |
| 终端下载收口 | `compute_context.h:345/:399/:464`；terminal_dl `dag_trainer.cpp:1541/:1734` |
| BN running 唯一写点 | `batch_norm_operator.cpp:222-223`（两版旧文档均漂移） |
| c2f 4 处 dtype 接线 | `c2f_operator.cpp` cat ~`:802` / sanitize_zero ~`:880` / grad_f ~`:1017` / grad_cv1 ~`:1118`（未提交，P2 遗留） |
| detect_head 联调点 | 头卷积下沉 `:792/:800`、输出 dtype `:826-830`、pick_shader `:844-851` |
| 三探针 | churn `meanJ>0.7` 现 `:817`（RT 臂 :1024-1062）；cand_pool RT :735-929；targeted F10 :2203-2370 |
| G-2 工具 | `test_fp16_lowconf_realdataset.cpp`：forward_rhi :333 / compare_weights :495 / run_p2_gate :578 / envelope 断言 :1068 |
| e2e 载体先例 | `test_dag_trainer.cpp:699-709`（双臂背靠背）；`TrainResult.losses/val_losses/pr_curve` = `dag_trainer.h:165/:186`；pr_curve 填充 `dag_trainer.cpp:1976-1977` |
| 数据集 | `examples/yolov8_demo/res/datasets/`（apple 741 图 COCO / zhizhiworkroom 10 图）；4 参 `data::DetectDataset` 先例 `test_yolov8_gen_gap_probe.cpp:240-243` |
| demo 开关 | `train_yolov8.cpp:89`（autocast=true 默认）/ `:222` 透传 |
| OFF 基线 | hex total `0x41C80FC9` box `0x3F551B71` dfl `0x41300FC2`；FNV `0xf14b8c5450fc0b08`；五基线 27/9/34/6/8 |

## 8. 启动检查单（下一会话第一天）

1. `git status` 快照；确认用户并行 diff 仍在且未被触碰。
2. `git log -1` 记 HEAD（上会话启动时 = `f7476c03`，其后用户可能已提交）。
3. 通读方案书 §0/§9.2/§10 + P4 计划全文 + 本文 §2-§6。
4. 找回离群归因结论（§5）；重建并复跑 `test_fp16_ops` 27 + `test_cqglw_taa_cand_pool_probe` 3 作对照基线。
5. 与用户确认 G-3 是否放行（离群归因结论 A/B/C 决定）。
6. 首日交付 = 接续1-2 的落定（包络校准或等裁决）+ r3 拆解确认，经用户确认后进 r3 写码。

## 9. 回报格式（沿用 P4 计划 §7 + 交接 §8）

- 每轮完工回报：改动文件清单（file:line）/ 测试门逐项（OFF 轨数字原样、ON 轨新增用例数与关键值）/ 真机或纯 CPU / 遗留风险。
- 方案与代码冲突：回报「方案 §x.x 说 Y，实况为 Z（file:line）」，按实况施工。
- 想放宽容差、跳过 OFF 门禁、给 loss 白名单加键、动 RHI 公有接口、commit、碰用户并行路径 = **停下来先问用户**。
- 阶段间交接：照本文格式重写接续提示词。

—— 交接完毕。回滚锚点：方案书 + P4 计划（`2026-10-14-p4-breakdown-fp16.md`）；上轮交接（round-2）管 P0-P3，本文管 P4-r3 起；HEAD 锚点以你启动时 `git log -1` 为准。
