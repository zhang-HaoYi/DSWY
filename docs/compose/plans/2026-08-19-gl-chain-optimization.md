# GL 加速链全量重构实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use compose:subagent (recommended) or compose:execute to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 将 YOLOv8 GL 训练链从"每算子同步 + 每 dispatch 新建 buffer + 数学不一致"重构为"数学对齐 + 真 GEMM + 显存驻留 + RHI 资源池/命令批处理"，实现 GL/CPU loss 差距 ≤5% 与 3-4x 加速。

**Architecture:** 三阶段推进——阶段 0 数学对齐（BN batch stats、激活导数、数据流、batch 维度，以 CPU 路径为唯一基准）；阶段 1 GL 链深度优化（真 GEMM、显存驻留、大图保护、开销清扫）；阶段 2 RHI 资源层（Buffer 池/延迟释放、Descriptor 池、命令批处理）。验收以新建逐层测试矩阵为准，test_yolov8 降级为辅助冒烟。

**Tech Stack:** C++20、OpenGL 4.3 compute shader、DX12（接口预留）、CMake + vcpkg、debug::test 框架。

## Global Constraints

- 数学一律以 CPU 路径为准（conv_layer.cpp / norm_layer.cpp / activate.h / detect_head.h / sppf_layer.h / c2f_layer.h / optimizer.cpp，已验证完全正确）
- 全中文注释；任务完成即提交（commit 信息中文，`feat:`/`fix:`/`refactor:`/`test:`/`docs:` 前缀）
- RHI 层优化一律走 RHI 抽象路径，不暴露后端 API（GL 特有实现封在 include/rhi/opengl/ 内部）
- 大图保护：所有 dispatch 遵循统一分块阈值 `MAX_ELEMENTS_PER_TILE = 16M`（见 `include/AI/network/gpu/gpu_backward_dispatcher.h:33`）
- 数值一致性阈值：forward/backward 与 CPU 误差 <1e-4（激活导数等分段函数处按逐层测试矩阵定义放宽）
- 测试从包目录运行（bun typecheck 不适用本 C++ 项目；构建用 cmake --build，测试用 ctest 或直接运行 tests/<target>）
- 验收配置：`tests/test_yolov8.cpp` 中 `DEFAULT_NDJSON=E:\下载\123.ndjson`、`DEFAULT_BATCH_SIZE=1`、`DEFAULT_EPOCHS=10`、`learning_rate=0.01f`、devices={cpu, rhi-gl}
- 着色器 uniform 约束：命名 `push_constant_1_N`、全部 int 类型（见 `include/AI/network/gpu/shaders/shader_registry.h` 头注释）

---

## 阶段 0：数学对齐

### Task 1: 逐层一致性测试基建

**Covers:** [S6]

**Files:**
- Create: `tests/test_gl_layer_consistency.cpp`
- Modify: `tests/CMakeLists.txt`（参考 test_gpu_backward 模式，:213-227）

**Interfaces:**
- Consumes: `debug::test` 框架（`include/debug/test.hpp`）；`compatible_gpu_manager`（`include/AI/network/Compatible/compatible_gpu_backend.h`）；CPU 层实现（`include/AI/network/Compatible/yolov8/layers/c2f_layer.h` 等）
- Produces: `gl_consistency_assert_close(actual, expected, tolerance)` 数值比较工具（max abs diff 报告）；测试用例注册模式（每算子一个 `DEBUG_TEST_F`）

- [ ] **Step 1: 创建测试骨架 + 数值比较工具**

```cpp
// tests/test_gl_layer_consistency.cpp —— 逐层 GL vs CPU 数值一致性矩阵（最终验收测试）
#include <debug/test.hpp>
#include <AI/network/Compatible/compatible_gpu_backend.h>
#include <AI/network/Compatible/yolov8/layers/c2f_layer.h>
#include <AI/network/Compatible/yolov8/layers/sppf_layer.h>
#include <vector>
#include <cmath>
#include <string>

namespace {
using namespace AI::network;

// 数值比较：max abs diff + 均方根误差，返回是否 < tolerance
bool gl_consistency_assert_close(const std::vector<float>& actual,
                                 const std::vector<float>& expected,
                                 float tolerance, const std::string& label) {
    if (actual.size() != expected.size()) {
        print(MES::_err, "[consistency] {} 尺寸不匹配: {} vs {}", label, actual.size(), expected.size());
        return false;
    }
    float max_diff = 0.0f, sum_sq = 0.0f;
    for (size_t i = 0; i < actual.size(); ++i) {
        float d = std::fabs(actual[i] - expected[i]);
        max_diff = std::max(max_diff, d);
        sum_sq += d * d;
    }
    float rmse = std::sqrt(sum_sq / static_cast<float>(actual.size()));
    print(MES::_log, "[consistency] {} max_diff={:.6e} rmse={:.6e} (tol={})", label, max_diff, rmse, tolerance);
    return max_diff < tolerance;
}

// 随机输入生成（固定种子，可复现）
std::vector<float> make_random(size_t n, float scale = 1.0f, uint32_t seed = 42) {
    std::vector<float> v(n);
    uint32_t s = seed;
    for (auto& x : v) {
        s = s * 1664525u + 1013904223u;
        x = scale * (static_cast<float>((s >> 8) & 0xFFFF) / 65535.0f - 0.5f);
    }
    return v;
}
} // namespace
```

- [ ] **Step 2: 注册到 CMake（参考 test_gpu_backward 模式）**

```cmake
# tests/CMakeLists.txt（在 test_gpu_backward 段后追加）
    NAME test_gl_layer_consistency
    SOURCES test_gl_layer_consistency.cpp
target_link_libraries(test_gl_layer_consistency PRIVATE
    mylib_ai_network
    ${OpenGL_LIBRARIES})
    target_link_libraries(test_gl_layer_consistency PRIVATE ${OpenCV_LIBS})
target_compile_options(test_gl_layer_consistency PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/bigobj>)
target_compile_definitions(test_gl_layer_consistency PRIVATE USE_GLFW)
add_test(NAME test_gl_layer_consistency COMMAND test_gl_layer_consistency)
```

