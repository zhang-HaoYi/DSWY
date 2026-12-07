# T3-camera-info-topic-质量轮

生成时间：2026-12-06T15:06:17.767Z
> 会话：s-44fa8b5bcb

## 本轮目标
T3 质量轮独立验收：config camera_info 键、app_config.h、realsense/stereo 两节点 1Hz 内参话题发布（方案 C4/C5 + T3 质量门），并裁定 T3 披露的 C5 冲突（默认 stride=8 实发 80×60 vs camera_info 报 640×480/stride=1）。

## 变更文件
- config/robot_control.json:24 新增 camera_info=/robot_control/camera_info 键
- src/app_config.h 新增 topic_camera_info 成员（:55）与 entries[] 条目（:164）
- realsense_camera_node.cpp 新增 CameraInfoSnapshot/info_k/advertise_typed<json>/1Hz 定时器/启动首发/RX 探针（:333-369,379,404-405,481-491,700-744）
- stereo_camera_node.cpp 对应新增（:397-406,416,441-442,766-786,803-805）

## 关键决策
（无）

## 验证方式与结果
全部回读原文、独立复跑：① 方案 C4/C5/T3 质量门与 STANDARDS §0/§1/§3/§7 原文回读（154 行方案+271 行 STANDARDS 全文）；② 四个变更文件回读：config/robot_control.json:24 camera_info 键；app_config.h:55 成员+:164 entries 条目（来源注释 :53-54）；realsense_camera_node.cpp 关键行亲读（:333 color_k 快照与 [intrinsics] 日志 :337-347 同源、:379 enable_multicast_discovery、:404-405 advertise_typed<json>、:700-733 payload 共 14 键=13 数据字段+stamp、:734 启动立即首发、:735-736 period1.0s 定时器）；stereo_camera_node.cpp（:397 info_calib 与 [calib] 日志同源、:404-405 按 (actual+stride-1)/stride 实算、:406 baseline、:416 discovery、:766-786 15 键且 stride=opt.stride 非硬编码、:803-805 首发+1Hz）；③ 独立构建（进程防抢占轮询归零后）cmake --build --target robot_control realsense_camera_node stereo_camera_node --config Release 全过，3 份 config 构建副本均含 camera_info 键；④ 实机独立复跑 realsense_camera_node --duration 4（D435i 109622072395 在位）EXIT=0：camera_info TX 22:50:47.541 与 22:50:48.556 严格 1Hz+启动首发，载荷 14 键齐全（fx=603.41 fy=603.42 cx=328.14 cy=234.23 w/h=640/480 stride=1 align=true unit=m max_range=8.0），组播 RX 探针实收同构 payload（含 stamp），[intrinsics] 日志 fx/cx 与 payload 同源；同一进程 depth 话题实发 {w:80,h:60}@10Hz、image {w:640,h:480}@5Hz——C5 冲突以运行证据坐实；⑤ stereo 复跑 exit1 无设备（见 issues）；⑥ §3 注释扫描：两相机 cpp 注释中 ** /反引号 / emoji 零命中（char** 命中均为代码非注释），app_config.h 仅 :7 历史行；§1 命名（topic_camera_info、CameraInfoSnapshot、info_k/info_calib 均合规，尾下划线偏差见裁定）；§7 逐条过；⑦ git status 全量核对：T3 仅碰 config/robot_control.json、src/app_config.h、realsense_camera_node.cpp、stereo_camera_node.cpp 四路径（两 cpp 为 3 期既有 ?? 新文件，改动经内容回读而非 git diff 归因），基线并行改动未触碰（C9）。

## 未完成项
（无）

## 遗留风险
- 若 T4 以默认 stride=8 启动 realsense：camera_info 的 stride/depth 尺寸字段对 80×60 depth 流为假，3D 门控换算若盲信该字段会错 8 倍——必须落实上面条件
- stereo 实机 camera_info 内容（baseline/实际 stride 口径）未经真机验证

## 下一步建议
（未填写）
