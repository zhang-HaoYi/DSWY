# T10C-t10c-quant-variants-实现轮

生成时间：2026-12-24T08:02:48.047Z
> 会话：s-31085c01b8

## 本轮目标
实现灵枢 TUI 人工验收第 7 项：模型下载处提供同一发布者/同一仓库的其他量化变体（q4、全量 F16 等），保持 C1/C5/C6/C7/C9 与 T10A/T10B 成果兼容。

## 变更文件
- examples/灵枢/src/model_scope/model_variants.h（新增）：ModelVariant、is_gguf_path、is_safe_repo_path、quant_tag_from_path、variant_display_label、variants_from_files、narrow_install_variant 纯逻辑。
- examples/灵枢/src/commands/command_router.h/.cpp：do_variants 与 route_command('variants')；do_install 可选第二参数校验、收窄与 data.variant。
- examples/灵枢/src/ui/search_page_logic.h：VariantListData、parse_variants_data、format_variant_line、install_command_args；SearchPane::variants 与 SearchPageAction 扩展、search_page_route_key 增 has_variants 默认参数；变体区几何与 search_page_hit_test 增 variant_rows/variant_scroll 默认参数。
- examples/灵枢/src/ui/tui_page_model_search.cpp：SearchPageState 变体缓存/选择/滚动/悬浮状态；load_variants（llama 分支不显示）；Download Options 纯终端绘制；键鼠命中与下载载荷组装；README 与 T10A 鼠标行为保留。
- tests/ling_shu/test_lingshu_variants.cpp（新增，10 个 DEBUG_TEST）+ tests/ling_shu/CMakeLists.txt（注册 CTest test_lingshu_variants 并挂 test_ling_shu）。
- docs/开发手册/examples/灵枢/tui.md（§9.1、§11.1、§11.4、§11.5）、commands.md（七命令与 install 第二参数）、model_scope.md（量化变体口径与缓存）、frontend.md（§3.4 T10C 协议）同轮同步。

## 关键决策
- 后端沿用 /api/command 增加只读子命令 variants [repo_id]（不新增端点、不改 6 个 CLI 业务命令与开关矩阵），返回 {repo_id, variants:[{path,size,quant}]}，path/size 保留魔搭原值，quant 用长标签优先解析，按体积升序、未知体积末尾；llama 字面量显式拒绝。
- 变体清单双层缓存（C6）：后端复用 search_cache_read/write 落 %TEMP%/lingshu/variants/<search_cache_key(repo_id)>.json，前端 SearchPageState::variants_cache_ 按 repo_id 缓存；命中 0 网络，损坏缓存按 miss 重取。
- do_install 接受可选第二参数 variant_path；在 filter_install_files 后经纯函数 narrow_install_variant 收窄到该 .gguf + 根级 1MB 元数据小文件，非法路径先形态校验、不存在立即报错且不进入下载/进度上报；不传第二参数与既有行为逐分支等价，结果 data 仅在带变体时追加 variant 字段。
- 搜索页详情列在信息行/状态行与 README 之间插入 Download Options 区块（最多 6 行含标题、至少留 3 行 README）；detail_markdown_rect 保持 T10A 口径不变，新增 detail_variant_rows/detail_variants_rect/detail_readme_rect 与 search_page_hit_test 两个默认参数（默认 0 与 T10A 逐分支等价）。
- 键位：SearchPane 增 variants 第四面板（Tab 在无变体时跳过），变体列 ↑↓/PgUp/PgDn/Home/End 切选择、Enter/i 下载；detail 面板 v 聚焦变体列、[ / ] 切变体；Esc/Tab/Ctrl 码页/鼠标折键/数字 1-5 恒交回外壳。
- 下载载荷由纯函数 install_command_args(target, selected_path) 组装 {target} 或 {target, variant_path}；搜索页仍只按 install 响应回显「下载已开始（…，task …），Ctrl+D 查看进度」，无 /api/task 轮询。

## 验证方式与结果
构建前 Get-CimInstance Win32_Process 查无 cmake/ninja/make/cl/link/MSBuild；未做全量构建。,定向构建：cmake --build build --target test_lingshu_variants ling_shu --config Debug（exit 0）；补构建 test_lingshu_model_search（exit 0）；加 llama 分支守卫后定向重建 ling_shu（exit 0）。,ctest --test-dir build -C Debug -R lingshu --output-on-failure：31/31 全绿（含 test_lingshu_variants 10 用例、T10A test_lingshu_model_search / test_lingshu_tui_pages、T10B test_lingshu_tui_settings / test_lingshu_tui_pages）。,test_lingshu_variants.exe 直跑：10 tests ran / 10 PASSED。,STANDARDS §3.2 注释禁令扫描（豁免 Doxygen 开行）：变更 6 源文件 0 违规；C7 include 面仅 UI/Terminal/** 与本例自有头，无 Window/declarative；C9 命名/测试/手册/自查齐备；未碰 examples/灵枢/ui参考/、根 README/CHANGELOG/CONTEXT，未 git add/commit。

## 未完成项
- 真实控制台手工验收（T10C 新验收行）需用户在有魔搭网络环境执行：Download Options 展示、键鼠切换、Ctrl+D 进度与断网缓存复开。

## 遗留风险
- 量化标签仅按 .gguf 文件名后缀与常见模式解析，不读 GGUF 内部元数据；非常规命名会归为「全量」展示，但原始 path/size 与下载行为不受影响。
- 变体清单缓存无过期/失效入口，魔搭仓库新增或删除变体后需删除 %TEMP%/lingshu/variants/<键>.json 重取（与 README 缓存已知限制同口径）。
- install 经 /api/command 投递时仍由 role_server 先返回 task_id 再在任务线程执行 do_install；非法或不存在的 variant_path 不会产生下载与进度文件，但任务记录会标记失败（受既有异步任务架构约束）。

## 下一步建议
交父会话做质量轮独立复跑与人工验收挂表；主代理决定后续是否处理第 1/2/3/4/6 项（第 5 项用户说后续再说）。
