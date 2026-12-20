# T8-c2f-bwd-opt-实现轮

生成时间：2026-12-20T07:09:16.614Z
> 会话：s-3fa33b221d

## 本轮目标
T8 c2f 反向 GPU 减分配与驻留复用（P0）：按方案 §10 T8 四项逐项实施（①grad_f/grad_cv1 驻留复用 ②add 累加 in-place ③拆分/合并融合 ④sanitize 首建同步消除），每项配 env A/B 开关（MYLIB_V3_C2F_BWD_*，仿 conv2d_operator.cpp:42-67 纪律：每调用读 env、只认 "0"）、同窗配对 A/B、C4 对拍、手册开关表同步；不改 NaN 分歧语义、不碰 v1、不提交 git。

## 变更文件
- src/AI/neural_network/operators/c2f_operator.cpp — 新增四开关（MYLIB_V3_C2F_BWD_RESIDENT/ADD_INPLACE/SLICE_FIXED/SANITIZE，缺省开、只认精确 "0"、每调用 getenv）+ 归因探针 MYLIB_C2F_BWD_TRACE（=1 每阶段关批同步、=2 只计 CPU 录制、=3 add_gpu 分段计时，缺省关零行为变化）；split 段改驻留槽获取（bwd_grad_f_slots_/bwd_grad_cv1_slot_，匹配才复用）；两处 add 累加接 in-place（dst==src）；融合拆分 split_grad_cat_fused（1 dispatch 写全部段、seg0 直落 grad_cv1 前半，失败打 note_gpu_fallback 并回退逐段原路径）；merge 按 fused_done 缩为 1 段回填；sanitize 首建改批内清零核 c2f_fill_zero_gpu（不关批不上传，失败回退 T-P2 关批上传）
- include/AI/neural_network/operators/c2f_operator.h — 新增驻留槽成员 bwd_grad_f_slots_/bwd_grad_cv1_slot_ 与 split_grad_cat_fused 声明；安全边界注记（两张量不逃逸 backward_gpu_tensor，返回值仍是 sanitize 新缓冲）
- src/AI/neural_network/operators/elementwise_add_operator.cpp + include/.../elementwise_add_operator.h — 新增 add_gpu(a,b,dst) 重载（dst 可与 a/b 同缓冲=in-place；dst 守卫失败响亮返回 failure，绝不静默改回新分配；返回 share_buffer 不 move dst）；原 add_gpu(a,b) 改为分配后委托同一实现；TRACE=3 分段计时（alloc/shader/bind/disp）
- include/AI/neural_network/gpu/shaders/channel_slice_shader.h — 新增 k_channel_split_fused_glsl/hlsl（u0=src、u1=dst0(grad_cv1, 通道步长2h)、u2..u8=grad_f[1..7]；push {B,C_src,HW,count,total,h,占位×2}；仅 fp32，count≤8）
- include/AI/neural_network/gpu/shaders/fill_zero_shader.h（新增文件）— k_fill_zero_glsl/hlsl：按 32 位字写 0（fp32/fp16 打包同覆盖），供 sanitize 全零加数批内初始化
- docs/开发手册/ai/neural_network/operators/c2f_operator.md — 新增 §5.5：四开关表/缺省/回退语义、位级等价论证、NaN 语义不变（§5.3）、驻留槽安全边界、TRACE 探针
- docs/开发手册/ai/neural_network/v3/train.md — §13.19 开关表追加 5 行（四个 T8 开关 + MYLIB_C2F_BWD_TRACE，含配对 A/B 读数）
- tests/ai/neural_network/v3/bench_train_perf.cpp 未改（沿用 --breakdown --ab-env 奇偶配对）；bench/测试 exe 重建多次（bench_train_perf、16 个测试目标）

## 关键决策
（无）