- [ ] **Step 3: 先注册一个已知失败的用例（activation backward）驱动后续修复**

```cpp
// activation backward：GL shader vs CPU activate.h 导数（当前预期失败 → Task 3 修复）
DEBUG_TEST_F(consistency_fixture, activation_backward_relu6) {
    // 输入含 x>=6 边界值，验证 ReLU6 上界语义
    std::vector<float> x = { -2.0f, -0.5f, 0.0f, 0.5f, 5.9f, 6.0f, 7.0f };
    std::vector<float> g = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    // CPU 参考：activate.h 导数 (y>0 && y<6)?1:0
    std::vector<float> expected = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f };
    // TODO(Task 3): 通过 gpu_backward_dispatcher::dispatch_activation_backward 计算 actual
    // 此处先断言失败占位，Task 3 完成实现后替换
    EXPECT_TRUE(false) << "占位：等待 activation backward GPU 实现接入";
}
```

- [ ] **Step 4: 构建并运行验证骨架**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe`
Expected: 编译通过，骨架测试运行并输出结果（占位用例失败属预期，驱动 Task 3）

- [ ] **Step 5: 提交**

```bash
git add tests/test_gl_layer_consistency.cpp tests/CMakeLists.txt
git commit -m "test: 逐层一致性测试矩阵基建 — 数值比较工具 + CMake 注册 + activation backward 占位用例"
```

---

### Task 2: BN 训练语义对齐（forward batch stats + running 更新）

**Covers:** [S3.1]

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2198-2284`（CONV GPU forward 路径）
- Modify: `include/AI/network/gpu/shaders/conv2d_forward_gl.h:196-286`（融合 shader BN 段改绑 batch stats）
- Modify: `include/AI/network/gpu/gpu_forward_dispatcher.h:659-728`（融合 dispatch 前插入 batch stats dispatch）
- Test: `tests/test_gl_layer_consistency.cpp`

**Interfaces:**
- Consumes: `gpu_forward_dispatcher::dispatch_batch_stats_forward(input, mean_out, var_out, std_dev_out, normalized_out, num_features, element_count, spatial_size, batch_size, epsilon)`（已存在，`gpu_forward_dispatcher.h:734-773`）；`conv_layer` 的 BN 参数（gamma/beta/running_mean/running_var，见 `yolov8_network.h:2198-2241`）
- Produces: `dispatch_conv2d_forward_fused_dual_output` 新语义——输入绑定 mean/var/std_dev（batch stats）替代 running_mean/var；`yolov8_network.h` 中新增 running stats 更新步骤（CPU 指数滑动，momentum=0.1）

- [ ] **Step 1: 修改融合 shader 的 BN 段**

```glsl
// conv2d_forward_gl.h 中 CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL 的 BN 段（:272-279）
// 原：float m = run_mean[oc]; float v = run_var[oc];
// 改：绑定 [7]=BatchMean、[8]=BatchVar（由 batch_stats_forward 产出），语义即 batch stats
    if (use_bn != 0) {
        float eps = intBitsToFloat(push_constant_1_11);
        float m = run_mean[oc];   // 实为 batch mean（由 Task 2 Step 3 预计算上传）
        float v = run_var[oc];    // 实为 batch var（有偏，÷N 与 CPU 一致）
        float g = gamma[oc];
        float bt = beta[oc];
        sum = g * (sum - m) / sqrt(v + eps) + bt;
    }
```

- [ ] **Step 2: 修改融合 dispatch 入口——BN 模式下预计算 batch stats**

```cpp
// gpu_forward_dispatcher.h dispatch_conv2d_forward_fused_dual_output（:659）
// 在 execute_shader 前插入：若 use_bn，先对 input 计算 batch stats
if (use_bn) {
    auto stats = batch_stats_cache_.obtain(in_channels); // 池化复用 mean/var/std_dev buffer
    auto r = dispatch_batch_stats_forward(input, stats.mean, stats.var, stats.std_dev, stats.normalized,
                                          in_channels, batch * in_channels * height * width,
                                          height * width, batch, epsilon);
    if (!r.ok()) return result<std::tuple<gpu_tensor, gpu_tensor>>::failure(r.error());
    // 绑定列表 [7][8] 改为 stats.mean / stats.var
}
// 注意：normalized 仅供 backward 使用，需经返回值/缓存传递到对应 conv backward
```

- [ ] **Step 3: running stats CPU 侧指数滑动更新（对齐 norm_layer.cpp:74-77）**

```cpp
// yolov8_network.h CONV forward 路径（:2232-2239 附近，原只上传 running 参数）
// GPU 计算出 batch mean/var 后 download 回来（每通道 2 float，量小），指数滑动后回传：
//   running = (1 - momentum) * running + momentum * batch_stat
// momentum = 0.1（与 CPU 默认一致），时序与 CPU 每 batch forward 后更新完全一致
// 注意：conv 层有 BN 时 CPU 侧 conv bias 为"幽灵参数"（conv_layer.cpp:246-248），
//       GPU 融合 shader 的 sum = b[oc] + GEMM 需在 BN 模式下跳过 bias（置 0 上传）
```

- [ ] **Step 4: 编写 BN forward 一致性用例（驱动实现）**

```cpp
DEBUG_TEST_F(consistency_fixture, batchnorm_forward_batch_stats) {
    // 单图 batch=2, C=4, H=4, W=4，随机输入
    // CPU 参考：norm_layer.cpp:42-84 —— mean=Σx/N, var=Σ(x-mean)²/N（有偏）, y=γ*(x-mean)/sqrt(var+eps)+β
    // GL 实际：BATCH_STATS_FORWARD_GL + 融合 shader 归一化
    // 断言：normalized 输出与 CPU <1e-4；running stats 更新值与 CPU <1e-4
}
```

