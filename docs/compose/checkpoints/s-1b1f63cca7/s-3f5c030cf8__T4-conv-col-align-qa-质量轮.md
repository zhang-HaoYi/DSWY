# T4-conv-col-align-qa-质量轮

生成时间：2026-11-22T04:11:28.101Z（正文由父会话于 2026-11-22T05:1x 按质量轮返回的完整结论补录，原文件仅含骨架）
> 会话：s-3f5c030cf8

## 本轮目标
只读验收 T4「conv2d 算子内并行改列单元（16 列 tile + 尾部单列）」：独立复核改动面/偏差、块映射与 im2col 等价性、位级门与 plan_hash 台账、回归与文档一致性。

## 变更文件
（无——只读轮，未改任何被跟踪文件；只新增 build/ 产物与 %TEMP% 日志）

## 关键决策

### A. 改动面与偏差裁定
- **A1 本轮真实改动全集：与自述一致**。基线 67 个快照文件逐个 SHA256 复算 ⇒ 66 SAME / 1 CHANGED，唯一变更是 `src/AI/neural_network/operators/conv2d_operator.cpp`；porcelain 相对基线新增项只有两份手册与 `old/t4_*.log`；`tests/` 零内容改动（`git hash-object test_intra_op_parallel.cpp` == `git rev-parse HEAD:tests/...`，mtime 变但内容一致）。禁区核空：`runtime/**` 空 diff；`cmake/`、顶层 CMakeLists、`v3/run/*` 的 diff 均已在基线 porcelain 中存在（哈希 SAME），非本轮引入；`infer_rev.h` mtime 2026-11-02；`profile_switch.h` 哈希 = 基线（`BACC50E5…`，`MYLIB_V3_PROFILE 0` 未被打开）。
- **A2 逐 hunk 判定：与方案「T4 实施依据」三处改动点一致，无越界**。6 个 hunk：①文件头切分口径重写；②Ctx 字段（`units` 语义改列单元 + 新增 `ntiles/nvec/units_per_sample`）；③`conv_col_slice(c,n,oh0,oh1)`→`(c,n,j0,ncols)` + im2col 改行段遍历 + gemm C 偏移 `j0`；④⑤`forward()` 的 `total_units`/`ctx` 填充；⑥文件尾 continuation 链路。删除行全落在 `conv_col_slice`/`conv_col_block`/决策器三处 + 尾注释。
- **A3 连带改动裁定：必要但可更小（建议接受，记入偏差台账）**。必要性成立：`conv_col_block` 是唯一块体实现，`forward()` 与 `conv2d_async_block_entry` 都调它；若不透传字段，`ups==0` 会命中 `if (ups <= 0) return;` ⇒ 整段不写输出、静默全零，属结构性错误。可更小：`ntiles/nvec/units_per_sample` 全部可由 `c.out_spatial` 现算（`conv_col_layout` 就两除一模），最小改法 = 删 3 字段、块体内调一次 layout ⇒ 4 处透传改动点归零。
- **A3b 调试残留：已清净**。全仓 `T4COLBLK|T4_COLBLK|MYLIB_T4` 0 命中；`conv2d_operator.cpp` 内 `getenv`/`printf`/`std::cout` 计数 0。临时探针日志 `old/t4_colblk_dbg.log` 仍 untracked（旧日志目录惯例，不构成源码污染）。

