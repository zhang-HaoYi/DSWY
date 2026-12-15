# T2-rhi-dx12-feature-honest-实现轮

生成时间：2026-11-15T13:06:11.121Z
> 会话：s-f35ec69b56

## 本轮目标
【重启后重建：源=父会话对话记录】修 dx12 supports_feature 虚报，与 dx12_features 特性表逐项一致（C14，用户确认顺手修 DX12）。

## 变更文件
- 重建声明：依对话记录重建
- include/rhi/directx12/dx12_device.h — supports_feature 重写（:341-379）：4项虚报 true→false（raytracing/mesh_shader/variable_rate_shading/sampler_feedback 按表）、3项漏报 false→true（conservative_rasterization/tiled_resources/root_signature_version_1_1 按表）、表外字符串→false；10/10 与表一致
- tests/rhi/test_rhi_dx12.cpp — 新用例 supports_feature_matches_dx12_features_table（:399-442）：运行时 get_dx12_features() 遍历表全部10字段断言+4个表外串false；既有6用例断言零改动
- docs/开发手册/rhi/directx12/dx12_device.md — :291 代码片段、:384 行为详解新增诚实口径段

## 关键决策
（无）

## 验证方式与结果
build/dx12fix 定向构建17个 dx12_device.h 消费者目标全过（exit 0）；ctest 15项14过（唯一红=test_rhi_dx12既存豁免）；新用例 [OK]（7用例5过2红恰为既存X3000）；webui等7/7过；debug_device 装饰器未改（:310-312纯委托）；git status 恰3文件、基线20项零触碰

## 未完成项
- 全仓全量构建 — tests/ai/test_conv_*.cpp 等存在用户并行 AI 基线既存编译错（aligned_allocator），改以定向构建为门禁证据
- test_hlsl_compile — 仓库既状未注册 CTest（tests/rhi/CMakeLists.txt:128-132）

## 遗留风险
- dx12_backend.h↔dx12_device.h 循环包含致实现只能按表镜像，漂移由新用例兜底
- 全仓门禁会被 AI 基线既存编译错污染，后续轮次按基线口径甄别

## 下一步建议
质量轮