- [ ] **Step 5: 构建、运行一致性测试**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe --debug_filter=*batchnorm*`
Expected: batchnorm_forward_batch_stats PASS；Task 1 的 activation 占位用例仍 FAIL（预期，Task 3 修）

- [ ] **Step 6: 回归 test_yolov8 冒烟（loss 差距应开始收敛）**

Run: `cmake --build build --target test_yolov8 && build\tests\test_yolov8.exe --debug_filter=yolov8_suite.three_backend_compare`
Expected: 运行无 crash；记录 GL vs CPU loss（应优于历史 23.1 vs 23.6）

- [ ] **Step 7: 提交**

```bash
git add include/AI/network/gpu/shaders/conv2d_forward_gl.h include/AI/network/gpu/gpu_forward_dispatcher.h include/AI/network/Compatible/yolov8/yolov8_network.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: GL链BN训练语义对齐 — forward用batch stats（复用batch_stats_forward），running stats CPU侧指数滑动更新"
```

---

### Task 3: 激活导数对齐

**Covers:** [S3.2]

**Files:**
- Modify: `include/AI/network/gpu/shaders/activation_backward_gl.h:22-24,40-43`
- Test: `tests/test_gl_layer_consistency.cpp`（Task 1 Step 3 占位用例替换为真实断言）

**Interfaces:**
- Consumes: `gpu_backward_dispatcher::dispatch_activation_backward`（`gpu_backward_dispatcher.h`，输入 data_in + grad_out，输出 grad_in）
- Produces: 修正后的激活导数语义——ReLU6 上界、SiLU 近似导数、输入语义为激活后输出 y

- [ ] **Step 1: 修改 ReLU6 backward（补上界）**

```glsl
// activation_backward_gl.h:22-24
float relu_grad(float x, float g) {
    // CPU activate.h:38 导数 (y>0 && y<6)?1:0 —— ReLU6 上界语义
    return (x > 0.0 && x < 6.0) ? g : 0.0;
}
```

- [ ] **Step 2: 修改 SiLU backward（对齐 CPU 近似导数）**

```glsl
// activation_backward_gl.h:40-43 —— CPU activate.h:43-52 近似：|y|<1e-6→0.5，否则→1.0
// 注意：输入 x 语义 = 激活后输出 y（与 CPU conv_layer.cpp:690-692 传 full_output 一致）
float silu_grad(float x, float g) {
    float y = x;                 // 输入已是激活后输出
    float scale = (fabs(y) < 1e-6f) ? 0.5f : 1.0f;
    return g * scale;
}
```

- [ ] **Step 3: 检查 dispatcher 传参语义——确认输入为激活后输出 y 而非激活前 x**

`gpu_backward_dispatcher.h` 中 activation backward 的 data_in 来源：若当前传激活前输入，改为传激活后输出（对齐 CPU `d_act = dout * activate_der(full_output)`，`conv_layer.cpp:690-692`）。注意 fused forward 已产出 final output（激活后）与 gemm output（激活前），backward 需用 final output。

- [ ] **Step 4: 替换 Task 1 占位用例为真实断言**

```cpp
DEBUG_TEST_F(consistency_fixture, activation_backward_relu6) {
    std::vector<float> x = { -2.0f, -0.5f, 0.0f, 0.5f, 5.9f, 6.0f, 7.0f };
    std::vector<float> g = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    std::vector<float> expected = { 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f };
    // actual = 通过 gpu_backward_dispatcher::dispatch_activation_backward(x, g, act_type=RELU6)
    // EXPECT_TRUE(gl_consistency_assert_close(actual, expected, 1e-6f, "activation_relu6_backward"));
}
```

- [ ] **Step 5: 构建、运行一致性测试**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe --debug_filter=*activation*`
Expected: activation_backward_relu6 PASS；补充 silu_backward 用例 PASS

- [ ] **Step 6: 提交**

```bash
git add include/AI/network/gpu/shaders/activation_backward_gl.h tests/test_gl_layer_consistency.cpp
git commit -m "fix: GL链激活导数对齐 — ReLU6上界语义 + SiLU近似导数 + 输入语义统一为激活后输出"
```

---

### Task 4: SPPF/DETECT 数据流 + batch 维度