### B. 正确性
- **B4 单元映射与块界：正确（用 Python 独立复算代码逻辑）**。`S=1600`（office@640 首层 40×40）：`tail=0 nvec=1600 ntiles=100 ups=100 units=100`；blocks=16 时块界 `[0,96)…[1488,1600)` 全 16 倍数。`S=441`（21×21，tail≠0）：`tail=9 nvec=432 ntiles=27 ups=36`；tile 区块界 `[0,32)…[384,432)`，尾部段 `[432,434)nc=2 / [434,436) / [436,438) / [438,441)nc=3` 全落 `[nvec,S)` 内部。穷举 `S∈{1,2,5,7,15,16,17,31,32,33,441,400,432,448,1024,1600,2304,2500,4096,289,676} × N∈{1,2,3,5} × B∈{1,2,3,4,5,7,8,13,16,31,32,64,units,units+7,128}` ⇒ **violations=0**（覆盖无重叠无空洞、`j0` 恒 16 倍数或 ≥`nvec`、向量前缀恒 16 倍数、无 `ncols<=0`、无样本越界）。边界三例：`S=16⇒ntiles=1 ups=1`、`S=17⇒ntiles=1 tail=1`、`S=5⇒ntiles=0 tail=5` 全对；`blocks>units` 时空块被跳过。块跨样本实测：`S=441,N=2,B=7` 的 `b3` = `u=[30,41)` ⇒ `n0:j[435,441)nc=6` + `n1:j[0,80)nc=80`，逐段换样本 ✓。
- **B5 im2col 等价性：等价且零浮点**。按段遍历：`oh=j/Wout`、`ow=j%Wout`、`len=min(ncols-t, Wout-ow)`，段内 `im_w` 连续递增，与整段 im2col 的 `im_w=ow*s+kw-p` 同式；`im_h` 越界走 memset 与整段同语义。全程只有拷贝/置零，**无浮点运算**。易错点核对：`sample_in = c.in + n*C*H*W` 与 `col = c.col + n*col_size + j0` 的 `n` 都是**块内当前样本**（`n = u / ups` 在 while 内每次重算），不是块起始样本 ✓。
- **B6 gemm 调用口径：三处全对**。`core::gemm(c.M, ncols, c.K, c.wmat, c.K, col, c.out_spatial, out_slice, c.out_spatial)`：行步长 `ldb = ldc = out_spatial`（**不是 ncols**）；`out_slice = sample_out + j0`；`+bias` 只扫 `t < ncols`。`gemm` 的 `assert(ldb >= N && ldc >= N)` 对 `ncols ≤ out_spatial` 恒成立。列分类一致性另证：`j0` 为 16 倍数 ⇒ `b_aligned/c_aligned` 随 k 取值与整段同函数同值；`loadu/load_ps`、`storeu/store_ps` 数值等价 ⇒ 位级同解。
- **B7 决策器口径：正确，但自述第 1 条方向说反了一半**。`wd.total_units = units = N*(ntiles+tail)`，`wd.work_units = N*M*Hout*Wout*K`（MAC 数，未被顺带改），两处 async 入口同源。`blocks = min(grain_blocks, unit_cap, width_budget, hint)`（`intraop_scheduler.cpp:762-770`）。实测量化：`Hout,Wout∈{4,5,7,8,10,12,13,20,40,64,80,160}` 144 组合里 **83 例更松 / 49 例更紧**（如 8×8：旧 cap 8 → 新 cap 4；5×5：旧 5 → 新 10）。因 `width_budget ≤ 31` 且小图早被 grain/收益闸拒绝，无实际危害；obs `peak_blocks=31 = cap`、`oversubscribed=0`。**定性：并非单向放松，方向依形状而变**。

### C. 实测复现（质量轮自己跑，不引实现者日志）
- **C8 位级门 + 稳定性：通过**。构建前 `Get-Process msbuild,cl,link,cmake` 为空；定向重建。三次均 `conv2d 汇总：对拍 36 次，最大绝对差=0.000，非逐位一致的档数=0`、`[ PASSED ] 5`、exit=0；6 形状逐条 `max_abs=0.000`；`parallel_calls=20 fallback_calls=0 peak_blocks=16`。去 PID 后三份日志 SHA256 完全相同。
- **C9 plan_hash 三条：逐字重现**。`test_plan_repro: dc1972e3b1876bbb`（exit 0，PASSED 4）；office budget=4 ⇒ `bb0067336ec62d80` / `00d2fec441a14819` / nodes=37；缺省 budget=2 ⇒ `5952f002b21f1ab6` / `1d023c569bc19417`。重链时序正确（库 11:29:22 之后重链 bench）。
- **C10 13 键/回退/对拍：与旧值逐项一致**。`PASS=43 FAIL=0 SKIP=1 N/A=1 回退档行=12`；回退 bytes 819200×7 / 204800×3 / 512 / 142800，12/12 `memcmp=0`；fp32 worst `8.345e-07 (dense@(4,256)) ulp@5e-2=92`、conv2d `4.768e-07/52` 与 `/40`、detect_head `2.98e-07/40`；13 行 fp32 dx12 与基线日志逐行 diff 为空。fp16 `{conv2d,dense}`、`PINNED_OK`、`hard_failures=0`。`rows=14 cases=87 failed=0` / `rows=9 cases=15 failed=0`；interpreter @96/@160/@640 `memcmp_fail=0`、office TOTAL `0 / 1312416`；executor_parity `[TOTAL] diff=0`。额外旁证（非交付门）：`T9_MEASURE_INLINE_INTRAOP=1` ⇒ `inline_intraop=false/true` 双档 `bit_equal=YES diff=0 elems=75600`。
- **C11 回归：通过**。`test_intraop_scheduler [ PASSED ] 9`、`test_parallel_inference [ PASSED ] 15`（含 t10/t11/t12 continuation：`memcmp_fail=0 elems=204800/1572864`）。
- **C12 文档一致性：主体相符，2 处需修**。相符：§5.7 的 tail/nvec/ntiles/units 与 `j0(u)` 公式、三类块形态表、total_units 新口径、work_units 不变理由，逐条与代码一致；§5.1 列单元口径落实点一致。不一致：`include/AI/neural_network/core/intraop_scheduler.h:98` 仍写「conv2d=行单元 N*Hout」（漏改）；`conv2d_operator.md:348` 称「决策器与块体共用同一份（两处各算一次）」，实际块体不重算、靠 3 字段透传。
- **D C13 方向门口径：达标但窗口质量证据缺失**。日志形态正确（`[BENCH-INTRAOP] … intraop_base=1 intraop_wide=32 … note="同进程逐轮交替测两档；仅比值可比，禁止跨窗口比较"`，三轮严格交替，`[BENCH-INTRAOP-MED]` 取中位数、`[BENCH-INTRAOP-RATIO]` 出比值）。复算 `2117.334/2202.679 = 0.96125` 与 `ratio=0.961` 吻合，满足 C11。但检查点自述的「CPU 负载 avg 11.8% min 3 max 26」在全部 `old/t4_*.log` 与 bench 源码中**零痕迹** ⇒ 窗口质量不可复核，不得作为证据引用；且 frames=10×3 轮的 p50 对 ±1% 噪声敏感（0.961 与 1.0 尚不可区分），只能算方向性提示。

