# T1-baseline-profile-实现轮

生成时间：2026-12-19T08:51:01.089Z
> 会话：s-bb818523db

## 本轮目标
只取证不改生产源码：在现有 OFF Release build 取 zhizhiworkroom take=8 的 batch=8 干净基线与 batch=10 连续性对照；在独立 build/profile_on（MYLIB_DEBUG_LAYER=ON，全局 MYLIB_V3_PROFILE=1）构建/运行 train_profile_probe（epochs=2，取 epoch1）采批路径 stage/node 热点；产出 stages/Top 节点/每批固定开销/残差分析与 T2 优先级清单。

## 变更文件
- build/profile_on/：新建独立 ON 构型（-DMYLIB_DEBUG_LAYER=ON，CMakeCache 复核 ON；VS 18 2026 x64 Release；vcpkg 全局模式；含 train_profile_probe.exe）。未改现有 build/ 缓存。
- build/profile_on/evidence/off_batch8.log、off_batch10.log：OFF bench 完整 stdout；on_probe.log：ON 探针完整 stdout（首行 MYLIB_V3_PROFILE=1 MYLIB_DEBUG_PROFILE=1 RHI_DEBUG_ENABLE=1）。
- build/profile_on/evidence/zhizhi_n8/{v3_train_profile.csv,v3_train_profile_stages.csv,v3_train_profile.json,v3_train_gpu.csv}：ON profile 产物（探针写入仓库根相对临时路径后以 cmake -E 原样复制进 build；因 pwsh 沙箱 Low 完整性无法写 Medium 完整性的 build/）。
- build/profile_on/evidence/{T1_readout.md,run_windows.txt,git_status_end.txt,git_status_final.txt}。
- 未修改 include/、src/、examples/、tests/、docs/ 任何文件；未修改 tests 源码；未读图；未做 git commit；未写 docs/compose/plans。

## 关键决策
- 干净基线采用现有 build/ 的 OFF bench_train_perf.exe（已存在，未重建以免改现有缓存）；batch=8 与 batch=10 同窗先后各跑一次。
- 开态使用独立 build/profile_on 配置（未改现有 build/ 缓存），目标级无 MYLIB_V3_PROFILE 私带，探针 stdio 自证三宏为 1。
- T1 不改生产源码/tests 源码；只在 build/ 下留证据；探针输出路径因沙箱完整性约束先落仓库根 scratch 再复制，产物内容与 schema 未变。
- backward 节点 wall 不能用于热点排序（覆盖缺口）；T2 必须先补归因再动 GPU 反向内核。

## 验证方式与结果
OFF batch=8/take=8：exit 0，wall_s=9.02138，cold=391.086 ms/图，epoch1-4=181.817/186.368/185.099/183.299，median_ms_per_img=184.199，batches=1/epoch，dispatch_total=4655，fwd_gpu=37，bwd_gpu=32+5，cmd_batches=370/param_readbacks=90/param_resync=5 次 60,324,540B/up=515,878,356B/down=147,892,540B/lazy_mirror_downloads=5/gpu_grad_add=6。OFF batch=10/take=8：exit 0，median=190.637，epoch1-4=198.922/181.686/192.021/189.253，dispatch_total=4655，其余计数完全相同；batch=8 比 batch=10 低 3.38%。ON probe：exit 0，epoch_s=9.0891/4.78751，wall_s=13.8766，batches=1、samples=8，nan=0，batched=1 n=8 native=20 fallback=17。stages（2 epoch 汇总）：data 16/16/0/89.2655ms、forward 2/16/74/5684.5944、loss 16/16/0/208.7822、backward 2/16/74/5371.9326、step 2/16/0/17.1355；合计 11371.7102ms，fit wall 13876.61ms，残差 2504.8998ms（18.05%），残差未打点项：inject_dpred、NaN 扫描、zero_grad、sync_params_to_gpu、epoch 起点 scheduler step、批次簿记。epoch1 forward 节点和 1407.0902ms（epoch0 4190.8449，冷启 +2783.75ms）；Top10 forward（epoch1）：n36 detect_head 282.3642、n10 c2f 164.4803、n06 c2f 128.8057、n00 conv2d 128.0512、n14 c2f 122.7759、n25 c2f 77.0390、n22 c2f 70.2946、n18 c2f 64.8351、n30 c2f 54.6880、n35 c2f 50.1380（Top10=1143.472ms，占 81.27%）；epoch1 按 op：c2f 733.057、detect_head 282.364、conv2d 187.300、batch_norm 103.275、sppf 36.248、silu 36.936、concat 18.825、upsample 9.085。backward 节点行总和仅 0.0767ms（2 epoch，最大 n06 0.003ms），因 V3TPROF_NODE_DECL 位于 train_session.cpp:2064、在 GPU 反向块之后，GPU 反向未被节点覆盖；grad_bytes 全 0。每批固定计数（OFF 5 批/ON 2 批折算一致）：command_batch_submits=74、param_readback_batches=18、param_resync=1 次 12,064,908B、lazy_mirror_downloads=1、download=29,578,508B/批、up=103.18MB/批（OFF 折算）、gpu_grad_add=6、param_flush=37（末批快照）、batch_rejected=0、dispatch_total=931/批（OFF）。T1 窗口：16:43-16:46 +08:00，电源 Turbo，GPU RTX 5060 Laptop GPU feature_level 12_2，CPU Ryzen 9 9955HX 32T；驱动版本未知（WMI 拒绝、nvidia-smi 不存在）。git：开工/结束 status 中 tracked 改动均为并行会话既有（127 行），T1 未改任何源码；清理后 git status 无本任务条目。