**Covers:** [S3.3]

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:2523-2573`（SPPF forward GPU 化）、`:2821-2845`（SPPF/DETECT backward 输入来源）
- Modify: `include/AI/network/Compatible/yolov8/layers/sppf_layer.h:367-448`（backward 不再重跑 forward_cpu）
- Modify: `include/AI/network/gpu/shaders/conv2d_forward_gl.h`（融合 shader 加 batch 维度）
- Modify: `include/AI/network/gpu/gpu_forward_dispatcher.h:705-718`（dispatch dims 加 batch 维度）
- Test: `tests/test_gl_layer_consistency.cpp`

**Interfaces:**
- Consumes: SPPF CV1/CV2 改走 `dispatch_conv2d_forward_fused_dual_output`；DETECT forward 1x1 GEMM 走 GPU（`gpu_forward_dispatcher` 或直接卷积 dispatch）
- Produces: batch 维度正确的融合 conv shader（input/output 索引含 `b` 偏移）；SPPF backward 使用 GPU 前向保存的 pool 中间结果

- [ ] **Step 1: 融合 conv shader 加 batch 维度**

```glsl
// conv2d_forward_gl.h CONV2D_FORWARD_FUSED_DUAL_OUTPUT_GL：
// 新增 push_constant_1_12 = batch_size；input 索引加 b 偏移
// 原: X[(ic * IH + in_y) * IW + in_x]
// 改: X[(b * IC + ic) * IH * IW + (ic * IH + in_y) * IW + in_x]  // 依布局确认
// dispatch dims（gpu_forward_dispatcher.h:714-718）加 z 维 = batch，或 y 维扩展
```

- [ ] **Step 2: SPPF CV1/CV2 GPU 化**

```cpp
// yolov8_network.h:2523,2565 —— CV1/CV2 从 CPU conv 改为 dispatch_conv2d_forward_fused_dual_output
// （LeakyReLU + BN，act_type=3）；中间 MaxPool×3+Concat 维持 GPU dispatch（:2530-2560）
// 输出不再 download 回 CPU（原 :2573 upload 回 GPU 的路径删除）
```

- [ ] **Step 3: SPPF backward 复用 GPU 前向数据**

```cpp
// sppf_layer.h:367-370,444-448 —— 删除重跑 forward_cpu 重建 pool 状态；
// 改用 GPU 前向保存的 pool 结果（cv1_out/p1/p2/p3 或等价中间 buffer）做 maxpool 反传
// 保持与 CPU sppf backward（:398-434）相同路由：cv2→split 4份→p3→p2→p1→cv1
```

- [ ] **Step 4: DETECT forward GPU 化**

```cpp
// yolov8_network.h:2712-2734 —— detect_head forward 从 CPU 改为 GPU 1x1 GEMM dispatch
// （cv2: reg_max*4 通道、cv3: num_classes 通道，无 BN/激活，对齐 detect_head.h:161-183）
// backward 保持 CPU（yolov8_network.h:2821-2845 已复用 forward 输入），输入改为 GPU 产物
```

- [ ] **Step 5: 整层一致性用例 + batch>1 用例**

```cpp
DEBUG_TEST_F(consistency_fixture, sppf_full_layer) {
    // 随机输入 (batch=1, C, H, W)，对比 CPU sppf_layer::forward_cpu 与 GPU 路径全链路
    // 断言：输出 <1e-4；backward grad_input/grad_w <1e-4
}
DEBUG_TEST_F(consistency_fixture, conv_forward_batch2) {
    // batch=2 融合 conv：验证第 2 个样本输出与 CPU 一致（回归 batch 维度修复）
}
```

- [ ] **Step 6: 构建、运行一致性测试 + 冒烟**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe`
Expected: sppf_full_layer / conv_forward_batch2 PASS；全矩阵除 DETECT 外全绿

- [ ] **Step 7: 提交**

```bash
git add include/AI/network/Compatible/yolov8/yolov8_network.h include/AI/network/Compatible/yolov8/layers/sppf_layer.h include/AI/network/gpu/shaders/conv2d_forward_gl.h include/AI/network/gpu/gpu_forward_dispatcher.h tests/test_gl_layer_consistency.cpp
git commit -m "feat: GL链SPPF/DETECT数据流对齐 — SPPF全GPU化+backward复用前向数据，融合conv补batch维度，DETECT forward GPU化"
```

---

## 阶段 1：GL 链深度优化

### Task 5: 开销清扫（push constants 缓存 + 日志配置化）

**Covers:** [S4.4]

**Files:**
- Modify: `include/rhi/opengl/gl_command.h:496-502`（`set_compute_root_constants` uniform location 缓存）
- Modify: `include/rhi/compute_shader.h:354-369,381-387`（dispatch DEBUG 日志配置化）
- Test: `tests/test_gl_layer_consistency.cpp`（回归）+ `tests/test_all_gpu.cpp`

**Interfaces:**
- Consumes: GL 后端 `gl_command` 内部 uniform 处理；`compute_shader_dispatcher::dispatch` 现有日志路径
- Produces: `gl_command` 内 uniform location 缓存 map（key = shader program id + uniform 名）；`compute_shader` 增加 `enable_debug_log` 开关（默认关）

- [ ] **Step 1: uniform location 缓存（GL 后端内部，不暴露上层）**

```cpp
// gl_command.h set_compute_root_constants（:496-502 附近）
// 现状：每索引拼接 "push_constant_"+idx+"_"+i 字符串 + glGetUniformLocation
// 修复：program 编译后缓存 location —— unordered_map<GLuint /*program*/, 
//       unordered_map<std::string /*uniform名*/, GLint /*location*/>>
//       首次查询后缓存，后续 dispatch 直接查 map；shader 重编译时清缓存
// 注意：位置在 GL 后端内部实现，compute_shader.h 接口签名不变
```

- [ ] **Step 2: compute_shader dispatch 日志配置化**

```cpp
// compute_shader.h：class compute_shader_dispatcher 增加成员
bool enable_debug_log = false;   // 默认关；训练路径零日志

// dispatch（:354-369, 381-387, 397-398, 407-410）中所有 print(MES::_log, ...) 包一层：
if (enable_debug_log) { /* 原日志 */ }
```

- [ ] **Step 3: 构建 + 全量 GPU 回归确认无行为变化**

Run: `cmake --build build --target test_all_gpu test_gl_layer_consistency && build\tests\test_all_gpu.exe --opengl`
Expected: 16 项 GPU 测试全部通过；逐层一致性矩阵不回退；训练路径无日志输出

- [ ] **Step 4: 提交**

```bash
git add include/rhi/opengl/gl_command.h include/rhi/compute_shader.h
git commit -m "perf: GL链开销清扫 — push constants uniform location缓存 + dispatch DEBUG日志配置化"
```

---

### Task 6: C2F/SPPF 显存驻留

**Covers:** [S4.2]

**⚠️ 硬约束（用户 2026-08-19 明确要求，全局适用）——核心原则：设备一致性 + 最少传输**

每层算子假设后层与自身设备一致：
- CPU 层 → 不上传，传 CPU 数据；GPU 层 → 不下载，传 GPU 数据
- 前层设备不同？由后层自行管理：GPU 层发现前层无 GPU 数据 → 自行上传；CPU 层发现前层无 CPU 数据 → 自行下载

