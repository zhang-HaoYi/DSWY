# T4-conv-col-align-实现轮

生成时间：2026-11-22T03:23:15.109Z
> 会话：s-3f5c030cf8

## 本轮目标
把共享 conv2d 算子的算子内并行切分从「行单元（oh 段）」改成「列单元（16 列 tile + 尾部单列）」，使 inline_intraop=true/false 两态输出 memcmp==0 且多次运行稳定；同步决策器 total_units 口径；plan_hash 三条基线逐字不变；开发手册同步。

## 变更文件
- src/AI/neural_network/operators/conv2d_operator.cpp：新增 conv_col_layout()、conv_col_unit_start()；ConvColBlockCtx 增加 ntiles/nvec/units_per_sample 并改 units 语义为列单元（N*units_per_sample）。
- src/AI/neural_network/operators/conv2d_operator.cpp：conv_col_slice 入参从 (n, oh0, oh1) 改为 (n, j0, ncols)，im2col 改为按「行段」遍历列区间（段内除法只在边界，写入值与整段 im2col 逐元素相同、无浮点运算），GEMM 用 B+0/ldb=out_spatial、C 偏移 j0，+bias 同列区间。
- src/AI/neural_network/operators/conv2d_operator.cpp：conv_col_block 改按列单元均分（u0/u1 -> n/us0/us1 -> j0/j1），块可跨样本，右端点 us==units_per_sample 合法。
- src/AI/neural_network/operators/conv2d_operator.cpp：forward() 与 begin_forward_async() 的决策输入改为 total_units = N*(ntiles+tail)，work_units 保持 MAC 数不变；ctx/handle/Conv2dAsyncBlockCtx 增补 ntiles/nvec/units_per_sample 三个字段并全链路透传到 conv_col_block。
- src/AI/neural_network/operators/conv2d_operator.cpp：文件头「切分方式」段重写为新口径 + 病根/修法论证。
- docs/开发手册/ai/neural_network/operators/conv2d_operator.md：§5.7 重写切分方式（列单元公式/三类块形态表/im2col 顺序论证），补「为什么之前关闭 inline_intraop、现在如何修好」，决策器表更新 total_units 口径。
- docs/开发手册/ai/neural_network/core/intraop_scheduler.md：§5.1 算子表 conv2d 的 total_units 从「行单元 N·Hout」改为「列单元 N·(ntiles+tail)」，并加 T4 变更说明（work_units 不变的理由）。

## 关键决策
- N>1 单元映射推导：units = N*units_per_sample（units_per_sample = ntiles+tail）；全局单元 u -> n = u/ups、us = u%ups；列 j0(us) = (us<ntiles) ? us*16 : nvec+(us-ntiles)，右端点 us==ups ⇒ out_spatial。块跨样本时 while 循环逐样本切成多段，块间仍无跨块归约；N==1 时 ups==units，退化为单样本同口径（实测 batch=2 形状 441 列/units=72 与 N==1 的 units=36 两条路径都 memcmp=0）。
- 把「行单元」换成「列单元」的理由：gemm 的列路径按整 16 列（AVX 微核 FMA）与尾部 <16 列（标量余数）分类；旧块首列 j0=oh0*Wout（Wout=40/20/10/5 永非 16 倍数）使同一列在块内与整段 gemm 落到不同路径 ⇒ 1~3 ULP 非确定 ⇒ 2026-11-15 关闭 inline_intraop 的根因。新口径下块内每列的向量/标量归属与整段 gemm 完全一致。
- im2col 改列区间后如何保持运算顺序：不做逐元素反推 oh=j/Wout（会带来每元素除法），而是按「行段」遍历——段 = 同一 oh 内一段连续 ow，长度 len=min(ncols-t, Wout-ow)，段内 im_w=iw0+u*s 连续递增。写入值与整段 im2col 逐元素相同（同一 im_h/im_w 判据、同一 zero-fill），im2col 本身只做拷贝/置零，不含浮点运算；浮点顺序完全由同一份 gemm_with_impl 与同一段 +bias 循环决定。
- 决策器 total_units 同步：total_units 从 N*Hout 改为 N*(ntiles+tail)，因为 blocks=min(grain_blocks,width_budget,hint,total_units) 的封顶量语义变了（640 下 out_spatial=1600 ⇒ 旧 40 个行单元 vs 新 100 个 tile 单元）。work_units 仍为 N*M*Hout*Wout*K：决策器的 unit_cost_ns 是「每单位工作量耗时」，口径一改历史滑窗即失真，故不动。
- 为让 continuation 路径（begin_forward_async/conv2d_async_block_entry）与新口径一致，必须同步改 Conv2dAsyncForward / Conv2dAsyncBlockCtx / conv2d_make_block_ctx / conv2d_async_block_entry 的字段透传——它们复用同一个 conv_col_block，不改就会拿到未初始化的 ntiles/units_per_sample（结构性错误），这属于 T4 三处改动的必要连带，不是越界。

