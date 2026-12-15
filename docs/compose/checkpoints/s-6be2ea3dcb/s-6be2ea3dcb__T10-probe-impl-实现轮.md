# T10-probe-impl-实现轮

生成时间：2026-11-20T11:06:40.875Z
> 会话：s-6be2ea3dcb

## 本轮目标
按方案 §6 T10.0 / §7 探针清单，只加探针代码与数据（不改生产代码），跑出 DX12 真实数据：设备矩阵、13 键 × shape × {fp32, fp16-A, fp16-B} 的 GPU vs CPU 差异表、inflight 缓存结论、CPU 重复位级回归、显存口径、阈值建议，供 T10.1 定稿。

## 变更文件
- tests/ai/neural_network/v3/probe/t10_gpu_probe.cpp — 新增 T10.0 探针（约 1850 行）：①设备矩阵（注册后端/select_backend/create_with_fallback 实际后端/compute_context/device_info/fp16 native+DXC/debug layer/VRAM/DX12 直查 feature level+adapter+compute queue）；②13 个注册表键 × 多 shape × {fp32, fp16-A 强制路线 A, fp16-B 强制 DXC native} 的 GPU vs CPU 表（max_abs/max_rel/分档 ULP/diff/elems），CPU 参考=v3 解释器，GPU 输入按“前层 GPU 输出”先上传（多输入算子 concat/detect_head 因此才走 forward_multi_device）；③同实例两帧 inflight 缓存复现；④CPU 重复运行 memcmp 位级回归；⑤显存 query_vram 前后差 + buffer_pool stats_summary + 几何推算；⑥阈值建议表。为抗单算子崩溃（实测 dense 抛未捕获异常→0xC0000409 直接终止进程），探针改为父进程逐单元 spawn 自身（--child=<unit>），子进程退出码即取证，[ROW] 机器行供父进程聚合。不改任何生产源码。
- tests/ai/neural_network/v3/probe/CMakeLists.txt — 新增探针独立目标 t10_gpu_probe：链接配方照抄 tests/ai/neural_network/CMakeLists.txt:2745-2767 的 test_op_parity_operators 块（DEPENDS ai_neural_network_v3_executor/ai_neural_network_v3/ai_neural_network/debug_test + WHOLE_ARCHIVE opengl + WIN32 WHOLE_ARCHIVE dx12 + if(TARGET mylib_rhi_vulkan) + SOURCE_DIR + MSVC /bigobj）；关键差异：目标属性 EXCLUDE_FROM_ALL=TRUE、**无 add_test**（不进 ctest、不进默认构建，且不新增 option/不改 CMakeCache）。
- tests/ai/neural_network/CMakeLists.txt — 末尾纯追加 11 行：注释 + add_subdirectory(v3/probe)。默认构建与 CMakeCache 不变（ALL_BUILD 引用数 0、CTestTestfile 引用数 0、CMakeCache 无新增 T10/PROBE 变量）。
- build/t10_probe_logs/（数据产物，不入 git）— t10_gpu_probe.log 父进程全量输出（985+ 行）、child_matrix.log / child_key_*.log / child_dfl.log / child_inflight.log / child_vram.log 各单元子进程日志、run_stdout.txt 最近一次 stdout。

## 关键决策
- 探针落点与构建方式：新增 tests/ai/neural_network/v3/probe/ 目录 + 在 tests/ai/neural_network/CMakeLists.txt 末尾纯追加 add_subdirectory；目标设 EXCLUDE_FROM_ALL 且无 add_test ⇒ 不进 ctest、不进默认构建，不新增 option、不改 CMakeCache（已验 ALL_BUILD 引用 0、CTestTestfile 引用 0、Cache 无新增变量）。
- 探针改为单元级子进程隔离（父进程 spawn 自身 --child=<unit>）：实测 dense GPU 前向抛出未捕获异常，会把整个探针以 0xC0000409 直接终止、整批数据丢失；隔离后单单元崩溃只损失该单元，且子进程退出码成为取证。say() 改为逐行 fflush，保证崩溃前已完成单元的 [ROW] 不丢。
- GPU 前向调用点显式 try/catch：RHI 着色器编译失败走异常而非 result ⇒ 探针必须区分「算子抛异常」与「进程 fail-fast」，否则 dense 的真实原因（DXC X3000 语法错误）不可见。
- fp16 两轨必须显式分离：DXC 在本机可用 ⇒ 不设开关时 fp16-A 会自动选 _fp16_native，A/B 两轨同值（首轮实测即如此）。改为 fp16-A 置 rhi::fp16_legacy_fp32=true 强制路线 A、fp16-B 置 g_dx12_native_fp16_avail_override=1 强制路线 B，两轨数值才可区分（conv2d max_abs 2.32e-3 vs 2.36e-3）。
- 多输入算子（concat/detect_head）GPU 路径要求全 GPU 输入 ⇒ 探针先上传输入再以 ComputeInput::from_gpu 调用 forward_multi_device（同时保留 cpu 镜像，模拟执行器「帧结构 = CPU 槽 + 可选 GPU 槽」）。
- ULP 口径按参考幅值分档（|ref|≥1e-3 / ≥5e-2 / ≥5e-1）并同时给 max_rel：近零元素跨 0 时 ULP 指数差可达 2^24 级，朴素 max_ulp（fp32 实测 6,017,893）会把阈值推到无意义的量级。
- 显存口径不用 plan.memory.peak_bytes（实测 0）：改 query_vram 前后差 + buffer_pool stats_summary + 几何推算三者并列。
- DX12 能力直查不碰生产头：feature level 用显式候选数组的 CheckFeatureSupport；adapter 名用 ID3D12Device::GetAdapterLuid + DXGI 枚举按 LUID 匹配（IDXGIDevice 在 D3D12 上不存在，实测 E_NOINTERFACE）；compute queue 用 dx12_context::get_compute_command_queue()。