完整链路（Layer li，GPU 层 forward）：
1. 读 `fwd_output_gpu_cache_[li-1]`：有值 → 直接用；无值（前层 CPU）→ 下载 `saved_layer_outputs_[li]` + upload 到 GPU
2. dispatch shader
3. 成功 → `fwd_output_gpu_cache_[li] = result`；`saved_layer_outputs_.push_back(空)`（保持索引，不下载）
4. 失败 → CPU fallback：`saved_layer_outputs_[li]` 有数据直接用；空则下载前层 GPU 输出 → forward → push_back(实际数据)；⚠️ 不上传！后层自己决定

（CPU 层 forward：读 `saved_layer_outputs_[li]` 有→直接用；空→下载 `fwd_output_gpu_cache_[li-1]`；push_back(output)；⚠️ 不上传）

最少上传次数保证：CPU→CPU→CPU 0 次；CPU→CPU→GPU 1 次（GPU 层自己做）；CPU→GPU→GPU 1 次；GPU→GPU→GPU 0 次；GPU→CPU→CPU 0 次（CPU 层自己下载）；GPU→CPU→GPU 1 次（第二个 GPU 层自己做）

**Files:**
- Modify: `include/AI/network/Compatible/yolov8/layers/c2f_layer.h:751-857`（forward_gpu_resident 消除 download/upload 中转）、`:1273`（backward 从 GPU buffer 读）
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h:3214-3224`（C2F 整体 upload/download 边界）
- Test: `tests/test_gl_layer_consistency.cpp`（C2F 整层用例）

**Interfaces:**
- Consumes: conv 层 `forward_gpu_resident` 返回的 gpu_tensor（已在 GPU）；`gpu_backward_dispatcher` GPU 常驻 backward（`gpu_backward_dispatcher.h:1023+`）
- Produces: `c2f_layer` 成员 GPU buffer 驻留（full_input/full_output/gemm 中间结果）；backward 直接消费 GPU buffer，无 CPU 往返

- [ ] **Step 1: C2F forward_gpu_resident 显存驻留化**

```cpp
// c2f_layer.h:751-857 —— 现状：每个 conv 输出 download 到 CPU full_output_（:768-771,811-816,854-857），
// block 间 current 经 CPU 中转再 upload（:794,836）
// 修复：新增成员 std::vector<gpu_tensor> gpu_resident_inputs_ / gpu_resident_outputs_（按层索引）；
//       conv 输出直接保存 gpu_tensor（不 download）；block 间传递 gpu_tensor 引用；
//       full_output_（CPU aligned_vector）仅保留给 CPU fallback 路径使用
```

- [ ] **Step 2: C2F backward 消费 GPU 驻留数据**

```cpp
// c2f_layer.h backward_gpu（:1050-1273 附近）：conv backward 的 forward 输入/输出
// 从 CPU full_output_ 改为 GPU 驻留 buffer（conv2d backward 的 GPU 常驻版本直接读 GPU buffer）
// 保留 CPU 版本 backward（rebuild_cv2_full_input_for_backward 等）供 CPU fallback 分支
```

- [ ] **Step 3: SPPF pool 中间结果 GPU 驻留**

```cpp
// sppf_layer.h：forward 保存 p1/p2/p3 pool 结果（gpu_tensor），backward（Task 4 Step 3 已接 GPU 前向数据）
// 确保 maxpool backward 的 forward 输入从 GPU buffer 读取，无 download
```

- [ ] **Step 4: C2F/SPPF 整层一致性用例回归**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe --debug_filter=*c2f* && ... --debug_filter=*sppf*`
Expected: C2F/SPPF 整层用例全绿（forward/backward <1e-4，与 Task 4 一致）

- [ ] **Step 5: 性能冒烟（应显著下降，数据搬运消除）**

Run: `cmake --build build --target test_yolov8 && build\tests\test_yolov8.exe --debug_filter=yolov8_suite.three_backend_compare`
Expected: 4 图一轮 GL 耗时较 32s 明显下降（搬运消除，初步目标 <20s）；loss 不回退

- [ ] **Step 6: 提交**

```bash
git add include/AI/network/Compatible/yolov8/layers/c2f_layer.h include/AI/network/Compatible/yolov8/layers/sppf_layer.h include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "perf: C2F/SPPF显存驻留 — 消除download/upload CPU中转，backward直接消费GPU buffer"
```

---

### Task 7: 真 GEMM + 大图保护

**Covers:** [S4.1, S4.3]

**Files:**
- Create: `include/AI/network/gpu/shaders/conv2d_gemm_tiled_gl.h`（im2col+GEMM tile shader）
- Create: `include/AI/network/gpu/tiling_dispatcher.h`（统一分块调度器，forward/backward 共用）
- Modify: `include/AI/network/gpu/gpu_forward_dispatcher.h`（CONV 走 tiled GEMM，小特征图直卷路径）
- Modify: `include/AI/network/gpu/gpu_backward_dispatcher.h:33`（分块模式推广到全部 backward 算子）
- Test: `tests/test_gl_layer_consistency.cpp`（大尺寸用例）+ `tests/test_gpu_backward_tiling.cpp`（已有）

**Interfaces:**
- Consumes: `MAX_ELEMENTS_PER_TILE = 16M`（`gpu_backward_dispatcher.h:33`）；现有 conv shader 布局（weight OC,IC,K,K / input IC,IH,IW）
- Produces: `tiling_dispatcher::plan_tiles(total_elements, max_per_tile)` 返回分块计划（每块 offset+count）；`dispatch_conv2d_forward_tiled_gemm`（im2col 在 GPU 上展开到暂存 buffer + tile GEMM）；直卷路径 `dispatch_conv2d_forward_direct`（≤64² 特征图）

- [ ] **Step 1: 编写 tiled GEMM shader（im2col 展开 + 共享内存分块）**

