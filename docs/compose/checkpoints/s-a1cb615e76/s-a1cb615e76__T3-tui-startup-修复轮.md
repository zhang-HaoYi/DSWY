# T3-tui-startup-修复轮

生成时间：2026-12-22T13:59:39.894Z
> 会话：s-a1cb615e76

## 本轮目标
修复 T3 质量轮三处问题：tui.md 类型名对齐源码、README 分册索引六角色、TuiContext 成员补尾下划线

## 变更文件
- docs/开发手册/examples/灵枢/tui.md:31/32/33/65 —— API 表与 §4 的 tui_context / tui_page_draw / tui_session_guard 改为源码实际类型名 TuiContext / TuiPageDraw / TuiSessionGuard（已回读 lingshu_tui.h:24/:30、lingshu_tui.cpp:46 核对）；:31 结构体签名同步成员新名 exe_dir_ / port_
- docs/开发手册/examples/灵枢/README.md:88 —— 分册索引「五角色接缝」改「六角色」（与 roles.md:1「六个角色」一致）
- examples/灵枢/src/ui/lingshu_tui.h:25-26 —— TuiContext 成员 exe_dir / port 补成员尾下划线（exe_dir_ / port_，STANDARDS §0 新文件全套遵守 §1.1）；lingshu_tui.cpp:88-89、:118-119 四处赋值/使用点同步（grep 确认调用面仅此两文件，tests 无引用）

## 关键决策
（无）

## 验证方式与结果
争用协议：构建前两次轮询 cmake/ninja/make/msbuild 进程至 IDLE 才开建；cmake --build build --config Release --target test_ling_shu ling_shu 退出码 0、零 error 行；ctest --test-dir build -C Release -R test_lingshu 25/25 Passed（含 test_lingshu_tui），0 failed，总时长 20.38s；grep 复核 tui.md 指定四行与源码无残留小写类型名/裸成员名

## 未完成项
- tui.md:43、:77 仍残留小写 tui_page_draw / tui_context —— 不在本轮点名的 31/32/33/65 四行内，按「只做这三项，不做顺手优化」未动，留 lead 裁定

## 遗留风险
（无）

## 下一步建议
等 lead 审阅本修复轮；若放行则进下一任务/收尾

---

# T3-tui-startup-修复轮

生成时间：2026-12-22T14:01:22.397Z
> 会话：s-a1cb615e76

## 本轮目标
补改：tui.md:43/:77 残留小写类型名（lead 裁定纳入同一缺陷类闭环）

## 变更文件
- docs/开发手册/examples/灵枢/tui.md:43 —— 「有注册页面 → 调 `tui_page_draw`」回读确认为对已注册绘制回调对象（源码 g_page_draw，类型 TuiPageDraw）的调用引用，属类型名 → 改 `TuiPageDraw`
- docs/开发手册/examples/灵枢/tui.md:77 —— 「…画布、`tui_context`（exe 目录 + 后端端口）与宽高交给它」回读确认为传给回调的上下文对象，属类型名 → 改 `TuiContext`；同行 `tui_set_page_draw` 为注册函数名（蛇形正确）保持不变
- 纯文档改动，无需重建；grep tui.md 确认 tui_context/tui_page_draw/tui_session_guard 零残留

## 关键决策
（无）

## 验证方式与结果
grep tui.md 三类小写类型名 0 命中；本轮补改不涉源码，沿用前次构建 ctest -R test_lingshu 25/25 Passed 证据

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
等 lead 审阅闭环
