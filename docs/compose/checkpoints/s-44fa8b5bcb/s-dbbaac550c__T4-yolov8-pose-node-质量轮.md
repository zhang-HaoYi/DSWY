# T4-yolov8-pose-node-质量轮

生成时间：2026-12-07T13:46:17.731Z
> 会话：s-dbbaac550c

## 本轮目标
T4 只读质量轮独立验收 yolov8-pose python 节点（node_main.py 及对接），逐条判定 A–G 并记行号证据，回传父会话；不改任何源码/配置。

## 变更文件
- （只读轮，未修改任何源码/配置/计划文件；唯一写入为本检查点）

## 关键决策
- 总体结论：不通过（BLOCKER=source 协议不匹配致启动即崩）
- A 通过
- B 通过
- C 通过
- D 可接受（带条件）
- E 通过
- F 通过
- G 通过

## 验证方式与结果
回读原文独立判定（未采信实现轮自述）：方案/C3-C8、STANDARDS.md 全文(271行)、T3 质量轮检查点、node_main.py 全文(573行)、realtime.py 关键段(139-189/218-263/1062-1166/1259-1683)、src/ 7个py、_bootstrap.py、C++ fragment_codec.h/.cpp、目录与权重、requirements.txt。逐条结论：A 通过（_on_depth L348-353 载荷 w/h 权威；_try_pair L395-402 内参按 camera_info w/h 比例 sx=iw/cam_w、sy=ih/cam_h 换算到彩色像素系，不读 stride；L406-407 depth NEAREST resize 到彩色系；L403-404/L408-419 内参缺失→None→depth3d 回退 2D；depth_scale=1.0 米制）；B 通过（MLFG_FMT >IBBIIHHIIIH=32B 字段顺序与 C++ fragment_codec.h:113-125/encode L96-109 逐字节一致；magic 0x4D4C4647=L49 对 h:58；FNV 初值2166136261/质数16777619/掩码=L64-70 对 cpp:82-90；CRC32 zlib=L287 对 cpp:73-80；(topic_hash,msg_seq) L290、500ms L54、16MB L53、1368B L52 对 h:72/74/76；轻微：L65 docstring 称去前导斜杠但代码未 strip，因 topic 本身无斜杠故哈希一致；Python 额外校验 version==1 属更严无害）；C 通过（node 不重造协议，L150-166 monkeypatch rt.build_tracks_header/line；realtime L1416-1424 用全局名调用故补丁生效；hdr=rtv2.0/c[]/w[]/crop_id/3D(x前y右z下,m)/veto短码均出自 realtime.py:139-189，单一来源零字段漂移）；D 可接受（带条件，见 risks）；E 通过（STANDARDS §3.2/§3.3 L121-137 仅约束 .h/.hpp/.cpp 注释，node_main.py 为 .py 不受限，未过度整改；requirements.txt 无 pyside6/pyrealsense2）；F 通过（顶层仅 configs/runs/src/third_party + 5文件，无 train/labeler/scripts/data/docs/logs；best.pt(L runs/2026-11-90/weights)、best.onnx(export/) 在位）；G 通过（L58 ROBOT_CONTROL_CAM_PORT 可配 8898；image_rate_hz 默认5Hz限帧在 realsense_camera_node.cpp:86/660 已回读；首跑依赖阻塞为 C7 已接受风险）。关键独立发现（不通过主因）：运行期致命不匹配——run_frame_loop 在 realtime.py:1571 无条件调用 source.__enter__()、:1649 调用 source.__exit__()，其 FrameSource 协议见 realtime.py:496-501；但 node_main.py:541/543 直接传入的 MulticastFrameSource(类 L169)仅定义 start()(L197)/stop()(L214)，无 __enter__/__exit__（全文件 grep 无定义）。L1571 的 try 仅 except RealtimeError(L1572)，AttributeError 不被捕获→穿透 finally(L1638-1659)→main try/finally(L542-560)→__main__ except BaseException(L570-572)→exit 1，节点启动即崩、零帧可读。静态确定性结论；未做 import 探针因 _bootstrap.ensure_ultralytics_config_dir()(L34/L107-137)会 mkdir，违反只读不建文件约束。

## 未完成项
- 阻断项（必须修复，否则 T4 不通过）：MulticastFrameSource 需补 __enter__/__exit__ 委托 start()/stop()（或包装成 realtime.FrameSource），使 source.__enter__()(realtime.py:1571) 可用
- 只读轮无法验证：构建/单元测试/运行级（T5 负责）——run_frame_loop 全流程实跑、MLFG 实收重组、rtv2.0 POST 实发、相机实机配对与 3D 门控
- FNV docstring(node_main.py:65)与实际未strip前导斜杠的表述不一致（功能无碍，建议正字）
- C++ 侧 camera_info 具体 topic 串是否恰为 robot_control/depth、robot_control/image_realsense 需运行确认（哈希一致性前提）

## 遗留风险
- 【致命】node_main.py:541/543 直传无上下文管理协议的 MulticastFrameSource 给 realtime.py:1571 source.__enter__()→AttributeError→exit 1，节点完全不可用
- D 条件：monkeypatch 全模块 rt.build_tracks_header/line(L165-166) 影响同进程其它 realtime 消费者且重复 install 会双重发布（当前仅调用一次 L540，故可接受）；publisher.publish 同步 HTTP 嵌入构建函数，慢订阅者可能拖累流水线——建议未来改为向 run_frame_loop 显式注入 publish 回调
- 首跑 torch2.9.1+cu128 走 aliyun/tsinghua 镜像大包下载阻塞（C7 已接受）
- camera_info HTTP 8898 端口冲突风险（L58 已可配，须外部正确设 ROBOT_CONTROL_CAM_PORT）

## 下一步建议
父会话：T4 判不通过，主因运行期 source 协议 fatal mismatch（node_main.py:169/197/214 vs realtime.py:1571/1649/496-501），须实现轮修复后复验。修复最小改法：在 MulticastFrameSource 增 def __enter__(self): self.start(); return self 与 def __exit__(self,*a): self.stop()。A/B/C/E/F/G 均通过，B 的 FNV docstring 与 D 的显式注入为可选加固。T5 补构建/单元/运行级验证，并实机确认 camera_info topic 串与 MLFG 同构、rtv2.0 实发。