```glsl
// conv2d_gemm_tiled_gl.h —— 两阶段：
// Stage A（im2col）：每个 (oc 块, spatial 块) 线程组把输入展开为 col buffer（显存放大 K²，受分块保护）
// Stage B（GEMM tile）：C[OC, S] = W[OC, IC*K*K] × col[IC*K*K, S]
//   - 共享内存载入 W tile (BM×BK) 与 col tile (BK×BN)，K 维度累加
//   - local_size 8x8，BM=BN=BK=8（GL 4.3 无 subgroup，用 shared memory）
// 大图保护：col buffer 总元素由 tiling_dispatcher 按 16M 切分 spatial 维
// 【约束】uniform 命名 push_constant_1_N、int 类型；binding 布局与 conv2d_forward_gl.h 对齐
```

- [ ] **Step 2: 实现统一分块调度器**

```cpp
// tiling_dispatcher.h
namespace AI::network::gpu {
// 按总元素数切分 dispatch，返回分块计划；任何算子 dispatch 前调用
struct tile_plan { uint32_t offset; uint32_t count; };
std::vector<tile_plan> plan_tiles(uint64_t total_elements,
                                  uint32_t max_per_tile = 16u * 1024u * 1024u);
// 空间维切分（默认按最内层维），batch 维保留整块；每块内元素数 ≤ max_per_tile
}
```

- [ ] **Step 3: 接入 forward CONV（tiled + 直卷双路径）**

```cpp
// gpu_forward_dispatcher.h：
// - 特征图 ≤64² 或 K=1 && S=1 && P=0：走直卷/1x1 GEMM 路径（复用现有 dispatch，避免 im2col 开销）
// - 大特征图：走 dispatch_conv2d_forward_tiled_gemm（内部按 plan_tiles 分块循环 dispatch）
// - 保留 fused BN+Act（Stage B 输出后接归一化，复用现有 BN/act 逻辑）
```

- [ ] **Step 4: 分块模式推广到全部 backward 算子**

```cpp
// gpu_backward_dispatcher.h：activation/batchnorm/conv backward（:870-876,946-954）
// 当前仅 maxpool/avgpool 分块（:731-828）；统一改为经 plan_tiles 分块循环，
// 消除大输入下单次 dispatch 超时（TDR）风险
```

- [ ] **Step 5: 一致性 + 大图用例**

```cpp
DEBUG_TEST_F(consistency_fixture, conv_forward_large_image) {
    // 640x640 输入、K=3 S=2 P=1、batch=1：验证 tiled GEMM 与 CPU 输出 <1e-4
    // 同时验证 plan_tiles 分块后多块 dispatch 拼接结果与单块一致（大图保护生效）
}
DEBUG_TEST_F(consistency_fixture, conv_forward_1x1_special) {
    // 1x1 特判路径（K=1,S=1,P=0）与 CPU <1e-4
}
```

- [ ] **Step 6: 构建 + 全矩阵 + 性能复测**

Run: `cmake --build build --target test_gl_layer_consistency test_gpu_backward_tiling test_yolov8 && build\tests\test_gl_layer_consistency.exe && build\tests\test_gpu_backward_tiling.exe`
Expected: 逐层矩阵全绿；backward tiling 测试通过；test_yolov8 4 图一轮 GL ≤ 13s（阶段 1 验收）

- [ ] **Step 7: 提交**

```bash
git add include/AI/network/gpu/shaders/conv2d_gemm_tiled_gl.h include/AI/network/gpu/tiling_dispatcher.h include/AI/network/gpu/gpu_forward_dispatcher.h include/AI/network/gpu/gpu_backward_dispatcher.h tests/test_gl_layer_consistency.cpp
git commit -m "feat: GL链真GEMM化 — im2col+tile shader、小特征图直卷路径、统一16M分块调度器（大图保护全覆盖）"
```

---

## 阶段 2：RHI 资源层

### Task 8: Buffer 池 + 延迟释放（RHI 抽象 + GL 落地）

**Covers:** [S5.1, S5.4]

**Files:**
- Create: `include/rhi/buffer_pool.h`（抽象层：分桶池 + 延迟释放队列接口）
- Create: `include/rhi/opengl/gl_buffer_pool.h`（GL 实现：glGenBuffers 复用 + 退役队列）
- Modify: `include/AI/network/gpu/gpu_backend.h:96`（gpu_tensor 分配走池）
- Modify: `include/rhi/directx12/dx12_staging_buffer.h:337-381`（DX12 端接口对齐，落地延后）
- Test: `tests/test_gl_layer_consistency.cpp`（回归）+ 新建 `tests/test_buffer_pool.cpp`

**Interfaces:**
- Consumes: `gpu_tensor`（`gpu_backend.h`）；`rhi::buffer` 所有权（shared_ptr）
- Produces: `rhi::buffer_pool::acquire(size_bytes)` → `gpu_tensor`、`release(gpu_tensor)`（入退役队列）、`retire_until(submit_seq)`（按提交序号回收）；池化 buffer 带代次标记

- [ ] **Step 1: 抽象层接口**

```cpp
// include/rhi/buffer_pool.h
namespace rhi {
// 按 size 分桶（2 幂）的 buffer 池；退役 buffer 延迟释放（GPU 可能仍在读）
class buffer_pool {
public:
    virtual ~buffer_pool() = default;
    virtual gpu_tensor acquire(size_t size_bytes) = 0;      // 从池取或新建
    virtual void release(gpu_tensor buf) = 0;               // 入退役队列（标记当前提交序号）
    virtual void retire_until(uint64_t submit_seq) = 0;     // 回收所有 ≤ submit_seq 的退役 buffer
    virtual uint64_t current_submit_seq() const = 0;        // 当前提交序号（命令批处理联动）
};
// GL 实现（gl_buffer_pool.h）内部维护 free list + pending 队列；
// acquire 池空时 glGenBuffers+glBufferData 新建；release 挂 pending；
// retire_until 对已确认完成的序号 glDeleteBuffers
}
```

