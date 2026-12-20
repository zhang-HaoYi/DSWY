# T1-baseline-profile-修复审查轮

生成时间：2026-12-19T09:15:34.153Z
> 会话：s-bb818523db

## 本轮目标
T1 修复审查轮：只读独立核验 T1 修复轮对质量轮 4 项 FAIL 的闭环情况与父会话更新后的 6 条 T1 质量门；复算暖态 stages/Top/残差/backward 节点/grad_bytes/字节口径/OFF 复测；审查窄例外 diff 与取证纪律；给逐条 PASS/FAIL 与总体结论。

## 变更文件
- 未修改任何生产源码、测试、证据或方案；仅新增本检查点。
- 审查过程中曾在 build/profile_on/evidence_repair/ 临时生成 _review_current_train_session.diff 用于与已保存修复 diff 比对，核对后已删除，无残留（build/ 为 git 忽略目录）。

## 关键决策
- 总体 PASS：T1 质量门 6/6 PASS；原质量轮 4 问 ①②③ 闭环、④ 基本闭环（非阻塞备注）。
- 窄例外判定：train_session.cpp +38/-3 仅调试层插桩；局部新宏 V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS 在允许文件内、OFF 空展开，判在窄例外目的内（字面上超出四个既有宏，记录为备注）。
- backward 节点/字节口径复算与实现者一致；stage 五项中位相加 3493.3254 与所写合计 3492.7819 的 0.5435 ms 差异为统计口径混用，非数据错误。

## 验证方式与结果
一、源码边界（窄例外）
1) 当前 git diff：train_session.cpp +38/-3（41 行），与 evidence_repair/train_session_repair.diff 逐字 MATCH；git diff --check 干净；HEAD b6a43f2（2026-12-19 15:13:45）未 commit。
2) 全仓 git status 128 行；修复轮 git_status_start/end Compare-Object=0，当前与 start=0；当前 vs T1 原 build/profile_on/evidence/git_status_final.txt（16:50）仅新增 train_session.cpp 与清理旧 scratch t1_git_status_final.txt，其余并行改动未变。16:55–17:10 mtime 扫描：源码仅 train_session.cpp 17:00:06；方案 16:58:27（父会话窄例外/台账）；.chg_part_tmp.md 17:07:07 为并行会话既有 scratch。
3) NODE_DECL/GRAD_BYTES_DECL 在 L1970–1971（GPU 反向块前）；NODE_END 正常路径 L2278；region 1970–2278 内 return 15 条（L2048,2076,2098,2102,2128,2141,2149,2171,2180,2190,2203,2213,2233,2243,2269），逐条前 4 行内有 NODE_END、缺 0；4 个 continue 均在内层循环，break 在 L2040 内层，无 skip 末尾的外层跳转；L2086 的 if(!gpu_bwd_done) 块在 L2276 关闭，故 L2241 检查在块内，GPU 成功路径不误触发。
4) GPU 成功路径 L2024 在 accumulate 前按 gouts 的 GpuTensor::size_bytes() 计字节；GPU 路径 gin 为空，L2277 对 gin 累加不重复；CPU/回退保留原 gin 口径。新宏 V3TPROF_GRAD_BYTES_ADD_GPU_TENSORS 定义在 train_session.cpp L58–68（不在 train_profile.h），ON 遍历 gouts，OFF 展开 ((void)0)；实参无副作用。train_profile.h 未改（OFF 宏 L165–171 空展开）。未改数值/控制流/BN/loss 语义。
5) 构建：build/profile_on CMakeCache MYLIB_DEBUG_LAYER=ON，probe train_session.obj 17:00:44、exe 17:00:54；build CMakeCache OFF，库 train_session.obj 17:03:57、bench exe 17:04:13；运行日志均晚于 exe 且 exit=0。未重编译/重跑（避免改 build 产物），以 obj/exe mtime+日志为证；无原始 build 日志。

二、ON 暖态
warmup（丢弃）+run1–3，17:01:07–17:01:48，exit=0，MYLIB_V3_PROFILE=1，n=8，nan=0，nodes=148；T1 首跑 4.79s/18.05% 未用于归因。
epoch1 1477.37/1503.59/1463.79 ms → 中位 1477.37；2 epoch wall 3670.26/3718.70/3684.20 → 中位 3684.20；残差 186.4611/218.2439/191.4181 → 中位 191.4181（逐次 5.08/5.87/5.20%，中位 5.20%）。
stage 逐次中位（data/fwd/loss/bwd/step）=76.6238/1176.3194/187.2225/2035.2606/17.8991；逐次 total 3483.7989/3500.4561/3492.7819 → 中位 3492.7819。【复算差异】五项中位相加=3493.3254（+0.5435 ms），因合计是总时长中位（run3）而逐项中位取自不同运行；残差 191.4181 与逐次残差中位一致。
窗口/电源/驱动已记录：Turbo GUID 6fecc5ae-f350-48a5-b669-b472cb895ccf，RTX 5060 Laptop GPU，驱动 32.0.16.2140（当前 WMI 仍一致），Ryzen 9 9955HX，Win10.0.26300，MSVC 19.51.36248.0。

