# Robot Control python侧yolov8-pose魔改模型联动

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-06T13:49:56.648Z
> 会话：s-44fa8b5bcb（session-f3c2581d-0e0b-40c7-b4ff-50522fdfa9f6）
> 路线裁定：B 段前置调研已完成（两路只读子代理）；A 段 T1/T2/T3 读写集不相交、互不构成前提、检查点独立，允许并发派发（共用 build/ 构建树，声明产物争用：构建前必须检测活跃 cmake/ninja 进程，有则等待）；T4 在 T1/T3 完成后串行派发；最后 T5 最终质量轮。23:20 看门狗：到点未完成则子代理立刻返回并移交会话；提前完成则进收尾（先询问用户）。

---

## 0. 目标与范围

把 examples 下的 python 节点迁入新建的 examples/Robot Control Python Node/ 交付物集并配置随 robot_control 编译的 POST_BUILD 复制；把 res/bin/UV 整目录复制到输出目录 bin/UV 并改 uv 查找链使程序能发现它；把 E:\文档\work_space\python\除草机-框选-关键点模型 的 yolo 本地改版包与 realtime.py 管线最小集复制为 examples/Robot Control Python Node/yolov8-pose，以官方 python 节点（request.json type=python，rocore --run 拉起）接入：python 直收 realsense 相机的二进制分片 UDP 轨（/robot_control/depth + /robot_control/image_realsense）与新增 camera_info 内参话题，实时推理出点、做 3D 几何安全门控与时序、保护作物 id，按 rtv2.0 协议经 POST /msg 发布，并用 opencv 双窗口实时刷新视频流与框、点。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 py节点迁移：examples/python_sidecar 迁至 examples/Robot Control Python Node/python_sidecar，yolov8-pose 建于 examples/Robot Control Python Node/yolov8-pose，仍由 robot_control 的 POST_BUILD copy_if_different 复制到 exe 旁 package/<包名>/，不新建独立输出目录** |  | 源目录不存在旧位置副本；cmake --build build --target robot_control 后 build/bin/<cfg>/Robot Control/package/{python_sidecar,yolov8-pose}/ 内容齐全 |
| **C2 UV：res/bin/UV 整目录（uv.exe+uvx.exe）复制到 build/bin/<cfg>/Robot Control/bin/UV，且 uv 查找链（src/AI/tool/venv.cpp、src/communication/python/uv.cpp 或 package_manager.h）新增 exe 旁 bin/UV/uv.exe 优先探测，只复制不改代码不算完成** |  | 输出目录存在 bin/UV/uv.exe；查找示例代码含 exe_dir/bin/UV/uv.exe 候选；uv_available() 在 PATH 失明场景下经该候选返回 true |
| **C3 流通道：python 节点用 UDP socket 加入 239.255.42.97:14550 组播直收二进制分片轨，按 08 号手册实现 32B 大端 MLFG 头解析、FNV-1a topic_hash 过滤、(topic_hash,msg_seq) 重组、500ms 超时丢弃、CRC32 校验，小端解析 depth_msg/image_msg；不改 C++ 加 JSON/base64 中转** |  | 节点代码含 MLFG magic、大端 unpack、FNV-1a 哈希表含 robot_control/depth 与 robot_control/image_realsense；抓包或日志证明深度帧与图像帧成功重组 |
| **C4 内参：C++ 侧 stereo_camera_node 与 realsense_camera_node 各自以 1Hz 周期发布 /robot_control/camera_info（JSON 轨，含 fx/fy/cx/cy/width/height/stride/depth 对齐说明），python 节点订阅缓存；不解析日志、不手抄 calib.json** |  | camera_info 话题在 config 有 topic 配置；python 收到后内参可用于 3D 门控；分辨率/stride 字段与实际流一致 |
| **C5 相机：python 节点监听 realsense 的 /robot_control/depth（米制 float，z>0 有效，max_range 随消息）与 /robot_control/image_realsense（BGR 行主序），两流 640×480 同光心（深度已对齐彩色）** |  | 节点日志显示两话题帧宽高一致为 640×480；depth 单位米直接使用，depth_scale≡1.0 |
| **C6 发布：解析结果按 realtime.py 的 rtv2.0 协议组 JSON，经官方路径 A（GET /sub/list → POST /msg/<topic>）发布；veto 短码表与坐标系（x前/y右/z下，m）沿用 realtime.py:139-182** |  | 发布 topic 在 config 登记；抓到的 payload 含 hdr=rtv2.0 与 c[]/w[] 数组；坐标数值与 opencv 窗口显示一致 |
| **C7 权重与依赖：权重用 runs/2026-11-90（best.pt/best.onnx）；包 venv 由包管理器 uv 装 torch 2.9.1+cu128 等依赖（requirements.txt 必须带可解析 cu128 的镜像 index，否则默认 PyPI 解析不到 +cu128 会 failfast），接受首跑阻塞** |  | request.json 指向该 requirements；首次 rocore --run yolov8-pose 能装完依赖并拉起（允许 GB 级下载耗时）；权重路径存在 |
| **C8 结构与规范：新增/变更遵守 STANDARDS.md（§5 examples 交付物集结构、§3 注释禁令、§1 命名、§7 自查清单）；python 节点目录不得带 train.py/labeler/scripts/data/docs/logs/PySide6 依赖** |  | 逐条过 §7 清单；yolov8-pose 目录无训练与 GUI 文件；requirements.txt 不含 pyside6 |
| **C9 不碰用户并行改动：基线 git status 已记录（HEAD 69a84936，工作区大量已修改/未跟踪文件），本任务只在自己的路径上改动，收尾提交只暂存本任务路径** |  | 每轮子代理 diff 只覆盖本任务清单内路径；质量轮核对基线外无意外触碰 |
| **C10 时间表：23:20 看门狗；到点未完成则要求在跑子代理立刻返回并执行移交（handoff + txt 接续提示词）；23:20 前全部质量轮通过则进入收尾阶段（先询问用户）** |  | 看门狗后台任务存在且到点触发；触发时按完成状态走对应分支 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| examples/Robot Control Python Node/ | 不存在；python 节点散落 examples/python_sidecar（非 CMake 目标，靠复制块搬运） | 交付物集目录存在，含 python_sidecar 与 yolov8-pose 两交付物，复制落点 package/ 不变 |
| bin/UV 落点与查找链 | 输出目录无 bin/UV；查找链只有 res/tools/uv → Get-Command（被环境变量尾部 LF 弄瞎，CHANGELOG.md:67 已挂账） | bin/UV/uv.exe 随编译落位，查找链新增 exe 旁候选并优先命中 |
| camera_info 话题 | 全仓无 camera_info（grep 零命中），内参只在启动日志打印 | 两相机节点 1Hz 发布 JSON 内参话题，python 订阅可用 |
| python 收二进制分片轨 | 全仓 python 无 MLFG/14550 实现，07 号手册只覆盖 JSON 轨 | yolov8-pose 节点直收并重组 depth+image 帧 |
| yolov8-pose 节点端到端 | realtime.py 是独立直采 pyrealsense2 程序，不入 Robot Control | rocore --run yolov8-pose 拉起后：订阅流→推理→3D 门控/时序/crop id→rtv2.0 发布→opencv 双窗口刷新 |
| 构建回归 | robot_control 目标可构建（HEAD 69a84936 基线） | cmake --build build --target robot_control 与 examples 聚合目标构建通过，既有包复制不回归 |

