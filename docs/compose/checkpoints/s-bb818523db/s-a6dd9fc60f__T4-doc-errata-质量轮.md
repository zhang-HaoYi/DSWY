# T4-doc-errata-质量轮

生成时间：2026-12-19T14:03:12.976Z
> 会话：s-a6dd9fc60f

## 本轮目标
独立核验 T4 手册勘误与范围

## 变更文件
- 不修改文档/源码；仅可按需新增 build/profile_on/evidence_t4_qa/ 证据

## 关键决策
（无）

## 验证方式与结果
总体判定：PASS（独立只读；HEAD b6a43f20 未变、staged=0；证据 build/profile_on/evidence_t4_qa/T4_QA_README.md）。

【范围/归属 PASS】以 evidence_t3_qa/diff_docs_4.txt 还原 T3 结束态后与当前逐文件 diff（t4_only_*.md）：T4 独占增量仅 4 份文档各 1 行——buffer_pool.md:134（§7 第3条 bullet）、conv2d_operator.md:207（K 序句）、conv2d_shader.md:77（数值口径句）、gpu_backend.md:720（历史注记）；T2 既有内容（GEMM 表、85 ms/epoch 等）不计 T4。4 docs mtime 21:57:53–57；T5 自 21:59:54 起才写 train_plan/trainer/artifacts/train_v3/tests，晚于 T4 结束（检查点 21:58:23），不计 T4。README 16:23、CHANGELOG 20:24、CONTEXT 15:11、train.md 18:39、v1 示例 2026-10-18（git status 无）；T4 窗口内无源码/测试/CMake/方案/检查点改动。git diff --check -- <4 docs> exit=0 无输出；新增引用无 markdown 死链，引用的日志/§13.20 均存在。方案文件 21:57:37 mtime（§9 内容）仅比 4 docs 早 16s、未跟踪，疑 lead 写入，归属不明，无证据指 T4，未计违规。build 下 t2_gpu_probe 残留仍在，按指令不判错。本 QA 仅新增 build/profile_on/evidence_t4_qa/（T4_QA_README.md、t4_only_*.md、t3_state/、log_medians.txt），未改原证据/文档/源码/测试。

【buffer_pool PASS】evidence_t2 四个日志第 37 行 [bench-summary] median_ms_per_img 精确命中：off_desckeep_pool64_batch8.log=151.957、off_desckeep_pool256_batch8.log=115.794（17:45 描述符保留窗口）；off_pool256_batch8.log=129.879、off_pool512_batch8.log=129.770（17:42 旧口径窗口）；与 train.md §13.20 17:42/17:45 行一致。17:52 的 131.9/137.1 vs 123.1/126.5：evidence_t2/evidence_t2_qa/build evidence 日志均无 median 命中（近似命中是 18:25 的 131.271、18:38 的 123.582、epoch 126.526，非该窗）；与 train.md §13.20 17:52「未落盘（命令回显）」一致；该组数字在 T3 结束态已存在、非 T4 新引入且已明确标注。158.8 已从开发手册消除（grep 无命中）。0/负/非法→不调用 setter：train_session.cpp:366-371 仅 mb>0 才 set；compute_context_vram.cpp:129-137 仅 DX12+已接池转发、否则 false；正小值直接赋 m_bucket_vram_budget（dx12_staging_buffer.h:653），空闲退休 max(2,budget/key)（:791），缺省 64MB（:889）→ 与文档及 T2/T3 QA 一致。

【conv2d PASS】dX：conv2d_shader.h:1768-1772 row=oc*K*K+ky*K+kx（oc→ky→kx），:1707-1713 注释 K=oc,ky,kx 升序；col_rows=OC*K*K（:1738）、GEMM kdim=OC*K*K（conv2d_operator.cpp:1747-1754）；旧 dX 核 :424-438/:465-475 同序。dW：:1621-1643 ki=b*ohw+oh*OW+ow（b→oh→ow），旧 dW 核 :532-543 同序；reduce :1697-1701 按 split 升序求和、partial [split][OC][KK]（:1671）、splits>1 才 reduce（operator:1910）。开关/门槛：operator :64-67（缺省开、仅 "0" 关）、:1651-1653（fp32+DX12）、:1657（IC>=32）、:1658-1659（OC*KK>=1024），与两页一致。两页均显式分方向枚举，并单说 split-K/分块改变浮点结合序，不会被误读为「K 序完全同旧核」；可选措辞收紧（非阻塞）。

【gpu_backend PASS】仅插入一行历史注记，未改任何读数、未改 v1 源码（train_yolov8.cpp 未动）。app_config.h:98 batch_size=8；bench_train_perf.cpp:88 batch=8、文件头 :8/:26 协议 batch 8；引用的 train.md §13.20 实际存在（:2028 标题、:2066 默认 n=8；§13.19 :1982 T5 历史口径注记）。T5 尚未改 train.md（mtime 18:39），引用锚点需 T5 保留（非阻塞风险）。

【非阻塞】①17:52 无落盘读数虽已标注，仍是手册唯一无日志支撑数值，若需全可回溯可删/保留定性；②17:45「描述符缓存跨批保留」口径来自 T2 表与日志名，日志正文未打印该开关（数字可复核）；③train_session.cpp:364 源码注释仍写「=0 或很小值（保持后端缺省）」与改正后手册不符（源码不在 T4 范围，建议后续清理）；④K 序句可改为「各方向与其旧内核一致」；⑤buffer_pool/gpu_backend 均引用 train.md §13.20，T5 勿改断；⑥方案文件 21:57:37 修改归属不明（疑 lead）。T5 范围的 train.md 四项（16 位措辞、85.4 归属、179.528 归属、:1844/:1893 历史 batch=10）按指令不计 T4。

## 未完成项
- 无 T4 阻塞项；T5 的 train.md 四项勘误（§13.20 16 位措辞、n00 85.4 归属、T1 batch=10 179.528 归属、train.md:1844/:1893 历史 batch=10）按指令不在 T4 范围、尚未完成

## 遗留风险
- T5 若重排/改名 train.md §13.20，buffer_pool.md 与 gpu_backend.md 的两处 §13.20 引用会失效；需 T5 保留锚点
- 17:52 的 131.9/137.1 vs 123.1/126.5 无可落盘日志（仅命令回显），手册保留但已标注；不得作为证据门
- conv2d 两页「K 方向累加序与旧内核一致，但分方向不同」依赖紧随其后的分方向枚举，若后续编辑删掉枚举会产生误读
- 方案文件在 T4 文档前 16s 被改，未跟踪、无法版本证明写入者（疑 lead）
- train_session.cpp:364 源码注释仍为旧语义（=0 或很小值保持缺省），与手册不一致（非 T4 范围）

## 下一步建议
T4 可关闭；请 lead 将 non-blocking 项告知 T5：保留 train.md §13.20 锚点并处理其 4 项；收尾时按需决定是否删除 17:52 无落盘数字或同步 train_session.cpp:364 注释。