三、backward 节点/热点
每 run 148 行=2×(37 fwd+37 bwd)；bwd 74 行 grad 全非零（每 epoch 37/37），epoch1 bwd 总量 602,931,200B，2 epoch 1,205,862,400B，min 1,638,400 max 52,428,800。
epoch1 bwd 和 872.9194/887.4377/865.8602 → 中位 872.9194；fwd 388.2234/396.2723/368.6652 → 中位 388.2234。
Top fwd 5：n36 91.6309（detect_head）、n00 89.4331（conv2d）、n06 46.1706（c2f）、n10 38.9900、n14 21.8453。Top bwd 5：n36 236.9603（22,937,600）、n06 86.6022（26,214,400）、n10 80.3478（13,107,200）、n14 64.5698（6,553,600）、n25 53.3571（39,321,600）。
op bwd 中位：c2f 440.7226、detect_head 236.9603、conv2d 136.8893、sppf 26.3648、silu 15.1624、BN 8.8001、concat 6.7689、upsample 0.9864；op fwd：c2f 161.4230、conv2d 103.4657、detect_head 91.6309、BN 14.0113、sppf 4.4102、concat 3.9102、silu 2.6683、upsample 1.3051。与脚本/原始 CSV 复算一致。
布局核对：n36=(80×80×64+40×40×128+20×20×256)×8×4=22,937,600B；n03=16×320×320×8×4=52,428,800B；n00=3×640×640×8×4=39,321,600B（CSV 一致）。
修复前 T1 原证据：148 行、bwd 74 行总和 0.0767 ms、grad 全 0（已核）。

四、字节口径/固定计数
det/D2H=8400 锚点×(1+4×16)=546,000 floats/样本 ×8=4,368,000 floats=17,472,000B；dPred 同；29,578,508=17,472,000+12,064,908+41,600；12,064,908=3,016,227×4（OFF 60,324,540/5、ON 24,129,816/2）；41,600=BN running_mean/var 2×5,200 floats×4（按 preset 计 BN 通道：主体 4432+detect 768=5200，与源码 collect_pending_param_grads 入列一致）。
每批 74 submits/18 readbacks/1 resync（12,064,908B）/1 lazy=det/29,578,508B down/147,278,616B up（ON 含首轮）/gpu_grad_add=6/param_flush=37；18 readbacks=17 个含 BN pending 的前向节点（7 BN+8 c2f+1 sppf+1 detect_head）+1 次反向末尾梯度读回，与 41,600+12,064,908=12,106,508 自洽。readout 与日志/CSV/gpu csv 全部一致；OFF 折算 370/5=74、90/5=18 等一致。

五、OFF 复测
batch8 epoch1–4 ms_per_img 190.959/182.367/177.360/182.014 → 中位 182.1905；batch10 181.647/191.304/188.653/184.799 → 中位 186.7255。计数均与 T1 一致：dispatch 4655、cmd 370、readbacks 90、resync 5/60,324,540、up 515,878,356、down 147,892,540、lazy 5、gpu_grad_add 6、param_flush 37、batch_rejected 0、fwd 37、bwd 32+5、fwd/bwd_batch_cpu 0。较 T1 原 184.199/190.637 低 1.09%/2.05%；无 OFF 回归；batch10 186.726 ≤ 184.199×1.05=193.409（T5 连续性）。

六、T1 质量门（更新后 6 条）
1 基线与 profile/路径：PASS（OFF 修复前后日志、ON 4 次日志+各 run 三件套+gpu csv 均在；检查点列路径）。
2 暖态：PASS（预热 1+同窗 3 次，逐次/中位，首跑冷启不用；stages/Top/残差全按 run1–3 重算）。
3 stages/Top/计数/残差：PASS（stages 五行、Top10 fwd/bwd、backward 可读、计数、2 epoch wall 3684.20 vs stage 3492.78、残差 191.42/5.20%，未打点项列明；stages 无 epoch 维已说明，epoch1 残差仅估计）。
4 字节口径：PASS（17,472,000B、4,368,000 floats、12,106,508≈12,064,908+41,600、dPred；源码/布局/算术复核一致）。
5 T2 优先级：PASS（8 项，文件/函数/证据/收益/风险回退齐全；按暖态 backward c2f/detect/conv → forward → 会话层 → CPU/loss → 默认 n=8 必做）。
6 窄例外/证据：PASS（仅 train_session.cpp 调试层插桩 +38/-3，OFF 空展开；探针 stdout MYLIB_V3_PROFILE=1；commands.txt/readout+git_status_start 有；备注见问题）。
总体：PASS。

