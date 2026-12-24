# T8-foldoc-t8-p1-p4-root-docs-实现轮

生成时间：2026-12-24T08:40:17.236Z
> 会话：s-31085c01b8

## 本轮目标
补齐灵枢专项 TUI 构造收尾待办 P1–P4 根文档与示例 README 补记；只改文档，不碰源码/测试/手册分册、examples/灵枢/ui参考/，不 git add/commit，不删文件。

## 变更文件
- README.md：顶部更新日期 2026-12-22→2026-12-24（版本 1.14.35 不变）；第 10 行增灵枢专项 TUI 构造与模型参数分目录对外摘要并链 examples/灵枢/README.md 与 CHANGELOG 2026-12-24 条目；示例表灵枢行补五页终端 TUI 与鼠标/每模型参数分目录/量化变体。
- CHANGELOG.md：新增顶部 [Unreleased] - 2026-12-24 条目（31 行 ≤120），含方案与检查点载体链接、C1–C10、用户三条裁定原话与人工验收七项原话逐字保留、Added/T1–T7+T9+T10A/B/C 交付、Changed/Fixed、验证（灵枢 ctest 31/31、test_terminal_control_mouse 8/8、ui/Terminal 库鼠标反哺、C1–C10、STANDARDS §7 十项、手册 202 链接零死链）、范围偏差（LINGSHU_BUILD_UI=ON 全量树未建、gate_on/gate_off 门禁代替）、挂账（对话界面第 5 项待用户补充、真机验收、test_terminal_list_view 历史 LNK2019、10 条额外手册历史死链、POSIX enable_raw_mode 恒 false、覆盖层最坏卡帧约 5s、VT 鼠标 ssh/ConPTY 未实测、task_api.rolling_retention 既有竞态、变体缓存无失效入口）。
- CONTEXT.md：新增顶部更新日期 2026-12-24 并把版本核对日期同步 2026-12-24；活跃方向改为灵枢 TUI 已完成+P1–P4 补记完成（摘要级）；里程碑表新增 2026-12-24 完成行（阶段+状态+一句话要点，详载归 CHANGELOG）；当前状态已知问题行与「已知问题/未修」新增灵枢 TUI 挂账条目，口径与 CHANGELOG 一致。
- examples/灵枢/README.md：按 tests/ling_shu/CMakeLists.txt（31 个 CTest + 夹具）与 tests/ui/CMakeLists.txt 核对并补齐 test_lingshu_model_config、test_lingshu_tui_settings、test_lingshu_variants 及库侧 test_terminal_ctrl_keys/mouse/layout/control_mouse；--TUI 命令矩阵与「已知边界」补五页鼠标、库控件反哺、Ctrl+D 覆盖层背景填充、设置页靠齐 LM Studio、搜索页量化变体与第 5 项挂账；§12 目录结构补 model_variants 与 tui_page_* 说明。

## 关键决策
- 三处顶部版本指针统一 1.14.35 / 2026-12-24：按 STANDARDS §9.2「正文均为 [Unreleased] 时顶部更新日期取最新 [Unreleased] 条目日期」，不沿用旧 2026-12-22，未升号（权威值 cmake/Variables.cmake MYLIB_VERSION=1.14.35）。
- 遵循 §9.1「详载唯一源」：完整流水/验收台账/挂账明细只进 CHANGELOG；CONTEXT 仅状态与进行中/已知问题摘要；README 仅对外可见交付摘要与链接。
- 用户裁定与人工验收七项原话逐字保留在 CHANGELOG 2026-12-24 条目；第 5 项「对话界面，有些问题，后续在说」在 CHANGELOG/CONTEXT/examples README 三处一致记为挂账待用户补充，未自行发挥。
- T10 检查点位于仓库外 %TEMP%，以行内代码路径记录不建仓库内链接；仓库内链接统一指向存在的方案与 docs/compose/checkpoints/s-a1cb615e76/ 载体文件。

## 验证方式与结果
版本指针一致性：README.md:5-6、CHANGELOG.md:5-6、CONTEXT.md:5,11 均为 1.14.35 / 2026-12-24，与 cmake/Variables.cmake MYLIB_VERSION=1.14.35 一致。,体量约束（§9.3）：CHANGELOG 2026-12-24 单条目 31 行 ≤120；README 665 行 ≤2000；CONTEXT 242 行 ≤600，单格未超 4000 字符增量。,链接检查：四份文档全部 239 条仓库内 markdown 链接解析（含新增方案、载体、手册、测试与示例链接），0 死链；docs/compose/checkpoints/s-a1cb615e76/（32 项）与方案文件存在性已核。,边界核验：git status --short -- 四文档仅 4 个 M，git diff --cached 空（未 git add/commit）；未修改源码/测试/手册分册/examples/灵枢/ui参考/，未触碰用户并行路径；CONTEXT.md 首次 edit 遇 Win32 1175 瞬时冲突后单条重试成功，无部分写入残留。,STANDARDS §7 第 10 项与 §9.2/§9.3 自查通过。

## 未完成项
- 本轮 P1–P4 文档补记已完成；无本轮未完成文档项。
- 沿袭挂账（非本轮引入）：对话界面问题待用户补充具体现象；真机控制台鼠标/视觉与真实魔搭网络人工目视验收；LINGSHU_BUILD_UI=ON 全量独立树未建（用户裁定「不要全量构建，只构建你更改过的测试内容」，gate_on/gate_off 门禁代替）；test_terminal_list_view 历史 LNK2019、10 条额外手册历史死链、POSIX enable_raw_mode 恒 false、覆盖层 10s 轮询最坏卡帧约 5s、VT 鼠标 ssh/ConPTY 未实测、变体缓存无失效入口。

## 遗留风险
- test_lingshu_task_api.rolling_retention 既有线程完成顺序竞态偶发 30/31，易被误判为新回归（非本轮改动）。
- 用户并行改动持续推进（HEAD 曾由外部任务推进），后续提交须严格只暂存本任务四文档路径。
- 对话界面第 5 项挂账须等用户补充后再评估，不得在后续轮次自行扩大 Chat 业务改动。

## 下一步建议
交父会话复核四文档 diff 并决定是否提交；如需结案可走 finalize。真机人工验收与对话界面问题继续挂用户侧，后续如有补充另立任务。
