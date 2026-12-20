# T4-doc-errata-实现轮

生成时间：2026-12-19T13:58:23.513Z
> 会话：s-a6dd9fc60f

## 本轮目标
按 T3 质量轮非阻塞项修正手册勘误；按 lead 改派只改 buffer_pool.md / conv2d_operator.md / conv2d_shader.md / gpu_backend.md，train.md 归 T5 独占。

## 变更文件
- docs/开发手册/rhi/buffer_pool.md §7：删去无日志支撑的『64MB 约 158.8 ms/图、256MB 约 131.9、512MB 约 123.1（热窗读数）』，改为有日志的读数——17:45 窗口（描述符缓存跨批保留）64MB 151.957 ms/图（off_desckeep_pool64_batch8.log）/ 256MB 115.794 ms/图（off_desckeep_pool256_batch8.log）；17:42 窗口（描述符缓存旧口径）256MB 129.879、512MB 129.770（off_pool256_batch8.log / off_pool512_batch8.log）；17:52 窗口 256/512MB 交替 A/B（256MB 131.9/137.1 vs 512MB 123.1/126.5）明确标注『当时未落盘、仅命令回显』。依据：grep evidence_t2 无 158.8 命中，最接近落盘为 151.957；T2/T3 QA 亦列为非阻塞。
- docs/开发手册/rhi/buffer_pool.md §7：『设 0（或很小值）保持后端缺省 64MB』→『设 0、负值或非法值时不调用 setter、保持后端缺省 64MB；正的小值会按该 MB 数设为对应小预算（空闲退休按 max(2, 预算/桶大小) 截断），不会回落到 64MB』。依据 train_session.cpp:366-371（mb=atol(env)；仅 mb>0 才 set）、compute_context_vram.cpp:129-133 与 T2/T3 QA 结论。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md:207：『新内核 K 方向累加序与旧内核同为 b->oh->ow 升序』→『K 方向累加序与旧内核一致，但分方向不同：dX 沿 oc->ky->kx 升序（col_dy 行序 OC*K*K，GEMM 沿 K 维）；dW 沿 b->oh->ow 升序（空间 split 后由 reduce 按 split 升序合并）』。依据 conv2d_shader.h:1710-1713 注释、:1768-1773 dX col 行序、:1621-1643 dW 的 ki=b*ohw+oh*OW+ow 索引与 :1654-1658 GEMM K 循环；T3 QA 同结论。
- docs/开发手册/ai/neural_network/gpu/shaders/conv2d_shader.md:77：『K 方向（b/oh/ow）顺序与旧内核一致』→ 同项分方向表述：dX 为 oc->ky->kx 升序（col 行序 OC*K*K，GEMM 沿 K 维），dW 为 b->oh->ow 升序（空间 split 后 reduce 按 split 升序合并）。
- docs/开发手册/ai/neural_network/v3/gpu_backend.md:719：在 T5 GPU 批接线实测段末尾（T5 时期 batch=10 读数之后）加历史注记『（历史口径：以上 batch=10 是 T5 时期测量协议；T2 起 examples/model 与 bench_train_perf 缺省已改 batch=8，当前缺省见 train.md §13.20。）』；不改任何读数，不改 v1 源码（examples/yolov8_demo/train_yolov8.cpp 未动）。

## 关键决策
（无）

## 验证方式与结果
只读证据核对 + 最小文档编辑，无编译/训练：read/grep evidence_t2 的 off_desckeep_pool64_batch8.log:37（151.957）、off_desckeep_pool256_batch8.log:37（115.794）、off_pool256_batch8.log(:37)、off_pool512_batch8.log(:37)；read train_session.cpp:360-372、compute_context_vram.cpp:129-133、conv2d_shader.h:1613-1650/1707-1713/1768-1773、gpu_backend.md:700-730、operator/ shader 手册、T2/T3 检查点与 T3_QA_README §7。编辑工具仅涉 4 个 md。`git diff --check -- <4 docs>` exit=0 且无输出；`git diff --name-only -- <4 docs>` 只列这 4 个 md。git diff 全仓另含 T2/并行既有源/测试/CMake 改动（如测试 test_rhi_dx12.cpp 既有 trailing-whitespace），非本子代理产生；本子代理未改源码/测试/CMake/方案/根 README/CHANGELOG/CONTEXT/检查点/v1；未 commit/stage/revert；未派子代理；未 read_image；只用 zhizhiworkroom 口径、未跑训练。

## 未完成项
- train.md 未由 T4 修改：接到 lead 改派（train.md 归 T5 独占）时我尚未对 train.md 落笔；T2 既有 §13.19 注记/§13.20 原样保留。T4 原列的 train.md 三项——§13.20『16 位 benchmark』口径、『n00 forward 85.4→39.2』（85.4 实为 on_agg_opt1 的 n36 detect_head 85.473，n00 同窗 39.221、T1 ON n00 89.43）、『T1 batch=10 基线 179.528×1.05=188.504』（179.528 为 T2 17:20 开工基线，T1 权威 186.7255→196.062，T2 最终 batch10=121.496）——以及 train.md:1844/:1893 历史 batch=10 注记，全部仍待 T5 处理。
- build/ 下 t2_gpu_probe.exe/.vcxproj/.obj 残留（build 与 build/profile_on 构建产物，非源码、非跟踪）按指令本轮不清理；也未在手册风险/挂账处新增条目（gpu_backend §10 属 GPU 后端残余风险，不适宜记构建产物；建议随收尾清理或记入收尾台账）。
- v1 示例 examples/yolov8_demo/train_yolov8.cpp:79 的 batch_size=10 未改（v1 冻结，按指令不动源码）。

## 遗留风险
- T5 若误认为 T4 已改 train.md §13.20 而跳过核对，三项错误（16 位措辞/85.4 归属/179.528 归属）与历史 batch=10 注记会继续带入交付文档；已据此在本次 checkpoint 明确标注未改。
- buffer_pool.md 新表述交叉引用 train.md §13.20；T5 修改 train.md 时需保持该引用目标有效。
- buffer_pool.md 保留的 17:52 交替 A/B 数字（131.9/137.1 vs 123.1/126.5）已明确『未落盘、仅命令回显』，只能作历史命令口径，不得当证据门。
- build/ 残留探针产物未清理，后续重配/清理前仍在构建目录；不属源码风险。

## 下一步建议
由 T5 接手 train.md：修 §13.20 三项 + :1844/:1893 历史注记，并复核其 §13.19/§13.20 与 buffer_pool.md 的交叉引用；父会话收尾时清理 build 下 t2_gpu_probe 残留并按需补记。T4 不再改 train.md。