## 3. 明确不做

- 不修 auto_discover_uv 的环境变量尾部 LF 根因（只加 exe 旁 bin/UV 查找候选绕开）
- 不改 package_manager.h 的依赖安装命令/超时/镜像参数（镜像 index 写在 yolov8-pose 的 requirements.txt 内）
- python 节点不监听 stereo 相机（stereo 仅发布 camera_info 话题）
- 不复制训练/标注/脚本/数据集/文档/PySide6（third_party/ultralytics 本地改版包 + src 最小集 + configs + 权重 + realtime 管线）
- 不改动 ultralytics loss 补丁内容、不重新训练、不改模型输出格式（nk=9、nc=4）
- 不实现 fire_allowed 判定（vision_pass/veto/allowed_offset/priority 由识别侧输出，控制判定归控制侧）
- 不新增 C++ 侧 depth/image 的 JSON/base64 中转
- 不做 stereo 两流不同分辨率的映射逻辑
- 不清理用户并行的日志/旧文件（logs/、old/ 等归用户）

## 4. 关键决策

- 用户裁定（画像确认）：UV=复制+改查找链、整目录
- 用户裁定：流通道=python 直收分片轨，不加 C++ 中转
- 用户裁定：目录=交付物集落 package/
- 用户裁定：发布=rtv2.0 tracks 走 POST /msg
- 用户裁定：权重=2026-11-90
- 用户裁定：torch=接受首跑阻塞（cu128）
- 用户裁定：内参=C++ 新增 camera_info 话题（1Hz）
- 用户裁定：相机=realsense
- 用户裁定：审批策略已改为 never ask（无需提权弹窗）
- git 基线 HEAD 69a84936，工作区大量并行改动，本任务只碰自己路径

