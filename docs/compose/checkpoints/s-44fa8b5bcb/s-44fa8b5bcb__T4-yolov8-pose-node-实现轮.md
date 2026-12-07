# T4-yolov8-pose-node-实现轮

生成时间：2026-12-06T15:20:25.458Z
> 会话：s-44fa8b5bcb

## 本轮目标
创建 node_main.py 与 requirements.txt，复制源工程最小集到 yolov8-pose 包，完成组播收流+camera_info 订阅+管线复用+rtv2.0 发布+opencv 窗口的实现，并在 23:20 看门狗前落盘真实进度

## 变更文件
- 复制源工程最小集到 examples/Robot Control Python Node/yolov8-pose/（原样复制不改）：third_party/ultralytics 350 文件（含 utils/loss.py 本地差异版）、src/ 7 个 py（_bootstrap/keypoint_schema/io_schema/postprocess/safety/temporal/depth3d）、infer.py、realtime.py、configs/safety.yaml+export.yaml+configs/ultralytics/、runs/2026-11-90/weights/best.pt（6492893B）与 runs/2026-11-90/export/best.onnx（12638370B）
- 新建 examples/Robot Control Python Node/yolov8-pose/node_main.py（约 560 行）：MLFG 32B 大端头解析（FNV-1a 与 C++ fragment_codec.cpp 同口径、逐片 zlib CRC32、(topic_hash,msg_seq) 重组、500ms 整消息超时、16MB/32 槽上限、1368B 分片上限）、depth/image 小端载荷解析与图像到达配对、camera_info 路径 B（ThreadingHTTPServer 0.0.0.0:8898 + master /sub/register 5s 心跳 + 收 /msg/robot_control/camera_info 缓存内参）、3D 门控换算（深度权威尺寸取 depth_msg 载荷 w/h，按 camera_info width/height 比例换算到彩色像素系 nearest 放大，内参同比例缩放，depth_scale=1.0 米制，拿不到内参整帧回退 2D）、复用 realtime.py run_frame_loop 全管线（LetterBox 640、七步后处理、window_frames 时序、ProtectedCropTracker、cv2 窗口 q/ESC 与异常降级）、rtv2.0 发布走路径 A（GET /sub/list → POST /msg/robot_control/rtv2_tracks，经 build_tracks_header/build_tracks_line 挂钩发布，协议组装保持 realtime 单一来源）、首帧预热与 5s 收流统计打印、异常 traceback 后非零退出
- 定稿 requirements.txt：--find-links https://mirrors.aliyun.com/pytorch-wheels/cu128/ + --extra-index-url 清华镜像，torch==2.9.1+cu128、torchvision==0.24.1+cu128、ultralytics==8.4.99、onnx==1.23.2、onnxruntime==1.31.1、opencv-python==5.0.0.93、pyyaml==6.0.3、numpy==2.5.4、pillow==13.0.0（无 pyside6、无 pyrealsense2）
- 落实 lead 质量轮口径（m00159）：3D 门控不盲信 stride=1，深度尺寸以 depth_msg 载荷为准并按 camera_info 比例换算（写入 node_main.py _try_pair）；--stride 1 为端到端验证口径，留待下一轮验证时执行

## 关键决策
（无）

## 验证方式与结果
文件级证据（本轮实际执行）：复制后目标树核对 configs 5 文件、src 7 文件、third_party 350 文件、runs 2 权重文件（best.pt 6492893B / best.onnx 12638370B）、infer.py、realtime.py、node_main.py、requirements.txt、request.json 均在位。未执行（23:20 看门狗到时，如实分级为未验证）：构建级（cmake --build build --target robot_control 未跑，复制产物未落 package/yolov8-pose/）、单元级（python 导入链、合成图前向、MLFG 重组未实跑）、运行级（rocore --run、真机收流、camera_info 缓存、opencv 窗口、rtv2.0 发布均未验证）

## 未完成项
- 构建：cmake --build build --target robot_control --config Release 未跑（看门狗到时），package/yolov8-pose/ 复制产物未确认
- 单元级验证：import 链（_bootstrap→ultralytics）、合成图推理前向、MLFG 分片重组与 CRC 用例未执行
- requirements.txt 的 --find-links/--extra-index-url 行在 rocore 的 uv pip install -r 下的兼容性未实测（失败即 failfast）
- 运行级端到端：rocore --run yolov8-pose、真机组播收流、camera_info 缓存、推理帧率、opencv 窗口、rtv2.0 发布订阅链均未验证；realsense 需带 --stride 1 启动（lead m00159）
- STANDARDS §7 逐条自查未在本轮末尾复跑（新文件按最严口径写：注释无反引号/加粗/emoji/分隔线，待质量轮复核）

## 遗留风险
- uv pip install -r 对 requirements 文件内 --find-links/--extra-index-url 的支持若不成立，装依赖会 failfast（届时改为启动前安装口径，需用户/lead 裁决）
- camera_info HTTP 固定 8898 端口，若与并行会话的 sidecar 冲突则 3D 门控整体回退 2D（可用 ROBOT_CONTROL_CAM_PORT 环境变量改）
- 图像 5Hz（C++ image_rate_hz 默认）配对即帧率上限，端到端 fps 预期约 5，非 realtime 实机 30fps 口径
- publish 挂钩改写 realtime.build_tracks_header/build_tracks_line 为运行期猴子补丁，若后续质量轮要求零侵入需改为显式注入
- stereo 内参未真机验证——按 lead 指示不依赖 stereo，无影响

## 下一步建议
下一轮先查活跃 cmake/ninja/msbuild 进程后跑构建确认复制产物，再手动 venv 验证导入链与合成图前向，最后 rocore --run yolov8-pose 端到端（realsense 以 --stride 1 启动），补齐运行级证据并更新本检查点