## 验证方式与结果
构建（build 工具，只定向 target）：
1) cmake -S . -B build  → Configuring done / Build files written（无 -D、无缓存变更）
2) cmake --build build --config Release --target t10_gpu_probe → t10_gpu_probe.exe（build\tests\Release\neural_network\t10_gpu_probe.exe，2,917,888 B）。中途遇 LNK1104（并发会话占用同 build 树）→ 等待 msbuild/link 退出后原命令重试成功。

运行：build\tests\Release\neural_network\t10_gpu_probe.exe（cwd=仓库根，日志用相对 ASCII 路径规避中文路径）→ exit 0，耗时 36.3 s，rows=73 child_units=16 child_fail=0 hard_failures=0。汇总：OK=63 / GPU-FAIL=6（全部是 dense）/ SKIP=3（conv_bn_silu fp16）/ N/A=1（dfl_anchor 编译期折叠）。

设备矩阵（真机 NVIDIA GeForce RTX 5060 Laptop GPU）：
[DEV] registered_types=3 [opengl, directx12, vulkan]；select_backend(auto)=directx12；create_with_fallback(directx12)=directx12；compute_context.initialize(directx12) ok=1 available=1 backend=directx12
[DEV] device_info: name="DirectX 12 Device"（占位，dx12_device.h:390）max_work_group=[65535,65535,65535] max_storage_buffer_size=0 dedicated_video_memory=0（未上报）
[DEV] fp16 native(DXC): build_has_dxc=1 cache_raw=1 lazy_probe=1（缓存未探测前 cache_query=0，lazy 触发后为 1）
[DEV] debug layer: interface=1 interface1=1 device_probed=1 info_queue=0 => OFF
[DEV] query_vram total=7,476,346,880 B (7130 MB) used=17,256,448 B (16.5 MB)
[DEV] DX12 直查: adapter="NVIDIA GeForce RTX 5060 Laptop GPU" dedicated_video_memory=8,281,653,248 B (7898 MB)；feature_level=12_2；UMA=0；resource_binding_tier=3；wave_ops=1 wave_lane_max=32；compute_queue=1
（注：ID3D12Device 不实现 IDXGIDevice ⇒ adapter 名改走 GetAdapterLuid + DXGI 枚举；feature level 必须给显式候选数组，nullptr 请求实测 E_INVALIDARG）

13 键 × track 实测最差（GPU vs CPU，参考=CPU fp32；max_abs / max_rel / ulp@5e-2 / ulp@5e-1）：
activation fp32 0/0/0/0；fp16-A 2.44141e-4/4.73e-4/4096/4096
batch_norm fp32 4.47035e-8/2.39e-5/10/0；fp16-A 3.06249e-4/5.42e-2/24840/0
c2f fp32 5.96046e-8/3.79e-7/4/0；fp16-A 3.32177e-4/2.01e-3/24032/0
concat fp32 0/0/0/0；fp16-A 2.44141e-4/4.73e-4/4096/4096
conv2d fp32 4.76837e-7/1.42e-4/66/8；fp16-A 2.32124e-3/0.511/176924/18680；fp16-B 2.35534e-3/0.521/235888/24766
conv_bn_silu fp32 2.38419e-7/4.3e-5/20/3；fp16 = SKIP（显式拒绝 fp16 存储）
dense 三 track 全 GPU-FAIL（着色器编译失败，见风险）
detect_head fp32 4.76837e-7/8.21e-5/48/6；fp16-A 2.27165e-3/0.277/136468/17092
dfl_anchor N/A（编译期折叠，anchor_nodes=0，folded bit_equal=YES，cpu_repeat bit_equal=YES）
max_pool2d fp32 0/0/0/0；fp16-A 2.44141e-4/4.73e-4/4096/4096
silu fp32 1.19209e-7/2.65e-7/3/2；fp16-A 7.07209e-4/1.33e-3/14886/11865
sppf fp32 5.96046e-8/2.23e-5/12/0；fp16-A 3.58194e-4/0.107/89825/0
upsample fp32 0/0/0/0；fp16-A 2.44141e-4/4.73e-4/4096/4096