## 5. 风险

- 首次依赖安装 GB 级下载无超时，拉起流程可能阻塞数十分钟（用户已接受）
- UDP 分片丢任一片整帧丢弃（500ms 超时），640×480 约 675 片/帧，弱网下帧率可能不稳
- torch 2.9.1+cu128 若 requirements 镜像 index 失效会 failfast 整链
- 23:20 看门狗可能在 T4 完成前触发，届时按用户指令移交
- 工作区并行改动多，构建产物可能混入他人在改内容（只对本任务路径负责）

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · py节点目录迁移与CMake复制

**路线：** 路线 1
**改动意图：** 需求1+需求2前半：把散落的 python 节点收进新交付物集目录并让随主包编译复制的机制继续生效；UV 整目录复制按 手机管理 phone_copy_dependency 先例实现（源缺失时 STATUS 提示跳过）
**涉及范围：** examples/python_sidecar → examples/Robot Control Python Node/python_sidecar（含 request.json/requirements/3 脚本/models）；新建 examples/Robot Control Python Node/yolov8-pose/（骨架：request.json + requirements.txt + 空入口占位由 T4 填充）；examples/Robot Control/CMakeLists.txt 复制块改路径并新增 yolov8-pose 复制与 UV 目录复制（res/bin/UV → $<TARGET_FILE_DIR:robot_control>/bin/UV）

**质量门：**

- [ ] 旧路径 examples/python_sidecar 不再被 CMake 引用且源文件已迁走
- [ ] cmake --build build --target robot_control 后 package/python_sidecar 5 文件与 models 齐全、package/yolov8-pose/ 含 request.json、bin/UV/{uv.exe,uvx.exe} 存在
- [ ] 源缺失 UV 时配置不报错只 STATUS 提示
- [ ] STANDARDS §5/§7 通过

### T2 · uv查找链exe旁候选

**路线：** 路线 1
**改动意图：** 需求2后半：现有链 res/tools/uv → Get-Command 均发现不了被 LF 弄瞎的 PATH；新增 exe 旁 bin/UV/uv.exe 候选并置于 Get-Command 之前（复制产物落位后程序即可识别），不修 LF 根因
**涉及范围：** src/AI/tool/venv.cpp、src/communication/python/uv.cpp（必要时 examples/Robot Control/src/package_manager.h 的 uv_available）

**质量门：**

- [ ] 查找示例含 exe 目录下 bin/UV/uv.exe 且先于 Get-Command
- [ ] uv_available() 在 uv_path 已由 set_uv_path 置入时返回 true
- [ ] 构建通过；既有 uv 探测相关测试/日志口径不回归
- [ ] STANDARDS §1/§3/§7 通过

### T3 · camera_info内参话题

**路线：** 路线 1
**改动意图：** 3D 门控的内参来源裁定：两节点启动后 1Hz 周期发布 /robot_control/camera_info（fx/fy/cx/cy/width/height/stride/align/max_range/depth 单位），realsense 内参=彩色内参（深度已对齐），stereo 带 stride 与降采样说明
**涉及范围：** examples/Robot Control/realsense_camera_node.cpp、stereo_camera_node.cpp、config/robot_control.json、src/net/topic_msgs.h 或新建 JSON 话题类型（仿既有 JSON 轨 advertise_typed<nlohmann::json>）

**质量门：**

- [ ] config 登记 camera_info topic
- [ ] 运行日志/订阅端可见 1Hz 内参与实际流宽高一致（realsense 640×480）
- [ ] stereo 字段含 stride=8 与 depth 160×90 口径
- [ ] 构建通过；STANDARDS §3/§7 通过

### T4 · yolov8-pose python节点实现