## 验证方式与结果
构建：cmake --build build --config Release --target <定向 target>（单条串行，未用 ALL_BUILD/--clean-first/-D，未传 sandbox_permissions）。构建前确认无其它 msbuild/cl/link/cmake 进程。实测结果（全部 exit=0）：①test_intra_op_parallel 连跑 3 次（含改后重建后再次 3 次）每次 5 用例全过，conv2d 汇总均为「对拍 36 次，最大绝对差=0.000，非逐位一致的档数=0」，6 个形状 × 6 个 hint 档（0/1/2/4/8/16）全零差；parallel_calls=20 peak_blocks=16。②块界实测（临时 env 门控 printf，已删除）：out_spatial=1024 ntiles=64 tail=0 ⇒ blocks=16 时 j=[0,64)...[960,1024) 全部 16 倍数；out_spatial=2304 ntiles=144 tail=0 ⇒ j 步长 144；out_spatial=441 ntiles=27 tail=9 nvec=432 ⇒ tile 区 j=[0,32)…[384,432)（432 后进入尾部），尾部段 j=[432,434) ncols=2、[434,436)、[436,438)、[438,441) ncols=3，即片段落在 [nvec, out_spatial) 内部；N=2 时 units=72，块 8/9 起 n=1（样本内 us 从 0 重算）。③test_gpu_parity_ops：PASS=43 FAIL=0 SKIP=1 N/A=1，回退档行=12 全 memcmp=0（bytes 819200×7、204800×3、512、142800），fp32 最坏 dense@(4,256) max_abs=8.345e-07 ulp@5e-2=92、conv2d@(1,3,160,160) 4.768e-07/52、conv2d@(1,16,160,160) 4.768e-07/40、detect_head 2.98e-07/40 —— 与旧台账逐项一致。④test_gpu_parity_fp16：fp16_native_keys={conv2d,dense} 期望={conv2d,dense} PASS，ALL PASSED hard_failures=0。⑤test_gpu_parity_fallback：ALL PASSED hard_failures=0。⑥test_op_parity_operators：rows=14 cases=87 failed=0（含 conv2d block_count_budget_sweep 9 cases 全 bit_equal=YES）。⑦test_op_parity_fusion：rows=9 cases=15 failed=0。⑧test_interpreter_vs_v1：@96/@160/@640 memcmp_fail=0、[office] TOTAL memcmp_fail=0 elems=1312416。⑨test_executor_parity：[TOTAL] diff=0 elems=952560。⑩plan_hash：test_plan_repro 4 用例全过、[cross-proc] parent=dc1972e3b1876bbb child1/2 同值；bench office 缺省 budget=2 ⇒ plan_hash=5952f002b21f1ab6 bitmap=1d023c569bc19417 nodes=37；MYLIB_V3_BUDGET=4 ⇒ plan_hash=bb0067336ec62d80 bitmap=00d2fec441a14819 nodes=37。⑪回归：test_intraop_scheduler 9/9 通过（T7 22 次对拍全零差）、test_parallel_inference 15/15 通过。⑫方向门：bench --graphs office --tiers intraop（intraop 1 vs 32、10 帧×3 轮、同进程逐轮交替，采样 2026-11-22T11:17:33~11:21:02，CPU 负载 avg 11.8% min 3 max 26）：frame_p50 2202.679 -> 2117.334 ms（ratio 0.961）、p95 0.974、p99 0.974、e2e_p50 0.963、throughput ratio 1.038；decisions=3168 parallel_calls=2014 rejected=1154（rej_not_worth=999 rej_grain=153）peak_blocks=31 peak_inflight_blocks=30 cap=31 oversubscribed=0。

## 未完成项
（无）

## 遗留风险
- 块界变细后单元数变大（如 1600 列 ⇒ 100 个 tile 单元 vs 旧 40 个行单元），决策器的 total_units 封顶更松，理论上可能给出比旧口径更多的块；实测 peak_blocks=31 已触 cap=31（池 32−1），无超订（oversubscribed=0），但小图上块数上限的变化需在质量轮用决策分布复核。
- 尾部余数区的块会比 tile 区小得多（典型 1~2 列），块间负载不均；因 tail<16 且总列数极多，实测对 p50 无可见影响（ratio 0.961），但极端窄图（如 out_spatial 恰为 17）会把 1 个 tile + 1 列拆给不同块，需质量轮留意是否存在「1 列块」派发开销反超。
- im2col 改成按行段遍历后每条 (ci,kh,kw) 行的内层循环从「定长 Wout」变成「变长 len≤Wout」，边界分支位置变化；位级门已证等价，但若将来有人改动该循环需重新走位级门。
- 本次为让 continuation 路径不结构性错误，连带改了 Conv2dAsyncForward/Conv2dAsyncBlockCtx 的字段集合（同一 conv_col_block 复用）。虽属必要连带，但严格说超出了「只改三处」的字面范围，质量轮应确认该连带是否被接受。

## 下一步建议
建议质量轮：①独立复跑 6 项门并复核 13 键台账逐项；②用混合形状矩阵（含 out_spatial<32、tail 很大、N>2）压 blocks 两侧边界与「1 列块」开销；③核对 continuation 路径（inline_intraop 开）在 office@640 的 blocks 分布与 memcmp；④确认 plan_hash 三条与 bitmap 无漂移；⑤审查连带改动范围（Async 字段透传）是否可接受。
