# robot-control-package-launcher

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-29T08:36:01.705Z
> 会话：s-062d375a33（session-749033d9-5ff5-4a44-bdb9-7a4dbbe2a13a）
> 路线裁定：T1 → T2 → T3 严格串行（A 段共享模块 examples/Robot Control/src 与 main.cpp，路线 1），随后 T4 最终质量轮整体验收；每任务按 实现轮→质量轮→（未通过）修复轮→修复审查轮 推进。

---

## 0. 目标与范围

在已收尾的 Robot Control 主程序（rocore.exe）上新增包管理启动器，范围限于示例侧：--list 扫描 exe 旁 package/ 下文件夹、以 package/包名/request.json 有效性判定正确包并输出包名；--run 包名 按 request 声明的 type（exe 或 python）拉起包可执行体（exe 直启；python 声明 py 版本后 package/.venv/python-版本号 存在即启用、不存在用 uv 创建并按声明的依赖文件相对路径装依赖），链式递归启动 packages[]（声明序、子先父后、环即中止、任一步失败整体中止且不进 GUI），并按声明校验模型文件相对目录（缺失仅警告），全部成功后 rocore 进入自身 GUI；所有子进程随 rocore 退出而终止。落地动作：sim_robot_node/ext_node_demo 两 exe 构建输出改位到 bin/配置/Robot Control/package/包名/（config/MSVC/vcpkg DLL 复制随 TARGET_FILE_DIR 跟随），源端仅入库两份 request.json；examples/python_sidecar 为外部 py 节点包（entry=announce.py），构建时复制三 py+request.json+requirements.txt 到 exe 旁 package/python_sidecar/；新增示例内包管理模块与 main.cpp CLI 接入；同步示例 README。全程零库改动（零反哺、无手册义务），路线 1 串行 T1 到 T4，共享最终质量轮整体验收。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 基线不碰 + 白名单可改：开工基线 git status（约 152 条，全属并行任务）零触碰；本任务仅允许改动 ①examples/Robot Control/**（含新增 package/ 源端 request、src/、CMakeLists、README、logs 证据）②examples/python_sidecar/ 新增 request.json+requirements.txt（不改既有三 py、不碰 __pycache__）③本方案与检查点** | 并行工作区不可被污染；python_sidecar 属他示例，只增不改 | 与开工基线快照逐文件比对：本次 diff 路径 ⊆ 白名单；基线 M/?? 文件零回退（旧方案文件当前为基线 M，零触碰） |
| **C2 零库改动：不修改 include/、src/ 任何库代码，不新增手册页（所需能力 file/parser/python::uv/venv 均已存在）** | 本增强是纯示例侧消费，无反哺义务，白名单最小化 | diff 中不存在 include/**、src/**、docs/开发手册/** 路径；若实现中发现必须改库，停下向用户报告而非自行改 |
| **C3 验收物必须实跑取证：--list 输出、--run 三包拉起、python 首跑建 venv/二跑复用、链式先 ext 后 sim、关 rocore 后子进程回收、失败中止无残留、环检测报错** | 包管理器是运行期行为，静态审查不足以验收 | 每项有命令+退出码+日志/进程清单证据写入检查点；质量轮复核证据文件 |
| **C4 不引入新第三方依赖：uv 为既有工具（库内 python::uv 自动发现），python 包只用标准库；确需新依赖先问用户** | 与旧方案同口径 | CMake 无新 find_package/fetchcontent；requirements.txt 为空/注释 |
| **C5 检查点与质量门按模板：每轮写 %TEMP%/dsh-checkpoints/<会话标识>/；质量轮只读；父会话只信质量轮结论** | 长任务工作流硬性要求 | 每轮检查点含模板全字段；质量轮输出通过/未通过及逐项问题 |
| **C6 统一口径：构建/测试/运行命令沿用旧方案 §8（cmake --build build --config <cfg>、产物 build/bin/<cfg>/Robot Control/），本方案运行口径为增量补充** | 证据可比 | 质量轮报告命令与口径一致，差异记录原因 |
| **C7 派发深度恒为 1，实现轮/质量轮由子代理执行，父会话不自己长程实现** | longtask-workflow 硬性约束 | 任务列表派发记录；父会话直接改动须先 longrun note |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 输出布局 | rocore/sim_robot_node/ext_node_demo 三 exe 平铺 bin/<cfg>/Robot Control/，人肉敲命令启动 | rocore 留根；sim/ext 输出到 package/<包名>/ 内；--run 统一拉起 |
| 包发现 | 无包概念，无 --list | rocore --list 输出全部有效包名（有效性=request.json 解析+结构校验通过） |
| 包启动 | 无 --run，子进程无管理 | --run <包名> 拉起 exe 或 python（venv 自动创建/复用+装依赖）后自身进 GUI；失败中止不进 GUI |
| 链式启动 | 无 | packages[] 声明序递归、子先父后、环即报错中止、任一步失败整体中止 |
| 子进程生命周期 | 无 | 全部子进程随 rocore 退出（正常/失败）回收，无残留 |
| python_sidecar 接入 | 三 py 手工 python x.py 运行，与主程序无关 | 构建复制成 package/python_sidecar 包（entry=announce.py），--run 可拉起并被 rocore 回收 |

## 3. 明确不做

- 不改任何库代码（零反哺、零手册页义务）
- 不实现包安装/下载/注册中心/版本约束解析（依赖仅按 requirements 文件安装）
- 不做 GUI 内包管理界面（仅 CLI --list/--run）
- 不动旧方案文件 docs/compose/plans/2026-11-26-2026-11-26-robot-control-main-program.md（当前为基线 M）
- 不改既有三 py 脚本行为、不清理 __pycache__（他任务残留）
- 不新增 ctest 单测（示例内代码，验收走实跑证据）
- 不做非 Windows 平台验收（代码尽量跨平台，验收仅 Windows x64/MSVC）
- 不接入 ROS、不改跨进程协议与渲染路径

## 4. 关键决策

- D1 包布局：源端 examples/Robot Control/package/<包名>/ 仅入库 request.json；sim/ext 两 exe 的 RUNTIME_OUTPUT_DIRECTORY 改为 bin/<cfg>/Robot Control/package/<包名>/（config/、MSVC 运行时、vcpkg applocal DLL 复制均随 TARGET_FILE_DIR 自动跟随，实现轮实跑验证 DLL 可解析）；python_sidecar 源在 examples/python_sidecar/，构建时复制 *.py+request.json+requirements.txt 到 exe 旁 package/python_sidecar/
- D2 request.json schema（用户已定稿）：name（可选，缺省=文件夹名）/type（必填 exe|python）/entry（必填，相对包目录）/python（type=python 必填，如 3.12）/requirements（type=python 必填，依赖文件相对包目录路径）/models（可选 string[]，相对包目录）/packages（可选 string[]，链式包名）。有效性判定=JSON 可解析+is_object+type 为 exe 或 python+entry 非空字符串+python 型另有 python/requirements 非空字符串
- D3 venv 路径按用户字面：exe 旁 package/.venv/python-<版本号>（包间同版本共享）；存在即启用，不存在用库内 python::venv_create（uv venv --seed --python <ver>）创建；依赖每次 --run 幂等安装（uv 对已满足依赖 no-op，可反映 requirements 变更），安装失败即中止
- D4 链式语义（用户已裁定）：按 packages[] 声明序 DFS、子包先启动父包后启动、访问集检测环（发现即报错中止）、任一步失败则终止已启动子进程+非零退出+不进 GUI
- D5 子进程生命周期（用户已裁定）：随 rocore 终止——句柄全登记，优先 Windows Job Object(KILL_ON_JOB_CLOSE) 保证崩溃也回收，退出路径兜底显式终止
- D6 启动方式：不接管子进程句柄/管道（stdout 继承控制台，规避 ProcessPipe 管道写满挂死坑）；cwd=该包目录；python 用 package/.venv/python-<ver>/Scripts/python.exe <entry>
- D7 演示链式：sim_robot_node 的 request 声明 packages 含 ext_node_demo（README 注明为演示声明，--run sim_robot_node 即拉起完整两节点拓扑）；环检测用验收时临时自引用包验证，不留存入库
- D8 models 缺失仅告警继续（用户已裁定）；包名参数拒绝路径分隔符与 ..（仅允许简单文件夹名）
- D9 链接面：如需 python::uv/venv 封装，按实现轮确认的 target（mylib_communication 或其 python 子目标）追加到 robot_control 链接列表——仅动示例 CMakeLists（白名单内）
- D10 模型随包入库测试模型拉取（用户裁定 2026-11-29 17:2x）：python_sidecar 的 request.models 声明 models/robot.stl；CMake 把 examples/Robot Control/assets/robot.stl 复制进构建输出 package/python_sidecar/models/；--run 时按 D8 校验（存在→无警告，人为改坏→警告继续）。源端 examples/python_sidecar/ 不放模型文件（保持只增 request/requirements 两文件的白名单口径），模型源取自本示例 assets/（白名单内）

## 5. 风险

- vcpkg applocal DLL 复制是否跟随新输出目录（sim/ext 移入 package/ 子目录后 SDL2.dll 等约 35 个 DLL 的解析）——实现轮必须从新路径实跑验证，不跟随则补复制规则
- uv 首次创建指定 python 版本可能需网络下载解释器（本机已有 uv 与 3.12 线索，风险低但离线环境会失败）
- rocore 若无控制台运行（双击启动），子进程 stdout 写入目标缺失——验收从终端跑，README 注明；不为此扩大范围
- Job Object 嵌套限制：若子进程自行再建 job 可能失败——实现轮验证 sim/ext/py 三子进程实际回收行为
- 共享 venv（同版本包间）依赖冲突：本批三包中仅 python_sidecar 为 python 型，实际无冲突，README 注明该限制
- 旧方案 §8 运行口径与示例 README 中 sim/ext 旧平铺路径将失效——T3 文档同步必须覆盖全部路径引用（含 CMakeLists 头注释 8-9 行）
- 工作区约 152 条并行改动，C1 比对须用开工快照逐文件裁定归属

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 包体系地基：CMake 输出改位 + request 源 + 解析校验 + --list

**路线：** 路线 1
**改动意图：** 把 sim/ext 两 exe 输出改位到 package/包名/（config/MSVC/vcpkg 复制随 TARGET_FILE_DIR 跟随，实现轮实跑验证 DLL 与 config 从新路径可解析）；源端仅入库两份 request.json；python_sidecar 配 request（type=python, entry=announce.py, python=3.12, requirements=requirements.txt）与空 requirements.txt，构建时复制三 py+两文件到 exe 旁 package/python_sidecar/；新增包管理头（file::get_executable_path 定位 package/、逐目录解析+结构校验 request.json、有效包名收集）；main.cpp 增 --list：扫描打印有效包名后即退出（不建窗不联网），package/ 不存在输出空且退出 0
**涉及范围：** examples/Robot Control/CMakeLists.txt（sim/ext 输出目录改位、三处 request/py 文件复制规则、头注释路径）、examples/Robot Control/package/sim_robot_node/request.json、package/ext_node_demo/request.json（新增）、examples/python_sidecar/request.json + requirements.txt（新增）、examples/Robot Control/src/package_manager.h（新增）、main.cpp（--list 接入）

**质量门：**

- [ ] cmake 配置+构建通过，产物齐：bin/配置/Robot Control/ 下有 rocore.exe、package/sim_robot_node/sim_robot_node.exe+request.json、package/ext_node_demo/ext_node_demo.exe+request.json、package/python_sidecar/ 三 py+request.json+requirements.txt
- [ ] rocore --list 恰好输出 3 个有效包名；缺 request/无效 request 的目录不列出；package/ 不存在时输出空且退出 0
- [ ] 无效判定逐项验证：坏 JSON、非对象、type 缺/错、entry 缺/非字符串、python 型缺 python 或 requirements 均判无效
- [ ] sim/ext 从 package/ 新路径手动启动仍读到 config（exe 旁 config 跟随复制），心跳/日志正常
- [ ] 本轮检查点已写（模板全字段）

### T2 · --run 启动器：exe/python/venv/链式/失败中止/生命周期

**路线：** 路线 1
**改动意图：** main.cpp 增 --run 包名：定位包（拒绝路径分隔符与 ..）→解析校验→递归展开 packages[]（声明序 DFS、子先父后、访问集环检测）→models 存在性校验（缺失仅警告）→逐包启动（exe=直接 CreateProcess，cwd=包目录，不接管句柄；python=确保 package/.venv/python-版本号（uv 创建）+按 requirements 幂等装依赖+venv python 启 entry）→全部成功才继续进 GUI；任一步失败则终止已启动子进程+非零退出+不建窗；全部子进程句柄登记，Job Object(KILL_ON_JOB_CLOSE) 优先、退出路径显式终止兜底；演示链：sim_robot_node 声明 packages 含 ext_node_demo。**追加（D10，用户 2026-11-29 17:2x 裁定）：python_sidecar request 增 models 声明 + CMake 复制 robot.stl 进包 models/**
**涉及范围：** examples/Robot Control/src/package_manager.h（启动器部分）、main.cpp（--run 接入、子进程登记与回收、退出路径）、CMakeLists（如需追加 communication 链接）

**质量门：**

- [ ] --run sim_robot_node：先起 ext_node_demo 再起 sim_robot_node，rocore 随后进 GUI；两节点心跳日志互通
- [ ] --run python_sidecar：首跑创建 package/.venv/python-3.12 并装依赖，announce.py 运行；二跑复用同 venv（不重建，日志/时间戳证据）
- [ ] 关 rocore（ESC/关窗）后全部子进程消失（前后进程清单证据）
- [ ] 失败中止四例：包名不存在/无效 request/entry 文件缺失/uv 创建失败模拟，均非零退出、不建窗、无残留子进程
- [ ] 临时自引用包触发环检测报错中止（验收后删除，不留存）
- [ ] models 缺失仅警告日志、启动继续
- [ ] 本轮检查点已写（模板全字段）

### T3 · 示例 README 与注释同步

**路线：** 路线 1
**改动意图：** README：产物表与运行命令改 package/ 新路径、CLI 表增 --list/--run、新增 request.json schema 节（字段/有效性判定/venv 路径/链式语义/生命周期/演示链声明）、python_sidecar 接入与测试口径、共享 venv 限制注明；CMakeLists 头注释路径行同步；旧方案文件不动
**涉及范围：** examples/Robot Control/README.md、CMakeLists.txt 头注释

**质量门：**

- [ ] README 覆盖：新路径、--list/--run 用法、schema 全字段、venv 创建/复用、链式与失败中止语义、子进程生命周期、python_sidecar 测试口径
- [ ] 示例内全部路径注释与实际产物一致（grep 旧平铺 sim/ext 路径残留为 0，旧方案文件除外——它属基线不动）
- [ ] 本轮检查点已写（模板全字段）

### T4 · 最终质量轮（只读整体验收）

**路线：** 路线 1
**改动意图：** 只读验收关口：Debug+Release 双口径全量构建、--list/--run 全证据复跑核验（三包拉起/venv 首跑二跑/链式顺序/回收/失败中止/环检测）、README↔实现一致、C1 白名单比对（开工快照逐文件）、基线零回退；输出通过/未通过及逐项问题
**涉及范围：** T1–T3 全部产出 + 证据

**质量门：**

- [ ] Debug 与 Release 构建通过且产物布局符合 D1
- [ ] C3 验收物逐项复核证据成立
- [ ] README/注释与实现一致
- [ ] diff ⊆ 白名单、基线 M/?? 零回退（逐文件比对）
- [ ] 最终检查点与结论已写；未通过则按 修复轮→修复审查轮→重跑本质量轮 闭环

### T5 · 3D 视图默认视角与地面坐标轴视觉修正（用户人工验收反馈，排队至移交后执行）

**路线：** 路线 1（T1–T4 谱系内追加任务，移交后由接续会话执行；T4 最终质量轮须覆盖本任务产出，若移交时 T5 未执行则 T4 顺延）
**改动意图：** 用户 2026-11-29 人工验收反馈两项：①中央 3D 视图默认角度不对——当前似仰头（从下往上），预期为高于地面的小角度俯视（俯角量级以参考截图与实现轮调定）；②地面坐标轴突出——除既有 X 轴、Y 轴颜色突出外，增加 Z 轴正半轴同款颜色突出，且地面网格/底面改为透明灰色以衬托三轴。只动视图渲染默认参数与绘制，不碰取点交互、orbit 拖拽行为与图层开关逻辑
**涉及范围：** examples/Robot Control/src/view/scene_view.h（默认相机位姿、坐标轴绘制、地面绘制；如有拆分的同目录文件按实现轮实际为准）

**质量门：**

- [ ] 默认进入 3D 视图为高于地面小角度俯视（非仰头）；截图存证 logs/
- [ ] X/Y/Z 正半轴三轴颜色均突出，地面为透明灰色衬托
- [ ] orbit 交互（拖拽旋转/缩放平移）与取点交互回归正常，--smoke 退出 0
- [ ] 本轮检查点已写（模板全字段）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-11-29T09:30:35.207Z] 父会话直接编辑方案文件追加 T5 任务节：用户 17:23 提出两项人工验收反馈（3D 默认视角仰头应改小角度俯视、地面加 Z 轴正半轴突出+透明灰地面），已确认「排队至移交后」执行，需把该任务写进方案作为接续会话的执行依据；同批已完成 D10（模型随包入库）与 T2 追加两处编辑后写预算耗尽。方案文件属父会话职责产物（任务画像与方案落盘本就是父会话动作），非实现代码；涉及路径仅 docs/compose/plans/2026-11-29-robot-control-package-launcher.md（白名单③）。对质量门影响：纯任务书增补，不改任何代码，T4 最终质量轮将覆盖 T5 产出。
- [2026-11-29T14:14:09.051Z] 收尾核验追加两条记录：①T5 实现轮改了 five_zone_ui.h:195 一行 View Settings 标签（0.785/0.785→0.200/-1.260）——方案 T5 涉及范围字面仅 scene_view.h，T5 质量轮裁定为可接受的范围微溢（白名单①内、零逻辑改动、防 UI 与实现不一致），T4 最终质量轮复核采纳；②T4 非阻塞遗留处置：README 终端验收句与本条台账已于收尾补记，Release 根目录旧平铺产物已清理，diag.i 属 rhi-debug 并行任务不碰。对质量门影响：无，T4 已判通过。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-062d375a33] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-062d375a33（本次 4 个文件，载体共 4 个）