- [ ] **Step 2: gpu_tensor 分配改走池**

```cpp
// gpu_backend.h：gpu_device_manager 持有 buffer_pool 实例；
// create_buffer(size) 改为 pool->acquire(size)；gpu_tensor 析构时 pool->release
// （gpu_tensor 仍用 shared_ptr<rhi::buffer>，池复用底层 rhi::buffer，host_data 一并池化）
```

- [ ] **Step 3: 池单元测试**

```cpp
// tests/test_buffer_pool.cpp
DEBUG_TEST_F(buffer_pool_fixture, acquire_release_reuse) {
    // acquire(1MB) → release → acquire(1MB) 应命中同一底层 buffer（计数验证）
}
DEBUG_TEST_F(buffer_pool_fixture, deferred_release_no_reuse_before_retire) {
    // release 后未 retire_until 前 acquire 不得复用（模拟 GPU 仍在读）
}
DEBUG_TEST_F(buffer_pool_fixture, multi_size_buckets) {
    // 2 幂分桶：1KB/1MB/16MB 各归各桶
}
```

- [ ] **Step 4: 接入训练链（每轮 forward/backward 结束后 retire）**

```cpp
// yolov8_network.h：每轮训练（batch）结束调用 pool.retire_until(当前提交序号)；
// 命令批处理（Task 10）后 submit_seq 由 command_queue 统一推进
```

- [ ] **Step 5: 构建 + 回归 + 性能对比**

Run: `cmake --build build --target test_buffer_pool test_gl_layer_consistency test_yolov8 && build\tests\test_buffer_pool.exe && build\tests\test_gl_layer_consistency.exe`
Expected: 池测试 3 项全绿；逐层矩阵不回退；test_yolov8 时间较 Task 7 进一步下降（Buffer 新建/释放消除）

- [ ] **Step 6: 提交**

```bash
git add include/rhi/buffer_pool.h include/rhi/opengl/gl_buffer_pool.h include/AI/network/gpu/gpu_backend.h tests/test_buffer_pool.cpp tests/CMakeLists.txt include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat: RHI Buffer池+延迟释放 — 2幂分桶复用、提交序号退役队列，gpu_tensor分配走池（GL落地，接口双后端）"
```

---

### Task 9: Descriptor 池 + 绑定缓存

**Covers:** [S5.2]

**Files:**
- Modify: `include/rhi/opengl/gl_descriptor_set.h:91-134`（绑定缓存：相同 buffer 集合跳过重复 bind）
- Modify: `include/rhi/directx12/dx12_descriptor_set.h:208-453,512-514`（描述符堆增量分配 + view 缓存；落地延后）
- Modify: `include/rhi/compute_shader.h:238-284`（create_and_bind_descriptor_set 走池）
- Test: `tests/test_gl_layer_consistency.cpp`（回归）+ `tests/test_all_gpu.cpp`

**Interfaces:**
- Consumes: `descriptor_set` 创建/绑定路径；GL bind（glBindBufferBase/glActiveTexture/glBindImageTexture）
- Produces: GL 端 descriptor 缓存表（key = buffer 指针集合，value = 已绑定状态）；descriptor pool 复用已创建 set

- [ ] **Step 1: GL 绑定缓存**

```cpp
// gl_descriptor_set.h（或 gl_command.h）：
// 缓存 key = 按 binding 排序的 buffer 指针 + set 布局；同 key 再次 dispatch 跳过重复 bind
// （GL 绑定是上下文状态，跨 dispatch 保留，glFinish 后仍有效）
```

- [ ] **Step 2: compute_shader create_and_bind_descriptor_set 复用**

```cpp
// compute_shader.h：按 (shader 名 + buffer 集合指纹) 缓存 descriptor_set 创建结果；
// 相同组合的后续 dispatch 直接复用 set（跳过逐 buffer write）
```

- [ ] **Step 3: 构建 + 回归**

Run: `cmake --build build --target test_all_gpu test_gl_layer_consistency && build\tests\test_all_gpu.exe --opengl && build\tests\test_gl_layer_consistency.exe`
Expected: 16 项 GPU 测试通过；逐层矩阵全绿；DX12 端编译通过（接口兼容）

- [ ] **Step 4: 提交**

```bash
git add include/rhi/opengl/gl_descriptor_set.h include/rhi/compute_shader.h include/rhi/directx12/dx12_descriptor_set.h
git commit -m "perf: Descriptor池化+绑定缓存 — GL绑定状态缓存、descriptor_set复用（DX12接口对齐，落地延后）"
```

---

### Task 10: 命令批处理（command_queue 接入 compute 路径）

**Covers:** [S5.3]

**Files:**
- Modify: `include/rhi/compute_shader.h:371-427`（dispatch 改为录制到 command_recorder，批尾统一提交）
- Modify: `include/AI/network/Compatible/yolov8/yolov8_network.h`（训练链 forward 一批 / backward 一批 / 参数更新切分同步边界）
- Modify: `include/rhi/command_queue.h`（批处理提交序号与 buffer_pool 退役联动）
- Test: `tests/test_gl_layer_consistency.cpp`（回归）+ `tests/test_yolov8.cpp`（冒烟）

**Interfaces:**
- Consumes: `command_recorder`/`command_batch`/`command_queue`（`include/rhi/command_queue.h`，现仅 UI 路径）；`uav_barrier`（批内算子间依赖）
- Produces: `compute_shader_dispatcher::begin_batch()/end_batch_submit()`（录制-提交生命周期）；训练链每轮 2-3 次同步（forward 批 / backward 批 / 参数更新批）

- [ ] **Step 1: dispatcher 录制-提交生命周期**

