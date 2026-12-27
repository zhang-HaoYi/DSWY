# MyLib 测试目录

本目录按功能模块分目录组织所有测试程序，使用 `debug::test` 框架统一运行。

## 目录结构

```
tests/
├── CMakeLists.txt        # 顶层配置：共享辅助函数 + 按模块引入子目录
├── ai/                   # AI 网络/GPU/卷积/YOLOv8/训练/DAG/模型保存测试
│   └── CMakeLists.txt    # test_ai 聚合目标
├── message/              # 消息系统测试
├── runtime/              # 运行时/线程池/内存池测试
├── network/              # 网络库测试
├── communication/        # 通信模块测试（adb/python/ffmpeg/docker 等）
├── parser/               # 解析器测试
├── ui/                   # UI 模块测试（终端 UI + Window UI + HTML 布局）
├── rhi/                  # RHI 渲染后端/WebUI 测试
├── cv/                   # 计算机视觉测试
├── mycloud/              # my-cloud 私有云系统测试
├── config/               # config 模块测试（test_config）
├── core/                 # 基础模块测试（argparse 等）
├── id/                   # id 模块测试（test_id）
├── file/                 # file 模块测试（test_file）
├── misc/                 # 独立测试
└── <Release|Debug>/      # 输出目录
    └── tests/<cfg>/<主分支>[/<子分支>]/
```

## 编译方式

项目使用 CMake + Visual Studio 生成器（多配置）。测试由 `MYLIB_BUILD_TESTS=ON` 控制。

### 一键编译 AI 模块全部测试

```bash
cmake --build build --config Release --target test_ai
```

`test_ai` 是 AI 模块的统一聚合目标，会编译 `tests/ai` 目录下的全部测试程序。

### 按测试名称选择性编译单个测试

```bash
# 仅编译单个测试（其余测试目标不参与构建）
cmake --build build --config Release --target test_yolov8
cmake --build build --config Release --target test_model_save
cmake --build build --config Release --target test_message_basic
```

通过 `--target <测试目标名>` 即可实现指定测试名称的单独编译。

### 编译其他模块测试

其他模块的测试目标同样以目标名编译：

```bash
cmake --build build --config Release --target test_message   # message 模块总编译目标
cmake --build build --config Release --target test_runtime   # runtime 模块总编译目标
cmake --build build --config Release --target test_id        # id 模块总编译目标
cmake --build build --config Release --target test_file      # file 模块总编译目标
cmake --build build --config Release --target test_parser    # parser 模块总编译目标
cmake --build build --config Release --target test_network   # network 模块总编译目标
cmake --build build --config Release --target test_communication # communication 模块总编译目标
cmake --build build --config Release --target test_config    # config 模块总编译目标
```

## 输出路径

所有测试可执行程序统一输出至 `build/tests/<Release|Debug>/<主分支>[/<子分支>]/`（STANDARDS §4.5）：

- AI 模块测试 → `build/tests/<Release|Debug>/ai/`
- 消息系统测试 → `build/tests/<Release|Debug>/message/`
- 网络/解析/通信/配置模块测试 → `build/tests/<Release|Debug>/network|parser|communication|config/`
- 其他模块依此类推

各模块的输出目录在对应模块的 `CMakeLists.txt` 中通过
`CMAKE_RUNTIME_OUTPUT_DIRECTORY` 统一设置。

## 运行测试

```bash
# 使用 CTest 运行全部测试
cd build
ctest

# 或直接运行单个测试程序
./tests/release/ai/test_yolov8.exe --rhi_dx
./tests/release/runtime/test_runtime_integration.exe
```

## 常用测试说明

### test_yolov8 - YOLOv8 GPU 训练完整测试

测试 YOLOv8 模块的 GPU 训练能力，包括 NDJSON 数据加载、多后端训练、损失曲线生成、可视化。

**用法**：
```bash
test_yolov8 [--cpu] [--rhi_gl] [--rhi_dx] [ndjson_path]
```

### test_yolov8_backward_check - YOLOv8 反向传播轻量验证

从 `test_yolov8` 中拆分出的轻量反向传播验证程序，不依赖数据集和 RHI/GPU 后端。

**用法**：
```bash
test_yolov8_backward_check [yaml_path]
```

### test_model_save - 模型保存格式独立测试

YAML 加载 + `.pt`/`.json` 保存验证。

### test_dx12_buffer_pool - DX12 显存缓冲池测试

验证 DX12 缓冲池三要素：acquire→release→retire→acquire 复用同一 buffer；release 未 retire 不得复用；多尺寸各归各组。

### test_rhi_buffer_pool - RHI 显存缓冲池测试（OpenGL）

验证 GL 缓冲池三要素：acquire→release→retire→acquire 复用；release 未 retire 不得复用；多尺寸各归各桶。

### test_cv_camera_interpolation / test_cv_camera_upscale - 实时相机 GPU demo（交互式）

两个交互式 GUI demo，**需摄像头硬件**，主要用于手动运行观察 GPU 效果（无摄像头时打印提示后正常退出，不算失败）：

- `test_cv_camera_interpolation`：实时采集 + `CV::gpu::interpolate_frames(prev, curr, 3)` 插帧（3x），双窗口对比（原始帧 / 插帧），ESC 退出。**异步显示流水线**：工作线程经条件变量等新帧 → 取最新帧对 → 锁外插帧 → 发布结果（覆盖式丢帧不排队），主循环只显示最近完成结果、不被插帧阻塞（果冻感直接解药）；`imshow` 仅主线程；FPS 拆「采集显示 / 插帧完成」两个统计；显式 `pyramid_levels=3`（库默认 2 不动——levels=2 顶层 320×240 全搜索 ±16 穷举 ≈540 亿次 SAD，levels=3 顶层 160×120 运算量降 30 倍）
- `test_cv_camera_upscale`：实时采集 + `CV::gpu::upscale_by_ratio(frame, 2.0f)` 超分（2x），双窗口对比（原始 / 超分 2x），退出时打印 FPS 统计
- 共同逻辑：启动时经 `tests/cv/camera_probe.h` 薄转发库内置 `CV::enumerate_cameras`（探测 id 0~4，含读帧校验）列出可用相机，默认第一台，argv[1] 可指定；GPU 初始化失败自动 CPU 回退并提示

**用法**：
```bash
test_cv_camera_interpolation [camera_id]
test_cv_camera_upscale [camera_id]
```

## 依赖关系

- `mylib_ai_network`: AI 网络核心库
- `mylib_ai_network_gpu`: GPU 加速库
- `mylib_rhi`: 渲染硬件接口
- `mylib_rhi_opengl`: OpenGL 后端
- `mylib_rhi_dx12`: DirectX12 后端（Windows）
- `dswy_debug`: 调试模块（崩溃捕获）
- `dswy_network`: 网络库（图像下载）
- `dswy_parser`: 解析器（JSON 解析）