**路线：** 路线 1
**改动意图：** 需求3 主体：以官方 python 节点（request.json type=python）被 rocore --run 拉起；直收 MLFG 分片轨重组 depth+image；复用 realtime.py 管线（七步后处理、3D 门控、时序 window=2、ProtectedCropTracker ttl=30）；rtv2.0 经 POST /msg 发布；cv2 双窗口实时刷新框与点。依赖 T1 目录、T3 话题格式
**涉及范围：** examples/Robot Control Python Node/yolov8-pose/**（从 E:\文档\work_space\python\除草机-框选-关键点模型 复制 third_party/ultralytics、src/_bootstrap+keypoint_schema+io_schema+postprocess+safety+temporal+depth3d、infer.py、configs/{safety,export,ultralytics}、runs/2026-11-90 权重；新增 node 入口、fragment 收流、camera_info 订阅、rtv2.0 发布、opencv 窗口）

**质量门：**

- [ ] rocore --run yolov8-pose 拉起成功（含依赖安装）
- [ ] 日志显示 depth 与 image 640×480 帧重组成功、内参来自 camera_info
- [ ] opencv 双窗口刷新视频流+框+点，ESC/q 退出
- [ ] rtv2.0 JSON 发布到 /sub/list 订阅者，含 crop_id 与 3D 坐标
- [ ] 3D 门控/时序/crop id 行为与 realtime.py 口径一致（阈值全部来自 configs/safety.yaml，零硬编码）
- [ ] 目录不含训练/GUI 文件，requirements 无 pyside6

### T5 · 最终质量轮

**路线：** 路线 1
**改动意图：** 路线1 最终关口：覆盖 T1-T4 全部验收，独立复跑不复用实现轮证据
**涉及范围：** 全量构建（robot_control + examples 聚合）+ 端到端运行验证 + STANDARDS §7 逐条 + 基线 diff 核对

**质量门：**

- [ ] 构建通过且 package/、bin/UV 落点齐全
- [ ] rocore --run yolov8-pose 端到端（或按实机条件降级为分段证据）
- [ ] 基线外无意外触碰
- [ ] §7 清单逐条过

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

- 用户 m00096 原话：「23：10分设置看门狗，触发后要求子代理立刻上报并移交会话。」——覆盖本方案 C10/§6 的 23:20 看门狗口径；实际 22:24 全部质量轮通过、看门狗未触发即进入收尾（用户 2026-12-07 授权收尾），未移交。
- 接续会话 s-dbbaac550c 按流程 adopt 本方案（未重复 plan）；T4 质量轮发现致命启动崩溃（MulticastFrameSource 缺 `__enter__`/`__exit__`），经修复轮 + 修复审查轮闭环；T5 最终质量轮通过（3 项非阻塞遗留，详见 T5 检查点）。
- T2 质量轮在原会话判「不通过」仅为验收覆盖缺口，本会话 T5 补齐 PATH 失明探针、test_python.exe 复跑、§4.1 豁免裁定；其「uv.cpp 命令拼接加引号」经质量轮裁定必要正确无回归。
- examples 聚合目标 LNK1181 `mylib_thread.lib` 缺失判为 HEAD 69a84936 基线既存腐化（两 CMakeLists 无 git 改动、全仓无该 lib），与本任务无关，不判失败、另案处理；CMakeLists 改动时间不属 §4.6「明显久远」，不得摘除。
- 接续会话 s-7a768d2479 返工 uv 探测 FAIL（用户 2026-12-07 23:24 实机：help 命令返回空白、env 探测① FAIL，裁定「判失败，会话移交」）：前一会话 s-dbbaac550c 的两次修复（shell 绝对路径 / uv.cpp 走 shell_w）均无效，其「四段全 PASS」结论只覆盖纯宽路径、不能外推，判定作废。本会话受控 A/B（8 次子进程，全 CREATE_NO_WINDOW）证伪「窄 _popen 与宽 _wpopen 混用致 fgetws 间歇 EOF」假设；根因定为 uv 输出捕获层在 ACP=936 下对 UTF-8 中文路径的 CRT popen/fgetws 捕获失效（子进程实际输出 3265 字节干净 ASCII 正确）。
- 用户裁定（返工范围）：「复用是必须的，编写规范里写了且允许反哺缺陷，但 shell 的本意是单次命令直出，shell 改用管道会引入更加厚重的状态环境」→ 不改 shell.cpp/shell_w，uv.cpp 复用 comm::ProcessPipe + comm::detail::base64_encode 执行 powershell.exe -NoProfile -EncodedCommand；「先限制在 uv 里，当前只有 uv 出现问题」；「不要太频繁的弹弹床，会抢前台焦点」「不要往根目录扔垃圾」→ 探针/临时产物只落 %TEMP%，子进程启动控制个位数。
- 超时偏离：uv() 经 ProcessPipe 的总等待上限定为 120s（有界，超时打日志返回已收到内容）而非提示的 10~15s——实现轮实测 15s 会杀死合法的 uv pip install 长命令导致包启动失败；质量轮独立复跑四段探测全 PASS 并进 GUI，裁定接受。读取阶段独立 2s 窗口、flush 窗口 50ms。
- 遗留（非阻塞）：50ms flush 窗口在极端大量输出时可能不足（2s drain 兜底）；120s 对超长依赖下载仍可能不足；auto_discover 的 Get-Command 兜底仍走窄版 comm::shell（§3 不做项不变）；PATH 失明场景未独立覆盖（sidecar bin/UV 命中不依赖 PATH）。
- 用户 16:00 实机复测暴露同源 bug 二号暴露点：venv_check（venv.cpp L131 走 comm::shell_w）间歇空输出 → 探测② FAIL → CORRUPT→RECREATE 误清健康 venv。用户裁定「修shell或者python的comm分支切换至管道」+ 重申「shell 本意单次命令直出不改」→ 实现轮 s-7a768d2479（T2-python-branch-processpipe）把 src/communication/python/ 分支全部 CRT popen 调用（venv_exist/venv_check/venv_run/check_python/python_run/uv）统一切 comm::ProcessPipe（新建共享辅助）；delete_venv 的 rm 子进程改 std::filesystem::remove_all。质量轮独立复跑通过（含 REUSE 不重建验收）。
- 用户 16:27 实机复测暴露三号暴露点：package_manager.h 探测③ probe_python_version 仍走 comm::shell_w（示例侧漏网）→「取不到版本串」→ 再次误触发 CORRUPT→RECREATE 清 venv。修复轮（T2-probe3-processpipe-fix）方案 B：新建公共头 include/communication/python/process_capture.hpp（run_capture 从 src 内部 detail 头提升，示例侧可达，零第二套管道），探测③切 ProcessPipe；RECREATE 决策区分「取不到」（拒绝删 venv、报错中止，落实用户裁定「为啥要清空原有虚拟环境？没必要」）与「真不匹配」（才允许重建）。修复审查轮闭环（8 条 7 PASS + 1 非阻断注意项）。用户人工验收通过（2026-12-08）。
- 至此 python 侧 CRT popen/shell_w 捕获层全部清零：库内仅剩 uv.cpp Get-Command 兜底（§3 不做项）与非 Win 分支；package_manager.h 内 comm::shell 仅存于注释。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-44fa8b5bcb] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-44fa8b5bcb（本次 7 个文件，载体共 7 个）
- [s-dbbaac550c] T4-yolov8-pose-node-质量轮 / 修复轮 / 修复审查轮、T5-final-quality-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-dbbaac550c\（收尾时经 handoff 合并进上述载体）
- [s-dbbaac550c] T1–T5 全部质量结论：T1/T2/T3 通过（采信前驱），T4 修复审查通过，T5 最终通过（3 项非阻塞遗留）
- [s-dbbaac550c] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-44fa8b5bcb（本次 4 个文件，载体共 11 个）
- [s-dbbaac550c] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-dbbaac550c（本次 3 个文件，载体共 3 个）
- [s-7a768d2479] T2-uv-rootcause-repro-实现轮 / T2-uv-probe2-实现轮（受控 A/B 根因坐实 + ProcessPipe 可行性）/ T2-uv-processpipe-reuse-实现轮 / T2-uv-processpipe-reuse-质量轮（总判定通过，四段探测全 PASS）→ C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-7a768d2479\
- [s-7a768d2479] 返工结论：uv.cpp 复用 comm::ProcessPipe 修复输出捕获层（SHA256 907B48BF…），构建 exit 0、端到端 rocore --run yolov8-pose 探测①~④ 全 PASS 进 GUI；前序 s-dbbaac550c 的 uv-shellw 修复判定作废
- [s-7a768d2479] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-dbbaac550c（本次 4 个文件，载体共 7 个）