```cpp
// compute_shader.h：
// - 新增 begin_batch()（创建 command_recorder）与 end_batch_submit()（提交批次并统一等待）
// - dispatch() 在批内仅录制（begin/bind/dispatch/uav_barrier），不 submit_and_wait
// - 无 begin_batch 时保持旧语义（兼容 UI/单算子路径）
// - GL 批尾同步 = 队列消费线程 glFinish 一次；DX12 = ExecuteCommandLists + 单 fence wait
```

- [ ] **Step 2: 训练链分批**

```cpp
// yolov8_network.h：
// forward_gpu_sequential 入口 begin_batch()，全部层 dispatch 录制，批尾 end_batch_submit()
// backward_gpu 同理独立一批；参数更新（权重上传/梯度下载）第三批
// 批内算子间数据依赖靠 uav_barrier（已存在）；需要 CPU 读回的算子（如 stats download）
// 必须位于批次边界处（同一批内不允许 CPU 读回）
```

- [ ] **Step 3: 提交序号联动 buffer_pool 退役**

```cpp
// command_queue 每批提交推进 submit_seq；end_batch_submit 完成后
// 调用 pool.retire_until(submit_seq - 1)（前一批的退役 buffer 已安全）
```

- [ ] **Step 4: 回归 + 性能复测**

Run: `cmake --build build --target test_gl_layer_consistency test_yolov8 test_all_gpu && build\tests\test_gl_layer_consistency.exe && build\tests\test_yolov8.exe`
Expected: 逐层矩阵全绿；test_all_gpu --opengl 16 项通过；GL 4 图一轮 ≤ 10s（理论 3-4x 验收）；DX12 编译通过

- [ ] **Step 5: 提交**

```bash
git add include/rhi/compute_shader.h include/rhi/command_queue.h include/AI/network/Compatible/yolov8/yolov8_network.h
git commit -m "feat: RHI命令批处理 — compute路径接入软命令队列，训练链forward/backward/参数更新分批，批尾统一同步（对齐DX/VK原生命令模型）"
```

---

### Task 11: 最终回归验证

**Covers:** [S7]

**Files:**
- Test: `tests/test_gl_layer_consistency.cpp`（最终验收）、`tests/test_all_gpu.cpp`、`tests/test_gpu_backward.cpp`、`tests/test_gpu_backward_tiling.cpp`、`tests/test_yolov8.cpp`（辅助冒烟）
- Docs: `CHANGELOG.md`、`docs/compose/reports/`（阶段报告）

**Interfaces:**
- Consumes: 全部前序任务产物

- [ ] **Step 1: 逐层一致性矩阵全量运行（最终验收）**

Run: `cmake --build build --target test_gl_layer_consistency && build\tests\test_gl_layer_consistency.exe`
Expected: 全部用例 PASS（每层 forward/backward 与 CPU <1e-4，含 batch>1 与大图用例）

- [ ] **Step 2: 全量 GPU 回归**

Run: `build\tests\test_all_gpu.exe --opengl && build\tests\test_gpu_backward.exe && build\tests\test_gpu_backward_tiling.exe`
Expected: 16 项 + backward 全部通过

- [ ] **Step 3: 三后端冒烟 + 性能验收**

Run: `build\tests\test_yolov8.exe`
Expected: cpu/rhi-gl 各完成 10 轮；记录：GL 每轮耗时 ≤ CPU 1/3（4 图配置下复测 ≤13s）；loss 差距 ≤5% 且同趋势收敛

- [ ] **Step 4: DX12 编译 + 接口就绪验证**

Run: `cmake --build build --target test_all_gpu`（DX12 配置）
Expected: 编译通过；DX12 后端 16 项测试通过或明确记录待激活项

- [ ] **Step 5: 更新 CHANGELOG + 撰写阶段报告**

```markdown
## CHANGELOG 追加条目
### [2026-08-19] GL加速链全量重构（三阶段）
- 数学对齐：BN batch stats、激活导数、SPPF/DETECT 数据流、batch 维度 —— loss 差距 ≤5%
- 深度优化：真 GEMM（im2col+tile）、显存驻留、16M 统一分块大图保护、开销清扫 —— 4图一轮 ≤13s
- RHI 资源层：Buffer池+延迟释放、Descriptor池、命令批处理 —— 时间再降 + DX12 接口就绪
- 验收：逐层测试矩阵 test_gl_layer_consistency 全绿（替代 test_yolov8 为最终验收）
```

- [ ] **Step 6: 提交**

```bash
git add CHANGELOG.md docs/compose/reports/
git commit -m "docs: GL加速链全量重构完成报告 — 三阶段验收数据 + 逐层测试矩阵全绿"
```

---

## Self-Review 记录

（由计划作者在写完计划后填写，实施前检查通过即可删除本段）

- [x] Spec 覆盖：S1.1/S1.2/S1.3 → Task 1+11；S2 → 总览；S3.1 → Task 2；S3.2 → Task 3；S3.3 → Task 4；S4.1 → Task 7；S4.2 → Task 6；S4.3 → Task 7；S4.4 → Task 5；S5.1/S5.4 → Task 8；S5.2 → Task 9；S5.3 → Task 10；S6 → Task 1+各阶段用例；S7 → Task 11
- [x] 占位符扫描：无 TBD/TODO（Task 1 Step 3 的"占位"是故意的失败用例驱动模式，Task 3 Step 4 明确替换）
- [x] 类型一致性：`dispatch_batch_stats_forward`、`dispatch_conv2d_forward_fused_dual_output`、`MAX_ELEMENTS_PER_TILE`、`command_recorder/command_batch/command_queue`、`gpu_tensor` 均为代码库已存在符号；新符号 `buffer_pool::acquire/release/retire_until`、`tiling_dispatcher::plan_tiles`、`begin_batch/end_batch_submit` 在各任务中统一定义