## 验证方式与结果
13 项门全部通过，逐项见上 C8–C13 与 B4–B7。核心数字：位级门三次连跑逐字相同（36 次对拍 max_abs=0.000 / 非逐位一致档数=0）；plan_hash 三条逐字重现；13 键 PASS=43 FAIL=0、回退 12/12 memcmp=0；块界穷举 violations=0。

## 未完成项
- 无（质量轮自身职责范围内无未完成项）。质量轮提出的修复事项已移交修复轮，不属本轮的未完成项。

## 遗留风险
- **tail≠0 尾部单元路径在常驻用例中零覆盖**（6 个形状 out_spatial 全为 16 倍数）⇒ T4 新写的尾部路径只被一次性临时探针验证过，探针已删。这是当时唯一的真实风险面，已列为必修。
- 检查点把 `[TOTAL] elems=952560` 写成定值，实测三跑为 979776 / 952560 / 979776；`elems` 本身非确定，交付门只认 `diff=0`。
- 方向门 0.961 与 1.0 在 ±1% 噪声下不可区分，不应作为性能结论引用。

## 下一步建议
补 tail≠0 正式位级门（441 / 25 / 81 等并强制并行）；修正 `intraop_scheduler.h:98` 注释口径；改 `conv2d_operator.md:348` 表述；考虑按「块体内现算 layout」收敛 continuation 的 3 字段透传（行为不变）；把 `elems` 与窗口质量改为可复核打印。

## 问题分级（原文照录）

| 级别 | 问题 | 证据 | 建议 |
|---|---|---|---|
| **中** | `out_spatial % 16 != 0` 的正式位级对拍缺失：6 形状 out_spatial = 1024/1024/2304/16/576/2304 全为 16 倍数 ⇒ tail 区路径无非临时探针覆盖 | 6 算例逐一 `%16==0`；441 块界只在已删临时探针日志里 | 补 26×26 k6 p0（21×21=441，tail=9）与 5×5 形状并强制并行 |
| **中** | `intraop_scheduler.h:98` 注释仍写「conv2d=行单元 N*Hout」，与代码及两本手册三处冲突 | 该行原文；哈希 SAME 基线 ⇒ 漏改 | 改为「列单元 N·(ntiles+tail)」 |
| 轻 | `executor.h:90-95` 仍称「未按 16 列对齐 ⇒ 1~3 ULP」，`inline_intraop` 缺省仍 `false` | 该段原文；本轮未动 | T4 已修好对齐；是否翻缺省需另立裁定，勿偷改 |
| 轻 | 检查点把 `[TOTAL] elems=952560` 写成定值 | 三跑 979776 / 952560 / 979776，diff 恒 0 | 交付门只认 `diff=0`；`elems` 标注非确定 |
| 轻 | 检查点窗口质量数字（11.8%/3/26）无日志出处 | 全 `t4_*.log` 零命中 | 补打印或删除该句 |
| 轻 | `conv2d_operator.md:348` 表述易误读为「块体自己重算 layout」 | 实际 `conv_col_layout` 只在 forward/async 入口调用 | 改为「经 3 字段透传」 |
| 注 | `ctx.units = static_cast<int>(units)` 无溢出断言 | 需 `N·ups > 2^31`，不可达 | 可选 assert |

**连带改动（Continuation 链路字段同步）最终裁定：必要但可更小。** 不改会静默全零输出（`ups<=0` 早退），故必须保持语义一致；但把 `ntiles/nvec/units_per_sample` 改为在 `conv_col_block` 内由 `c.out_spatial` 现算，即可把 4 个改动点收缩为 0，行为完全不变。建议本轮接受现状（偏差登记为「必要连带」），下一轮顺手收敛。

**只读性自证**：全程未改任何被跟踪文件；porcelain 109 行 = 基线 109 行，HEAD `82e522c1…` 未变；只新增 build/ 产物与 %TEMP% 日志。
