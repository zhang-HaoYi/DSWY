# T10-backward-diag-质量轮

生成时间：2026-11-20T14:51:19.233Z
> 会话：s-6be2ea3dcb

## 本轮目标
只读定性 test_gpu_backward.exe 的 0xC0000409 崩溃与 MaxPool2d Backward 数值失败，判定是否本轮（buffer_handle/element_count、dx12 device_info、dense HLSL）改动引入的回归，并给出影响面。

## 变更文件
- 无文件变更（本轮只读：read/grep/glob/pwsh 运行既有二进制，未重编、未改源码）

## 关键决策
- 定性结论=(ii) 既有缺陷，本轮新构建只是再次暴露（严格说：连『新构建才暴露』都不成立——10/23 的 Debug 旧二进制上同一失败已存在，今日改动与该失败无因果关系）。
- 失败算子=MaxPool2d backward（不是 conv2d / batch_norm / dense / concat）；断言判 FAIL 在崩溃之前，崩溃是退出期二次事故。
- 机理：GPU 侧 shader 用 SAME padding（pad=pool_size/2），test_gpu_backward.cpp 的 CPU 参考与 manager 的 CPU 回退都用 pad=0，pool=2/stride=2 下必然错位一格；与 buffer_handle::element_count / size_bytes / host_data 预填、dx12 device_info、dense HLSL 反向全部无关。
- 崩溃定性：`All tests completed. Backend: DirectX12` 之后才 0xC0000409（fail-fast），旧 Debug 二进制在同一时点给 0xC0000005（访问违例）→ 属退出期/teardown 崩溃（与该用例断言失败无因果，旧的『退出期 TLS 崩溃』同族）。崩溃码 Release 为 0xC0000409 只是 fail-fast 收尾形态不同。
- 影响面：不影响 T10.3 已过的门（office 两前端 / 回退 memcmp / plan_hash）——该用例走 AI::network::compatible 的 legacy GPU 池化反向，与 V3 office 前后端、回退 memcmp、plan_hash 零交集；且失败仅限测试参考语义，不影响任何门的生产代码路径。
- 建议下一步（最小实验，交父会话决策）：①修 test_gpu_backward.cpp 的 CPU 参考改为 pad=pool_size/2（对齐 shader 与 manager CPU 回退），一处即绿；或 ②若认定 pad=0 才是此 API 契约，则改 pool_backward_{dx,gl}.h 的 pad 并在 compatible_gpu_backend.h:740 与 shader 同步——但 test_gpu_pooling_backward.cpp 的 4 组几何（2x2/3x3s3p0/5x5s5p0/3x3s1p1）是按显式 padding 对拍的，动 shader 风险更大，故推荐 ①。③退出期崩溃另开一条（可用 Debug 老二进制 0xC0000005 + Release 0xC0000409 的对比作为最小复现），与本案解耦。

## 验证方式与结果
实测 1（Release，本轮 22:46 构建）：`build\tests\Release\ai\test_gpu_backward.exe`（注意实际路径在 ai\ 下，非 neural_network\）→ exit=-1073740791 (0xC0000409)；stdout 完整打印到末行 `All tests completed. Backend: DirectX12`；失败用例为 `--- MaxPool2d Backward ---`（input=1x3x8x8 pool=2 stride=2）：`[grad_input] elements=192 max_diff=1.74e+00 @idx=25 cpu=-0.949162 gpu=0.791527`，`cpu[0..3]: 0.000000 0.045466 0.421326 0.000000` / `gpu[0..3]: 0.045466 0.000000 0.421326 0.000000`（前 4 例 MatMul/MaxPool2d Forward/Sigmoid Forward/Conv2d Backward/ReLU Backward 全 PASS，MaxPool2d Backward 之后 Activation Backward PASS）。stderr 仅 `Mismatch at index 0: 0 vs 0.0454656`。无 `<Compatible_GPU> MaxPool backward GPU失败` 告警 → GPU 路径成功返回，非 CPU 回退。
实测 2（对照，2026-10-23 21:46 构建的 Debug 旧二进制，早于今日改动）：`build\tests\Debug\ai\test_gpu_backward.exe` → 同一用例同样 FAIL，数值一字不差 `Mismatch at index 0: 0 vs 0.0454656`，`cpu[0..3]`/`gpu[0..3]` 同；exit=-1073741819 (0xC0000005)，同样在 `All tests completed` 之后崩溃。
代码取证：`include\AI\network\gpu\shaders\pool_backward_dx.h:55` 与 `pool_backward_gl.h:35` 均 `pad = pool_size/2`（SAME 语义，窗口 `in = out*S + k - pad`）；而 `tests\ai\test_gpu_backward.cpp:150` 的 CPU 参考是 `in_idx = (... oy*pool_stride+py ...)`（pad=0）；manager 的 CPU 回退 `include\AI\network\Compatible\compatible_gpu_backend.h:740-741` 同为 pad=0。pool=2/stride=2 时 out(0,0) 在 pad=1 下窗口只剩 (0,0) 一个有效点 → grad[0]=dy[0]，与 GPU 实测 `gpu[0]=0.045466`；pad=0 下窗口 {0,1,8,9} 的 argmax 落在 idx1 → `cpu[1]=0.045466`。数值逐位吻合该语义差。
git 取证：`git status --short -- include/AI/network/gpu ...` 显示本轮改动仅 `include/AI/neural_network/gpu/shaders/dense_shader.h` 等，pool_backward_dx.h / pool_backward_gl.h / gpu_backward_dispatcher.h 均未修改；最近提交 `75501989`。`build\tests\ai\CTestTestfile.cmake:116` 确认该 exe 已注册为 CTest。

## 未完成项
- test_gpu_backward.cpp 的 MaxPool2d Backward CPU 参考仍为 pad=0（未修，本轮禁改源码）
- 退出期崩溃（0xC0000409 / 旧 0xC0000005）未定位到具体 teardown 点，需单开修复轮

## 遗留风险
- 若把 0xC0000409 当作『断言失败导致』去修，会误入错误方向：断言失败只是打印，崩溃在 All tests completed 之后且在旧二进制上同样发生
- 勿动 pool_backward_{dx,gl}.h 的 pad 语义：test_gpu_pooling_backward.cpp 的 4 组几何按显式 padding 对拍，改 shader 会引入真正回归

## 下一步建议
父会话决策：按建议 ①（把 tests\ai\test_gpu_backward.cpp 的 maxpool backward CPU 参考改为 pad=pool_size/2）修一个文件，重跑该 exe 验证 MaxPool2d Backward 转 PASS；退出期崩溃单独登记。