七、原始质量轮 4 问
① 稳态：闭环（warmup+3 次，epoch1 1.477/1.504/1.464s，残差 5.08–5.87%，旧 4.79s/18.05% 不用）。
② backward 归因：闭环（宏前移+grad_bytes，37/37 非零，节点可读，对照原 0.0767 ms/全 0）。
③ 字节口径：闭环（det/D2H 17,472,000B、dPred 4,368,000 floats/17,472,000B、download 拆分）。
④ 次要项：基本闭环/带非阻塞备注（commands.txt/readout 与 git_status_start 已补；但 git_status_start 在源码修改后、开工前状态需借 T1 原 git_status_final 佐证；OFF 日志本身仍不回显 argv）。

八、非阻塞问题
- 数值表述：stage 五项中位和 3493.3254 ≠ 所写合计 3492.7819（+0.5435 ms，混用逐项中位与总时长中位）；gap “122.9（run1 66.46+62.63）” 实为逐项中位 66.4644+56.4153，run1 两段和为 129.09；loss “占 wall 5.1%” 是 2 epoch 占比 187.2225/3684.20，按 epoch1 墙钟约 6.3%；Top10 百分比分母用总时长中位（fwd 87.2%/bwd 81.2%），按逐节点中位和为 89.4%/81.6%。
- verification.txt 的 “git diff --name-only” 只列 train_session.cpp，未注明过滤；全仓 git diff --name-only 实为 110 个并行改动+该文件。
- 无原始 build 日志（仅命令清单+exit 声明+obj/exe mtime）；未重编/重跑。
- 新局部宏超出窄例外字面四个宏，但同文件、调试层、OFF 空展开；判定在窄例外目的内。
- 方案 mtime 16:58:27（父会话更新），修复证据窗 17:01–17:04；未见修复轮改方案。
- 纪律：只用 zhizhiworkroom；证据无图片、无读图痕迹（工具日志不可直接核验）；未 commit；并行改动未动；.chg_part_tmp.md 17:07 为并行 scratch。

## 未完成项
- T1 修复轮运行未触发 CPU/回退 grad_bytes 与 15 条提前 return 的 NODE_END 路径（bwd_cpu=0），仅代码核对。
- stages.csv 无 epoch 维；epoch1 残差仅估计，残差内未打点项未逐项 A/B。
- backward 节点 wall 仍混合 GPU 反向+accumulate+节点 close，未拆纯内核 vs 提交；T2 需 A/B。
- 本轮未跑 CTest（T1 范围仅取证/插桩）；T2/T3 需跑 v3 训练回归。
- T2 优化、默认 n=8 落地、手册同步、最终质量轮未做；未 commit/未收尾。
- 若干数值表述/取证文件措辞可在 T2/T3 文档中顺手修正（非阻塞）。

## 遗留风险
- ON 开态含插桩开销，只能归因，不能当 OFF 性能门。
- backward 节点 span 含 GPU 反向+accumulate+节点 close，c2f/detect/conv 的纯内核收益需 T2 A/B 拆分，勿直接按 ON 比例外推 OFF。
- 并行会话工作树改动大（110 个跟踪文件）；T2 开工须按基线核对共享文件，避免覆盖。
- CPU/回退 grad_bytes 与异常/提前 return 的 NODE_END 未运行时触发；如 T2 触发 CPU 回退需复核。
- 跨节点命令批合批有历史回归风险（T5 注释前向慢约 2 倍），T2 会话层优化须小步 A/B。
- 数值表述瑕疵若进入 T2/T3 手册或最终报告可能造成误读；建议顺手修正。

## 下一步建议
T1 修复审查通过，可派 T2。T2 按暖态清单串行开工：1) backward c2f，2) backward detect_head，3) backward conv2d，4) forward c2f/conv2d/detect_head，5) 会话层固定开销（逐项量化、禁止跨节点整段合批），6) CPU loss/data/step，7) 默认 n=8 必做（examples/model/app_config.h、bench_train_perf 默认、手册），8) 小项；每项同窗 A/B+C4 对拍+env 回退。开工前按 T1 基线复核共享文件。建议 T2/T3 文档顺手修正 stage 中位合计/gap/loss 表述与 verification.txt 的 git diff 过滤说明。
