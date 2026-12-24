# T5-model-search-readme-overlay-实现轮

生成时间：2026-12-23T11:46:02.042Z
> 会话：s-ef1f6816eb

## 本轮目标
模型搜索页（search_cached 复用 + 详情魔搭 README 双级缓存渲染）+ 全局下载信息覆盖层（Ctrl+D 开、打开期间 10s 轮询 GET /api/task，搜索页只发下载指令不轮询，按 2026-12-23 用户裁定口径）

## 变更文件
- 新增 examples/灵枢/src/commands/readme_cache.h/.cpp：README 双级缓存纯逻辑层（readme_resolved 模板注入 fetcher，持久 config/model/<owner>/<name>/README.md -> %TEMP%/lingshu/readme/<key>.md -> 网络回写两级；readme_supported 判否字面量 llama；readme_read_file/readme_write_file 原子读写）
- 新增 examples/灵枢/src/ui/search_page_logic.h：搜索页纯逻辑头（parse_search_page_data 魔搭 models[]/llama releases[] 双分支解析、search_page_layout 三区版面切分与过小退化、search_page_route_key 三面板键位分发、search_human_size）
- 新增 examples/灵枢/src/ui/tui_page_model_search.cpp：页面静态自注册（focusable_=true），顶部 text_input 搜索行 + 左结果 list_view + 右详情（信息行/状态行/terminal_markdown_renderer）；搜索经 forward_command 走后端 search_cached（命中 %TEMP% 0 网络），选中变化自动 readme_resolved，Enter/i 发 install 并回显「下载已开始（task id），Ctrl+D 查看进度」，全文件无 /api/task 轮询
- 修改 examples/灵枢/src/ui/lingshu_tui_pages.h/.cpp：新增下载覆盖层（TuiOverlayState 单例、tui_overlay_route_key 开合滚动纯函数含 Ctrl+C 恒 ignore、tui_overlay_should_poll 10s 节流纯函数、tui_overlay_lines 快照到展示行纯函数含 UTF-8 截断、tui_overlay_handle_key、tui_overlay_draw 居中面板叠画）；tui_shell_reset 一并复位覆盖层
- 修改 examples/灵枢/src/ui/lingshu_tui.cpp：主循环接线——绘制后 poll_download_overlay（ctl_usable 取 Bearer -> forward_task GET /api/task，成败先落时间戳，仅打开且到间隔才发）与 tui_overlay_draw 叠画；按键先判 Ctrl+C 再 tui_overlay_handle_key（打开期间独占），覆盖层打开期间鼠标不透传
- 修改 include/UI/Terminal/control/markdown_renderer.h：修复中文按字节碎裂（render_inline_text 改 UTF-8 码点扫描+按显示宽度推进+draw_text_bounded 整段绘制，代码块逐行 draw_text_bounded）与段落越界（render_paragraph 增 top/bottom 行级裁剪，H1 装饰线按显示宽度），并整改触碰区域两处含排版标记的历史注释
- 修改 examples/灵枢/CMakeLists.txt：LINGSHU_SOURCES 追加 readme_cache.h/.cpp 与 search_page_logic.h、tui_page_model_search.cpp 四行（即时重读后最小靶向追加）
- 修改 tests/ling_shu/CMakeLists.txt：追加 test_lingshu_model_search 独立目标块（readme_cache.cpp + lingshu_tui_pages.cpp + SEARCH_CACHE + RUNTIME_PARAMS 源，DEPS parser file ui_terminal debug_test）+ 聚合依赖一行（即时重读后追加，未改既有行）
- 新增 tests/ling_shu/test_lingshu_model_search.cpp：19 个 DEBUG_TEST（版面切分/过小退化、双分支解析与损坏 JSON、键位分发矩阵、README 路径推导与持久/临时/网络两级回写/二次 0 fetch、llama 判否 0 fetch、搜索缓存二次 0 网络、覆盖层开合与 10s 节流状态机、tasks+running_models 渲染行与截断、markdown 中文按码点与上下界裁剪回归）
- 手册同步：docs/开发手册/examples/灵枢/tui.md（TOC、§2.2 覆盖层 API 行、§4 主循环轮询注、§6.1 Ctrl+D/Esc/滚动键位行、§9.1 新测试行与聚合措辞、新章 §11 T5 页面（版面键位/readme 双级缓存/覆盖层/人工验收）；顺带修复 T6 插入造成的 §9.3 末条孤立行归位）；docs/开发手册/ui/Terminal/control/markdown_renderer.md（§5.3 裁剪与 UTF-8、§5.4 按显示宽度、§8 两问答更新为已修复）；examples/灵枢/README.md（聚合测试清单补 test_lingshu_model_search、--TUI 行补 Ctrl+D 覆盖层）

## 关键决策
（无）

## 验证方式与结果
构建（Debug，构建前查活跃 cmake/ninja/cl/link/MSBuild 并等待退净）：ling_shu.exe、test_lingshu_model_search、test_lingshu_tui、test_lingshu_tui_pages、test_terminal_new_controls、test_canvas_diff 全部编译链接通过；ctest --test-dir build -C Debug -R lingshu 30/30 100% Passed（TUI 两例 test_lingshu_tui/test_lingshu_tui_pages Passed，含 T6/T7 新例），markdown 专项 3/3 Passed；C7 grep：T5 TUI 源 include 仅 UI/Terminal/**、标准库与本例自有头（search_page_logic.h 另含 parser/json/json_value.h 属 C10 纪律头），无 Window/declarative；C1 grep：无 LINGSHU_BUILD_UI 条件编译（仅注释提及）；STANDARDS 注释禁令自查触碰区域无排版标记/反引号/emoji；搜索页源文件 grep 无 forward_task（门：搜索页无 /api/task 轮询）

## 未完成项
- 搜索页「加载」动作未实现——按方案分工归 T6 Library 页（走既有 run 协议），搜索页本轮只做下载（install）
- readme 缓存无过期与失效入口（模型更新后需手动删两级缓存文件），已写入手册 tui.md §11.2 已知限制
- 真实控制台人工验收未跑（tui.md §11.4 清单：搜索/中文渲染/双级缓存断网/llama 无 readme/下载回显/覆盖层开停轮询），归用户或质量轮

## 遗留风险
- 与 T6/T7 并行构建争用：本轮两次遇 LNK1104（并行任务正在重链同一 .lib），等待进程退净后构建通过；后续任何轮构建前必须先查活跃构建进程
- 覆盖层轮询在主循环内同步执行，单次 GET 读超时 5000ms，打开覆盖层时最坏卡一帧约 5s（10s 节流内仅一次）
- readme 首次选中为同步网络抓取（每模型一生一次，双级缓存防风控），断网时详情显示 readme 不可用不崩页
- markdown_renderer 为库级共享头，行为变化（不再越界、中文修复）影响所有 Terminal markdown 使用方；既有 smoke 测试与新增回归均 Passed

## 下一步建议
等待质量轮独立复跑（不复用本实现轮证据）；与 T6/T7 核对两份共享文件（tests/ling_shu/CMakeLists.txt、tui.md）无互相覆盖；覆盖层与搜索页的真实控制台人工验收交用户