CPU 重复运行位级：[CPUREP] 共 33 档，bit_equal=0 的 0 条（同输入连跑两次 memcmp==0 全绿）。

inflight（同 conv2d 实例、两帧、第 2 帧改输入）：inputs_differ=1 buffers_distinct=1 cache_points_frame2=1；frame1 在 frame2 之后仍可下载且 diff=26327 max_abs=3.58e-7；frame2 diff=26309 max_abs=3.58e-7 → 结论 PASS（算子级两帧顺序执行互不污染；gpu_output_cache_ 已指向第 2 帧）。

显存（conv2d 1×3×640×640）：plan.memory.peak_bytes=0 arena_bytes=0 slots=2（两前端不传播 shape ⇒ 槽全 dynamic，peak 不可用作显存口径，取证成立）。几何 输入 4.7 MB + 输出 3.1 MB + 权重 896 B ⇒ 单帧≈7.8 MB、两帧≈15.6 MB。实测 query_vram used：before 16.46 MB → after-frame1 49.34 MB（+32.88 MB）→ after-frame2 77.40 MB（再 +28.06 MB）→ after-release 77.40 MB（不回落）；pool 16.78→41.94→46.14 MB（free 2 / pending 2）。⇒ 实测约为几何的 4 倍（DX12 池 2 幂分桶 + 暂存池），且释放后由池驻留。

阈值候选（仅建议，未定稿）：fp32 max_abs ≤ 1e-4（实测 4.77e-7，余量 >200×）、良态 max_ulp ≤ 256（口径 |ref|≥5e-2，实测 66）；fp16 max_abs ≤ 5e-3（实测 2.36e-3）、ULP 只打印不设门（良态实测 1.8e4~2.4e4 级）；fp32 max_rel 实测 ≤1.42e-4、fp16 max_rel ≤0.52（小值区病态，不宜作门）。

git 归因（开工前 75 项为基线）：仅新增 M tests/ai/neural_network/CMakeLists.txt（+11 行纯追加）与 ?? tests/ai/neural_network/v3/probe/；include/rhi、src/rhi_dx12、src/rhi_opengl 的改动均为并行 vk 会话既有修改，本会话未触碰。

## 未完成项
（无）

## 遗留风险
- **dense 的 GPU 路径在 DX12 上完全不可用**：6 个档位（2 shape × fp32/fp16-A/fp16-B）全部 `着色器编译失败: Shader(...)(3,33): error X3000: syntax error: unexpected token ':'`。根因在 dense 的着色器选择点：`pick_shader(..., /*dx12=*/false, ...)` 且 hlsl 槽位沿用 GLSL 源（dense_operator.cpp ~:590-604），DX12 收到 GLSL 后被 DXC 直接编译失败。更严重的是该失败以**异常**抛出而 GpuOperator::forward_device 不捕获 ⇒ 生产路径同样会以 0xC0000409 终止进程（探针首轮实测被整进程终止，加 try/catch 后转为可记录行）。T10.3 必须：dense 显式回退 CPU 或先补 DX12 HLSL 源，并在执行器/v1 GPU 通道捕获 RHI 异常。
- fp16 两轨如果不显式置 legacy/override，A 轨会被自动选成 native（DXC 可用时）——T10.4 的对拍分档必须显式钉住轨道，否则「A/B 双轨」名义存在、实际同一条。
- 实测显存占用约为几何值的 4 倍（frame1 +32.9 MB vs 几何 7.8 MB），且释放后池驻留不回落（46 MB free+pending）。T10.2 若按几何/plan 峰值做预算会低估 GPU 侧实际占用。
- fp16 的 ULP/相对误差在近零与小值区非常差（max_rel ≤0.52，ulp@1e-3 达 8.9e6）⇒ fp16 档只能靠 max_abs（实测 ≤2.36e-3）定门，不能沿用「良态 ULP」口径。
- VK 已注册（registered 含 vulkan），select_backend(auto) 在 dx12 缺失时会返回 vulkan（G4 风险）；本探针初始化显式指定 directx12，未选 vk，也未实测 vk 占位行为（避免与并行 vk 会话的未完成代码交互）。
- 探针本身未在无 GPU 机器上验证退出码 77 分支（本机 DX12 可用）；该分支仅有代码路径与文案。

## 下一步建议
T10.1 可用本检查点的数据定稿：①fp32 门 max_abs ≤1e-4 + 良态 max_ulp ≤256（|ref|≥5e-2）；②fp16 只设 max_abs ≤5e-3，ULP 仅打印；③把 dense 列为「DX12 GPU 不可用 ⇒ 显式 CPU 回退 + 异常捕获」；④显存预算按实测 4× 放大并接受释放后池驻留；⑤fp16 双轨须显式钉住（legacy/override）。如需要补齐：在 GL 后端跑同一探针（验证 dense 是否仅 DX12 失效），以及在无 GPU 机器上验证 77 分支。
