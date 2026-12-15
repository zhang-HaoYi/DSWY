# T10-d1-v3-ui-camera-质量轮

生成时间：2026-11-21T02:48:32.447Z
> 会话：s-9d0c736af4

## 本轮目标
独立复跑 D1-v3 整改（demo 真相机+实时显示+3 帧在途、V3 零新增配置项、无落盘、测试职能迁 tests）的构建/运行/锚点/语义/死代码取证，逐条判定 R1–R10

## 变更文件
（无）

## 关键决策
- R1–R10 全部判 PASS；改动集合经 D1-v3 关键字与 diff 归属复核为声明的 8 个文件，registry.h / src/AI/neural_network/CMakeLists.txt / examples/CMakeLists.txt / 顶层 CMake / rhi 的改动均可归属并行会话（T10.3/T3 Vulkan），本轮未触碰禁改清单
- postprocess.md 余 8 条锚点结论：全部为并行会话未提交行位移，HEAD 上成立，本轮不应修

## 验证方式与结果
构建：run_yolov8 与 test_v3_acceptance 两个 target 均 0 error C/LNK。demo：--v3 --model yolov8n-office --frames 3 三次 ⇒ plan_hash=041c8bda42cf7007、帧校验和 0x9427604722699381522（十进制真值）一致=是、在途=3；其中 2 次 delivered=3 dropped=0、1 次 delivered=2 dropped=1（非确定）；--frames 1 ⇒ submitted=1 completed=1 delivered=1；JSON 入口 office-old ⇒ 入口自动判定 json 且 plan_hash=041c8bda42cf7007；--engine v1 ⇒ 0 条 [V3] 行（但实际未跑推理，退回菜单）；菜单路径 1（V1）实跑 ⇒ 性能 [V1] 窗口 2 帧 0.4 FPS、0 条 [V3]。真实相机：2/9/3/0/1 菜单路径 ⇒ RgbCamera DSHOW fps 27.8、输入源=真实相机、显示循环 960 / completed 15（显示不阻塞）。相机不可用：双目 ⇒ 本次无相机告警 + 合成回退 3 帧 + 回菜单 EXIT=0。GPU 臂：DX12 菜单路径（无相机）⇒ 设备自证 RTX 5060 12_2、gpu_nodes=37、日志「队列在途=3，执行串行（inflight=1）」、回退数=0（对拍已迁 tests）、submitted=3 completed=3、帧耗时 0.41-1.04 s。tests 五臂全部 EXIT=0 / ALL PASSED；--out 落临时目录写出 3 个 frame_*_det_only_candidates.json（345 B，结构合法），已清理。锚点：demo.md PASS(53/53)、方案 PASS(280/280)、acceptance.md PASS(19/19)；postprocess.md MISMATCH=8，经 git show HEAD 逐条复核为并行会话行位移（registry.h +9、src/AI/neural_network/CMakeLists.txt +4，插入点均在被引行之前），HEAD 上语义锚点成立；2 条 run_yolov8 位移锚点已修且 2240=v3_decode_det_only、2666=run_v3_demo 正确。死代码：git grep v3_model/v3_entry/v3_multitask/v3_frames/v3_thread_budget/v3_out_dir 与 v3_menu 零命中；demo 内无 v3_write_text/out_dir/make_multitask_ir 等已迁符号残留。事实核验：message_fmt.h:190-199 整数分支只走 to_string（fs.type 解析后未使用）⇒ 「0x… 实为十进制」成立，0x82d5948bb34aab12=9427604722699381522；JSON 与 ONNX plan_hash 同为 041c8bda42cf7007（文档 §13 项 4 如实登记）；thread pool 实测 32 主 + 64 副（源码注释 1774 仍写 32 副，陈旧）；latest 丢帧有日志说明行且文档解释了基线判定；GPU compare_per_node=false 已实测验证；相机不可用回退实测跑通。

## 未完成项
- 待修：参数被拒（--entry/--threads/--out/--multitask、--model 传路径）仍 EXIT=0，自动化无法区分被拒与成功（main 在 parse_v3_args 返回 false 时 return 0）
- 待修：demo.md:163 与方案 §6 质量门把 delivered=3 dropped=0 写成定值，实测同命令 3 次中有 1 次 delivered=2 dropped=1；检查点自述亦为 delivered=2 dropped=1 ⇒ 三处互相矛盾，宜标注非确定或改断言校验和
- 待修：run_yolov8.cpp:1774 注释写「本机 32 主 + 32 副线程」，实测/日志/demo.md/方案 G7 均 32 主 + 64 副
- 待商：async_parallel_engine.md（并行会话未提交文件）被本轮改了 1 行锚点 :213-214→:290，属 R10「不得触碰并行会话改动」灰区，需该会话提交前复核
- 观察：配置菜单「返回主菜单」被控件按显示位置编号，实测打印 10. [返回主菜单]（主菜单退出同例显示 3.），文档/质量门未提该编号，易与用户「无 10–15 项」观感混淆
- 观察：V3GpuPipe::stop() 不丢弃队列，ESC 退出最多多等 2 帧执行（实测 GPU ~0.42 s/帧 ⇒ <1 s，可接受）
- 未实测：真实相机路径的 ESC 退出统计块（无 TTY 无法驱动 ESC）；GPU 实时显示路径（需相机 + DX12 同时长跑）

## 遗留风险
- latest 策略在固定帧数模式下 delivered/dropped 依赖调度序，任何把它写成定值的文档都会间歇性失真
- GPU 臂执行 inflight=1 已知为设计边界（方案 §10-7），若后续要求执行级 3 帧在途需新任务
- 本轮对 async_parallel_engine.md 的 1 行锚点编辑与并行会话同文件共存，提交顺序若不当可能覆盖或冲突

## 下一步建议
父会话：接受本轮 R1–R10 PASS 判定；把上述 3 条必修项（EXIT 码、delivered/dropped 定值、32/64 线程注释）列入 D1-v3 收口修正，其余为观察项；postprocess.md 8 条锚点随并行会话提交后自愈