## 验证方式与结果
【归因（先于实施）】MYLIB_C2F_BWD_TRACE=1/2 + TRACE=3 定位：c2f 反向 CPU 录制 445.2ms/327 dispatch（breakdown B=1 每反向），其中 allocate 段≈0.00ms、add 的 dispatch 段 0.3–1.3ms ⇒ 瓶颈是每 dispatch 的描述符集创建/录制，不是分配本身；trace=1（每阶段同步）606.3ms ⇒ GPU 执行+同步约161ms。证据 %TEMP%\dsh-40Z1XF\t8_c2f_evidence\trace_{sync,nosync,add,add2,ON}.log。【A/B（方案规定方式：--breakdown --ab-env 同进程奇偶配对，n_each=11，其余三开关强制 "0"）】RESIDENT bwd 中位 414.798→403.727（−2.7%）；ADD_INPLACE 748.521→720.084（−3.8%）；SLICE_FIXED 408.852→404.562 且 bwd_dispatches 555→529（−26 = split −18 + merge −8，与设计精确吻合）；SANITIZE 444.472→417.428（首建每进程一次，读数含噪声）。日志 ab_MYLIB_V3_C2F_BWD_*.log。【性能验收（干净窗口）】用户训练（LM Studio model 进程，12:25:55 起占 5046/8151 MiB）结束后测得：Turbo 方案、warmup 丢弃后3次 = 128.486 / 125.401 / 126.994 ms/图 → 中位 126.994（T7 基线124.518；T7 自身三次散布122.782–129.823）。同窗交替 ON/OFF（3+3）：ON 中位130.416 vs OFF 127.861（+2.0%）；更大8次交替窗口因背景噪声σ±25% 无效（ON 154.7 vs OFF 159.1）。综合判定：批协议下四项改动收益在噪声内、方向不一致 ⇒ 无可测下降、亦无可测回退；dispatch_total 5283 vs T7 5405（−122 = −26×5 epochs + 8 fill-zero 首建）。污染期读数（显存97%占用）797–1204 ms/图、Silent 方案 247–319 ms/图 均不作门，已单独标注。【C4 对拍/测试（开关缺省全开=新路径；exe 直跑，沙箱禁写 build/Testing 故未用 ctest）】test_gpu_c2f 28/28、test_gpu_elementwise_add 10/10、test_gpu_channel_slice 10/10、test_gpu_parity_ops ALL PASSED、test_op_parity_operators 93用例 failed=0、test_op_parity_fusion 15用例 failed=0、test_v3_batch_parity 3/3、test_v3_train_gpu 4/4（CSV 路径需可写 CWD，重跑于 %TEMP%\t8_testcwd）、test_v3_train_batch 7/7、test_v3_trainer 18/18、test_train_session 5/5、test_gpu_training_e2e 1/1、test_gpu_backward_tensor 18/18、test_v3_train_cmd_epilogue 2/2、test_yolov8_batch_train 1/1 —— 全 exit=0；唯一红 test_dag_trainer.run_injects_assigner_only_when_explicit（10/11）为并行 CQGLW-TAA assigner 注入红：开关全关同样红且 X/Z/Y loss 逐位相同（26.0384/26.7288/25.986）⇒ 非本轮引入、超出 T8 范围。loss 轨迹三组读数（全开/全关/干净窗口）逐位一致 47.2747/42.3025/41.3352/38.5183/34.4005；与 T1 期 41.335/37.963/35.6792 的分歧早于本轮（T2–T7 内核更替所致，本轮 OFF/ON 同值可证中性）。【范围】git diff --stat 仅 8 个任务内文件（c2f_operator.{h,cpp}、elementwise_add_operator.{h,cpp}、channel_slice_shader.h、c2f_operator.md、train.md + 新增 fill_zero_shader.h）；未碰 v1、loss/BN 语义、数据集、D3 禁区；未读图；未 commit。

## 未完成项
- 性能门「干净 OFF batch8 中位较 T7 124.518 有可测下降」未达成：干净窗口中位 126.994（与 T7 散布122.8–129.8重叠），同窗 ON/OFF 差异 +2.0%（3+3）与 −2.7%（8次噪声窗）方向不一致 ⇒ 四项减分配在批协议下收益 ≤ 测量噪声（±2–3%）
- 环境阻塞记录：12:25:55–14:59:16 用户 LM Studio 训练进程占 5046/8151 MiB 显存，期间 bench 797–1204 ms/图（显存峰值 7883/8151、GPU 100% util 但慢6倍）；已等待其结束后再测，期间读数全部标污染不作门
- 电源方案：测量按 T7 协议 powercfg 切到 Turbo(6fecc5ae)；恢复 Silent(64a64f24) 两次被拒（你没有执行此操作所需的权限），当前留 Turbo —— 与本会话开始时（14:10 检查）一致，但与14:59训练期间的 Silent 不同，需知悉
- ctest 不可用（沙箱拒绝 shell 写 build/Testing/Temporary）：回归改用直跑 exe 并留存日志；质量轮如需 ctest 需提权或换执行方式
- 断言 test_dag_trainer（assigner 注入）为并行会话红，未处理（不属 T8 范围）

## 遗留风险
- 四项开关缺省开的依据是方案规定的 --breakdown --ab-env 配对 A/B（全 ON≤OFF）；但批协议同窗交替读数 +2.0%（噪声内）——质量轮若判「不劣证明不足」，回退方式 = 四个 env 置 "0"（或改极性为缺省关），一行改动
- 融合拆分仅 fp32、count=(n+2)≤8：fp16 或 n>6 自动回退逐段路径（行为同改前），若未来 fp16 训练上线需补 fp16 变体
- 驻留槽长期持有缓冲会减少池空闲供给（可能把部分叶子分配从池复用挤成新建 committed resource）——这是批协议收益被抵消的候选机制，未单独 A/B 拆分
- fill_zero 清零核依赖批内 dirty∩屏障保序（写者登记 dirty、读者命中才插 barrier）；若未来屏障缩窄策略改动需复核该假设
- 证据日志在 %TEMP%\dsh-40Z1XF\t8_c2f_evidence\（trace_*.log、ab_*.log、clean_*.log、turbo_*.log、p2_*.log、16 个测试 .log），临时目录可能被回收，关键读数已抄入本检查点

## 下一步建议
1) 质量轮独立复跑：干净窗口（Turbo、无 GPU 争用）3 次中位 + --ab-env 配对 + 16 项测试；判定缺省极性是否保留 ON。2) 若要达 D1 ≤115：证据指向 c2f 反向 85% dispatch 在叶子链（conv/bn/silu backward，277/327）——转 T9（1×1 dW GEMM、detect_head）与「每 dispatch 描述符集创建成本」的 RHI 层任务（本轮 trace 证明它是主项）。3) 电源方案恢复与 ctest 权限问题需父会话/用户裁定。
