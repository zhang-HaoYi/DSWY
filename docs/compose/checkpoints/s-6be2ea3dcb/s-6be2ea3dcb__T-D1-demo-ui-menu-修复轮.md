# T-D1-demo-ui-menu-修复轮

生成时间：2026-11-20T10:50:53.672Z
> 会话：s-6be2ea3dcb

## 本轮目标
修掉 D1 质量轮两条非阻塞小项：①demo.md §3.1 说清「上次配置 vs 出厂缺省」；②V3 向导显式路径改为问完模型路径即校验（复用同一份解析）。本轮不构建。

## 变更文件
- examples/yolov8_demo/run_yolov8.cpp:2443-2554 新增共享解析层——struct V3DemoAssets + v3_resolve_demo_assets（把原先内联在 run_v3_demo 里的显式目录/*.onnx 归一逻辑原样搬出，成为唯一一份路径解析）+ v3_path_readable（读打开判可读）+ v3_demo_asset_problem（显式路径可用性检查：不存在/不是文件或目录/不可读/目录内定位不到 *.onnx）。run_v3_demo 与菜单②调同一支，故校验不是第二套解析。
- examples/yolov8_demo/run_yolov8.cpp:2573-2579 run_v3_demo 原 70 行内联归一块改为调用 v3_resolve_demo_assets 并取 const 引用（asset_model/asset_dir/asset_onnx/explicit_assets），装配分支与既有报错文案一字未改（CLI --model 行为不变）。
- examples/yolov8_demo/run_yolov8.cpp:3210-3236 菜单②改为「问完模型路径即校验」：最多 3 次输入，显式路径不可用时 LOG_WARN 打印具体原因并允许重输，直接回车=回退缺省 res/models；3 次都不可用自动回退缺省；只对 explicit 形态拦截（目录名形态仍交给 run_v3_demo 的 ModelManager）。提示词文本与首次缺省 seed 保持原样，正常路径的交互序列与管道回归输入不变。
- examples/yolov8_demo/run_yolov8.cpp:3063-3065 D1 段头注释补一句：②的显式路径问完即校验、连续 3 次不可用回退缺省，不再等到 ④–⑦ 之后。
- docs/开发手册/ai/neural_network/v3/demo.md:90 前端模型路径行补「显式路径问完这一项就当场校验」的行为说明（不存在/不可读/定位不到 *.onnx ⇒ 打印原因并允许重输，回车回退缺省，连续 3 次回退）。
- docs/开发手册/ai/neural_network/v3/demo.md:97 新增「缺省值来源（上次配置 vs 出厂缺省）」段：帧数/线程预算/conf 阈值第二次进入取上次运行配置（进程内持久化 g_v3_menu_opt，首次进入或 g_v3_menu_configured==false 才用出厂 1/4/0.25）；前端模型路径与输出目录不记忆上次输入；模型来源/后处理形态是编号菜单，上次选择仅 [已选] 标注。
- docs/开发手册/ai/neural_network/v3/demo.md 同步因代码位移而漂的锚点：2443→2556（两处）、2465→2575、2876→2923、2893→2940、2940→2987、2978→3025，并新增 g_v3_menu_opt→3068；:99 段落措辞由「在 run_v3_demo 内归一」改为「调 v3_resolve_demo_assets 归一（菜单②的提前校验同一支）」。

## 关键决策
（无）

## 验证方式与结果
静态自查（按要求未构建，编译由父会话补）：(1) git diff 逐 hunk 复核两文件——仅这两处主题改动；新增行里只有两条 LOG_WARN（前端模型路径不可用 / 连续 3 次回退缺省）与段头注释，无 std::cout/printf/TODO 调试残留（该文件 4 处 snprintf 为既有渲染代码，HEAD 同款），无注释掉的分支，无 #if 0。(2) 未新增 include：<fstream>、<filesystem> 文件头既有；filesystem 的 ec 重载与 ifstream(path) 在 C++20（cmake/Variables.cmake:20 MYLIB_CXX_STANDARD=20）可用。(3) 变量使用核对：asset_model/asset_dir/asset_onnx/explicit_assets 在 run_v3_demo 内此后只读（grep 无再赋值），const 引用安全；V3DemoAssets/v3_resolve_demo_assets/v3_demo_asset_problem/v3_path_readable 均先定义后使用且都有调用点。(4) 锚点：check_anchors.ps1 -Md demo.md → SCALE=32 OK=32 MISMATCH=0 NOTFOUND=0 EMPTY=0 VERDICT=PASS（6 处漂移锚点已按新行号改正）。(5) 顺带只读核 postprocess.md（不可写范围）：170/170 PASS——其 :2443 仍命中（现落在新增解析层注释、仍出现 run_v3_demo；真正定义已移到 2556，父会话可择机改 2556 更精确）。(6) 管道回归输入序列（"3","1","yolov8n-office","1","1","4","0.25","-","0"）在有效路径下首次即接受，提问次数与提示文案不变。

## 未完成项
- 构建验证（父会话执行；另有 T10.0 探针子代理占用同一 build 树，故本轮不构建）
- 管道回归 + 显式坏路径负例实测（父会话执行）

## 遗留风险
（无）

## 下一步建议
待父会话构建 + 管道回归：编 run_yolov8 目标确认零警告零报错；跑 §3.1 两条自检（管道菜单路径 vs 等价 --v3 CLI）比对 plan_hash/校验和；建议补一个负例管道（显式不存在目录应「当场提示 + 允许重输」，而非问完 4 项才失败）。另：postprocess.md:2443 若求精确可改 2556（不在本轮可写范围）。