## 未完成项
- backward stage 占 38.71% 但无节点级 wall 归因（且 grad_bytes=0），无法定量拆分 GPU 反向内核与 per-node 提交/收口开销。
- v3_train_profile_stages.csv 无 epoch 维，残差只能按 2 epoch 汇总（2504.90ms），无法单独给出 epoch1 残差。
- 残差内部各未打点项（尤其 sync_params_to_gpu 逐张量三段上传+fence）未做单独 A/B，仅为推断的最大嫌疑。
- 开态读数含插桩开销，不能作为 OFF 性能；nvidia-smi/WMI 不可用，驱动版本与 GPU 实时功耗/温度未知。
- 探针 --out 实际写到仓库根相对目录再复制进 build（pwsh Low 完整性不能写 Medium 完整性 build/），未改 schema/内容。

## 遗留风险
- ON profile 的每节点 wall 含调试层插桩（锁/分配/字符串拷贝）与 per-node 提交/读回混合，不能直接当 OFF 性能或纯内核耗时。
- T5 注释记录跨节点全段命令批合批曾让前向变慢约 2 倍（intermediate buffer 池回收受阻），T2 若动命令批粒度须小步 A/B。
- sync_params_to_gpu 是残差最大嫌疑但未证实；若并非主因，T2 该方向收益会低于预期。
- 并行会话在 include/src/examples/tests/docs 已有大量工作树改动（127 行），T2 开工需按基线核对，避免触碰。
- take=8 即全训练集 8 张，读数只在该集合与协议上成立。

## 下一步建议
T2 按优先级：① train_session.cpp sync_params_to_gpu 用 upload_batch_scope/begin_upload_batch 合并逐张量三段上传+fence（证据：残差 2504.90ms/18.05%、12,064,908B/批、1 次/批；预期若残差主因则可省约 0.5-1.2s/epoch ON、OFF 同窗实测；加 env A/B 开关回退）。② 先补 backward 节点归因（把 V3TPROF_NODE_DECL 前移到 GPU 反向块之前或单独打点 close/finish），否则 38.71% 黑盒。③ 瘦身每节点命令批提交/读回（74 submits/批、18 readbacks/批；可从无 pending 跳过读回/BN 统计批尾 flush 入手，勿做跨节点全段合批——源码注释记录曾使前向慢约 2 倍）。④ 细查 inject_dpred/NaN 扫描/zero_grad（量级小）。⑤ forward 内核 c2f 733.06ms(52.1%)+detect_head 282.36ms(20.1%)+conv2d 187.30ms(13.3%)。⑥ backward GPU 内核（待②归因后）。⑦ 落地默认 n=8（examples/model/app_config.h batch_size 10→8、bench_train_perf.cpp 默认 batch 10→8、协议/手册同步），并保留 batch=10 连续性对照。⑧ loss/data/step 小项（合计约 2.3% wall）最低优先级。所有 T2 改动须保留 C4 数值语义与 A/B/回归证据。
