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
├── cv/                   # 计算机视觉测试（capture/、camera/ 子目录镜像源码分支）
├── mycloud/              # my-cloud 私有云系统测试
├── config/               # config 模块测试（test_config）
├── core/                 # 基础模块测试（argparse 等）
├── id/                   # id 模块测试（test_id）
├── file/                 # file 模块测试（test_file）
├── audio/                # audio 模块测试（test_audio_types/test_audio_factory/test_audio_sdl2，聚合 test_audio）
├── misc/                 # 独立测试
└── <Release|Debug>/      # 输出目录
    └── tests/<cfg>/<主分支>[/<子分支>]/
```

## 编译方式

项目使用 CMake + Visual Studio 生成器（多配置）。测试由 `DSWY_BUILD_TESTS=ON` 控制（旧名 `MYLIB_BUILD_TESTS` 兼容回退）。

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
cmake --build build --config Release --target test_cv        # cv 模块总编译目标（覆盖 tests/cv 全部条件目标）
cmake --build build --config Release --target test_audio     # audio 模块总编译目标（聚合 test_audio_types/test_audio_factory/test_audio_sdl2）
```

## 输出路径

所有测试可执行程序统一输出至 `build/tests/<Release|Debug>/<主分支>[/<子分支>]/`（STANDARDS §4.5）：

- AI 模块测试 → `build/tests/<Release|Debug>/ai/`
- 消息系统测试 → `build/tests/<Release|Debug>/message/`
- 网络/解析/通信/配置模块测试 → `build/tests/<Release|Debug>/network|parser|communication|config/`
- RHI 测试 → `build/tests/<Release|Debug>/rhi/`；子分支 hook 测试 → `build/tests/<Release|Debug>/rhi/hook/`
- CV 测试 → `build/tests/<Release|Debug>/cv/`；capture 子分支（`test_cv_screenshot`、`test_cv_screenshot_hook`）→ `build/tests/<Release|Debug>/cv/capture/`；camera 子分支（`test_camera_base_loop`）→ `build/tests/<Release|Debug>/cv/camera/`
- audio 测试 → `build/tests/<Release|Debug>/audio/`（`test_audio_types.exe`、`test_audio_factory.exe`、`test_audio_sdl2.exe`；聚合目标 `test_audio`）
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

### CV 模块测试（`test_cv` 聚合目标）

CV 测试统一使用 `debug::test` 框架，每个测试文件一个目标并注册 CTest；聚合目标 `test_cv` 覆盖 `tests/cv` 下全部（含条件）测试目标：

```bash
cmake --build build --config Release --target test_cv
ctest --test-dir build -C Release -R "test_cv_|test_camera_base_loop" --output-on-failure
```

- 根级：`test_cv_scaling`、`test_cv_hash`、`test_cv_interpolation`、`test_cv_algo`、`test_cv_orb`、`test_cv_io`、`test_cv_plot`、`test_cv_depth_colormap`、`test_cv_stereo_depth`、`test_cv_realsense_camera`、`test_cv_stereo_calibration`、`test_cv_stereo_rectify`、`test_cv_stereo_census`、`test_cv_stereo_depth_census`、`test_cv_stereo_depth_mapping`、`test_cv_stereo_c2_fallback`、`test_cv_config`、`test_cv_gpu_header`
- `tests/cv/capture/`：`test_cv_screenshot`（系统截图统一 API，CTest 以 `DSWY_SCREENSHOT_TEST_OUTPUT` 下发产物目录）、`test_cv_screenshot_hook`（CV 与 RHI present 钩子联合聚合库）
- `tests/cv/camera/`：`test_camera_base_loop`（CameraBase 采集线程异常与 `stop()` 超时）
- `test_cv_realsense_camera` 无设备时软跳过；Census/对拍类测试需要可用的 GL 上下文，GPU 不可用时按测试内守卫跳过或失败（见各文件说明）
- 真机手动探针 `realsense_probe` 位于 `tests/manual/`，不注册 CTest，输出 `build/tests/<cfg>/cv/realsense_probe.exe`
- 旧交互式相机 demo（`test_cv_camera_interpolation` / `test_cv_camera_upscale` / `test_cv_stereo_camera`）及 `tests/cv/camera_probe.h` 已按 STANDARDS §4.2/§4.6 摘除（需本地摄像头与人工按键，不能作为自动化测试）；原 `test_cv_orb` 交互式演示已改写为确定性 `debug::test` 用例

## 依赖关系

- `dswy_ai_network`: AI 网络核心库
- `dswy_ai_network_gpu`: GPU 加速库
- `dswy_rhi`: 渲染硬件接口
- `dswy_rhi_opengl`: OpenGL 后端
- `dswy_rhi_dx12`: DirectX12 后端（Windows）
- `dswy_rhi_vulkan`: Vulkan 后端（`DSWY_RHI_WITH_VULKAN` + Vulkan 依赖门禁）
- `dswy_debug`: 调试模块（崩溃捕获）
- `dswy_network`: 网络库（图像下载）
- `dswy_parser`: 解析器（JSON 解析）
