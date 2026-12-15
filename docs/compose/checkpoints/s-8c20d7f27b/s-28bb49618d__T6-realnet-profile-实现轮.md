# T6-realnet-profile-实现轮

生成时间：2026-12-13T06:48:37.122Z
> 会话：s-28bb49618d

## 本轮目标
在镜像开态 target 内跑一次真网协议（yolov8n@640、128 张、batch4、seed42、1 epoch），产出阶段与节点热点表（含占比、前三热点、forward/backward 拆分、concurrency/tasks 分布），并与 T6 的 v3 CPU 基线 436.7 s 交叉核验，作为 T7 性能排序输入。

## 变更文件
- tests/ai/neural_network/v3/test_v3_train_profile.cpp（+约 240 行）：新增 --real-dataset argv 分支与 run_real_dataset()——真网数据集加载（indices_by_split train 前 128、顺序不洗牌）、yolov8n 预设 + operator_fusion=false + detect_head num_classes 钉 2、按 test_train_session 配方 ensure_pool、img640/batch4/seed42/1epoch、挂 train_profile layer 采一次样、打印 plan/节点下标到注册表算子键的 node-map、阶段与汇总行；默认无参（CTest 跑法）路径与全部既有断言逐字未改，OFF 态该 flag 只打印提示并返回 2。为什么：复用镜像开态同一份 7 TU 编译，避免再复制一份 7 TU target。
- build/t6_realnet_profile/（新证据目录，未覆盖 t6_evidence / t6_train_profile_evidence）：v3_train_profile.csv 392159B（9472 节点行）、v3_train_profile_stages.csv 184B（5 阶段行）、v3_train_profile.json 1548398B、run.log（2942B）、summary.md（聚合报告）、aggregate_profile.py（唯一聚合口径脚本）。为什么：产物与运行日志留档，热点表每个数字都能由 CSV+日志复算。
- 未改生产代码（src/AI/neural_network/v3/train/*.cpp、train_profile.cpp schema/字段顺序未动）、未改 tests/ai/neural_network/CMakeLists.txt、未改既有合成用例断言（仅改同一源文件的 main 与 ON 段新增函数）。

## 关键决策
- 【载体选择】取优先方案：给现有镜像 target test_v3_train_profile 加 argv 触发的真网模式，而不是新增 bench_train_profile 目标。理由：①真网模式与合成用例共用同一份 7 TU 的 COMPILE_DEFS MYLIB_V3_PROFILE=1 编译，不再复制一份 7 TU 编译（新增 target 会把镜像编译体积与重建漏检面翻倍）；②默认无参路径与断言完全不变，CTest 仍秒级、仍验证字段表/行数/阶段一致性；③无 CMake 改动，构建面最小。关态 exe 只多一个 argv 早退分支，默认路径与指纹不受影响。
- 【协议口径】与 T6 基线逐项一致：数据集 examples/model/res/datasets/weeds-and-crop-detection-v20v1iyolov8（load_coco 报告 2721 张，train 1914），取样 = indices_by_split(train) 前 128、顺序取、不洗牌；img 640、batch 4、seed 42、epochs 1；yolov8n 预设（YOLOV8N_JSON）、operator_fusion=false、detect_head num_classes=2；sgd/momentum 0.937/wd 0.0005/lr_scheduler none；运行前 ensure_pool（16 核心线程/32 最大，与 bench 同配方）。
- 【阶段占比分母】= 五条阶段 total_ms 之和 436840.740 ms（不是 epoch 墙钟 437.013 s：阶段计时只覆盖 data/forward/loss/backward/step 五段，批间收尾不在其内）。step 的 calls=32、samples=128（每批一次 step，samples 累加批大小）。
- 【节点占比分母】两阶段合并表用全部节点 wall 合计 427772.953 ms；分阶段表用 forward 55248.291 ms / backward 372524.662 ms 各自作分母；平均 ms = 组内 wall 合计 / 组内行数。forward+backward 各占二者合计：12.92% / 87.08%。
- 【op_key 列口径】CSV 的 op_key 列实际写的是计划节点名（train_session 插桩传 plan_.plan.nodes[i].name / n.name），故「按 op_key 聚合」与「按节点名聚合」是同一张表；真正的按算子类型聚合用 run.log 的 [realnet][node-map] idx=.. name=.. op=.. 与节点下标连接，脚本给第三张表（c2f/detect_head/batch_norm/conv2d/sppf/silu/concat/upsample）。不改生产插桩去把 op_key 换成注册表键（train_profile schema 冻结、本轮禁改生产代码）。
- 【单次读数取舍】只跑 1 次：profile 采样本身有 per-node steady_clock + mutex + 分配开销，3 次重复会放大运行时间；轮次预算与 T6 基线可比性用两项证据兜底：①阶段合计 436.841 s vs 三次中位 436.732 s，偏差 +0.02%；②train_loss=36.2248 与基线三次读数逐位同值（numeric path 未变）。如实登记为单次读数，不宣称极差。
- 【不引入】本轮不取 v1 臂、不比较 DX12、不拆 c2f 内部（这些超出「热点表」范围）；X6 已判死（det 深拷贝 114.1 ms = epoch 的 0.026%），不作为候选。

## 验证方式与结果
构建前 Get-Process msbuild,cl,link,cmake：首次检测到 3 个并行任务的构建进程（cl 21712 / cmake 38424 / MSBuild 16468），等待 10 s 后归零再构建（active build procs: 0）。构建走 build 工具、带 --config Release：cmake --build build --config Release --target test_v3_train_profile test_v3_train_profile_off ⇒ 两目标均成功（仅既有 C4530/LNK4075 警告，无 error）。ctest --test-dir build -C Release -R "^test_v3_train_profile" --output-on-failure ⇒ 2/2 Passed（0.21s / 0.15s）。两 exe 直接运行打印指纹：[v3-train-profile][gate] outputs fnv1a64=13099571715898345582（ON 与 OFF 相同，且等于改前基线；train_loss=23.6758，forward_rows=60，backward_rows=60）。真网运行：build\tests\Release\neural_network\test_v3_train_profile.exe --real-dataset build\t6_realnet_profile，exit 0，plan forward_nodes=37 backward_order=37 nc=2 reg_max=16 img=640；epoch 墙钟 437.013 s、3414.16 ms/图、train_loss=36.2248、node_rows=9472（forward 4736 + backward 4736，= 128×37）、step 取值数 128、阶段行 5、stage_total=436840.739600 ms。产物全部落 build\t6_realnet_profile/。【阶段表，分母=五阶段合计 436840.740 ms】data calls=128 samples=128 nodes=0 total=1099.833 ms 占 0.25%；forward calls=128 nodes=4736 total=57254.471 占 13.11%；loss calls=128 nodes=0 total=1550.149 占 0.35%；backward calls=128 nodes=4736 total=376724.963 占 86.24%；step calls=32 samples=128 nodes=0 total=211.324 占 0.05%。【阶段口径前三】backward 376724.963 ms/86.24%、forward 57254.471/13.11%、loss 1550.149/0.35%（合成网的 loss 72% 构成在真网不成立）。【节点口径前三，分母=全部节点 wall 427772.953 ms】n36（detect_head）70124.976 ms/16.39%/256 次/均 273.926；n10（c2f）41546.592/9.71%/256 次/162.291；n06（c2f）39641.167/9.27%/256 次/154.848。【按注册表算子键】c2f 264849.695 ms/61.91%、detect_head 70124.976/16.39%、batch_norm 55188.350/12.90%、conv2d 19562.893/4.57%、sppf 13779.507/3.22%、silu 2744.650/0.64%、concat 964.930/0.23%、upsample 557.952/0.13%。【反向细分，分母=backward 节点 wall 372524.662 ms】backward c2f 235783.324/63.29% 占全部节点 55.12%（1024 次，均 230.257）；backward detect_head 56957.161/15.29%（128 次，均 444.978）；backward batch_norm 51479.182/13.82%（896 次，均 57.454）。【forward vs backward】forward 节点 4736 行合计 55248.291 ms / 占二者 12.92%；backward 4736 行合计 372524.662 ms / 87.08%；阶段 forward 57254.471 vs 节点 forward 55248.291（比 1.036），阶段 backward 376724.963 vs 节点 372524.662（比 1.011）。【concurrency/tasks】全 9472 行 min=1 median=1 max=1（distinct=[1]），符合 driver 唯一形态。【自检】forward 行 grad_bytes 非零数 0；backward 行 grad_bytes 全非零、合计 9646899200 字节；阶段 nodes 列 = 实际节点行数（forward/backward 各 4736）；阶段合计 ≥ 节点合计；JSON/CSV 同源由 layer 保证。【与基线偏差】阶段合计 436.841 s vs 436.732 s ⇒ +0.02%（fit 墙钟 437.013 vs 436.732 ⇒ +0.06%），远小于 15%，未发现 profile 开态可测开销；train_loss 与基线逐位同值 36.2248。【复算】python build\t6_realnet_profile\aggregate_profile.py build\t6_realnet_profile build\t6_realnet_profile\run.log 436.732（输出与 summary.md 同源）。

## 未完成项
- 真网只跑 1 次（无重复、无极差），单次读数已与 3 次中位交叉核验（阶段合计偏差 +0.02%、loss 逐位相同），但不提供轮次波动区间；若 T7 需要稳定区间须另跑 2 次。
- 按算子类型的聚合依赖 run.log 的 node-map 行；CSV 自身不携带算子类型（op_key 列 = 计划节点名），不挂日志则只剩「按节点名」一张表。
- 未拆 c2f / detect_head / batch_norm 的内部算子级耗时（需要推理侧或更细粒度插桩，属 T7 范围）。
- 未取 v1 同网对照臂与 DX12 读数（不在本轮交付范围；v1 DX12 仍缺设备初始化，见 T6 前序检查点）。

## 遗留风险
- 单次读数绑定本机本构建（Release、runtime 池 16 核心线程/最大 32），换机或换池配置后占比会变；跨轮比较必须沿用同一协议与同一池配方。
- 热点排序按计划节点名/算子键的平面归因，n36 的 70.1 s 里含 det 头的前向与反向两段（13.2 s + 57.0 s），不能据此推断内部哪一步最贵；T7 若按本表直接改 c2f 反向，需先确认 c2f 内部（卷积/BN/SiLU）的成本分布。
- profile 开态开销没有独立测得，只由「阶段合计与 3 次基线差 +0.02%、loss 逐位相同」间接证明可忽略；若后续把插桩粒度加细（例如每算子内部打点），该结论不再自动成立。
- 真网模式挂在 test_v3_train_profile 源文件里，默认无参跑法仍是 CTest 回归；若有人把 --real-dataset 加进 CTest，会让常规回归变成 7 分钟级并污染其他并行构建的计时。
- build/t6_realnet_profile/ 是证据目录（含聚合脚本），不属于源码树；清理 build 会一并丢证据与脚本，质量轮须在清理前复算。

## 下一步建议
T7 排序建议（按本轮真网读数）：1) 先修反向 c2f：235.78 s、占全部节点 wall 55.12%、占反向节点 wall 63.29%，是单一口径最大项，且 forward c2f 只 29.07 s（6.79%），说明差距主要来自反向实现而非算子本身；2) 再看 detect_head 的反向段：n36 合计 70.12 s（16.39%），其中反向 56.96 s（均 444.98 ms/次，是所有节点里单次最贵），前向 13.17 s（均 102.87 ms，也是前向最贵节点）；3) batch_norm 反向 51.48 s（12.03%）第三，但均 57.45 ms 属中等，若 c2f 内部含 BN 反向可能与第 1 项重叠，需先确认归因避免重复修；4) forward 全阶段只有 55.25 s（12.92%），前向侧不值得优先；5) X6 已判死（det 深拷贝 114.1 ms = epoch 0.026%），T7 不要从拷贝入手；6) loss 阶段 1.55 s（0.35%），合成网里「loss 占 72%」的结论不可外推到真网。
