# rhi-vulkan-backend

> 状态：**v2 修订版**（评审 A–Q 已全部并入），待定稿裁决
> 初稿：2026-11-15 · 修订：2026-11-15（v2）
> 会话：s-f35ec69b56（session-01b0b8b6-ac7b-4abc-9fd9-0c8728b4fe51）
> 路线裁定（v2）：全部路线 1，一条串行链 + 末尾全量最终质量轮；**并行批次 P0 = DX12 车道（T1→T2 串行）∥ vk 车道（T3 起步）**，两车道文件交集为零、构建树隔离；硬屏障：T5 开工前 T1 的 command_type 对照表必须就绪，T9 开工前 T1/T2 必须全部闭环。随后 T4→T5→T6→T7→T8 严格串行，T9、T10、T11 收口，最终质量轮覆盖 T1–T11（含 DX12/GL 全量回归）。

---

## 0. 目标与范围

为 include/rhi 从零接入 Vulkan 后端，使调用方在 RHI 路径不变的前提下即可启用 vk（注册 backend_type::vulkan，auto 顺序 Windows=dx12→vk→gl、Linux=vk→gl，未编译时自动跳过），内部全部以 Vk 原生对象编写以取最佳能力（含必须项 VRAM 溢出管理），完整度按「DX12 ∪ GL 能力并集」逐维度对齐、不新增共同缺口；配套落地用户确认的两处 DX12 修复（dx12_submitter 桩→真实实现、supports_feature 虚报→与 dx12_features 一致）。抽象层只加不改（仅新增带默认实现的虚函数/重载：pipeline_layout 带参重载、swapchain resize），着色器首选 **shaderc**（封装 glslang）做运行时 GLSL→SPIR-V + spirv-reflect 出统一反射，同时保护库内既有 HLSL/GLSL 双管线；**debug 构建默认开启 Vulkan Validation Layer 并以零 error 为门禁**。Windows 首期验收，Linux 只保证少改动与可构建；验收 = 镜像 test_rhi_dx12 用例集的 vk 测试 + register_fallback 动态口径 + 云杼模型预览 vk 直绘（预览的 GPU 直绘由 include/engine 自管，只动 UI 外引擎分支）；开发手册 docs/开发手册/rhi/vulkan/ 与头文件同批同构产出。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 对外 API 对齐、RHI 路径不变即可启用 vk** | 调用方代码不因启用 vk 而改调用路径；vk 经标准注册/工厂进入，能力差异由 RHI 抽象抹平 | 云杼预览与既有测试的调用面除注册点/后端菜单外零修改；新增接口均带默认实现 |
| **C2 抽象层只加不改** | include/rhi 既有纯虚签名一律不动，只新增带默认实现的虚函数/重载，DX12/GL 零连带修改（T1/T2 明确列出的修复除外） | **开工时对 include/rhi 提取纯虚签名快照（脚本提取 `virtual ... = 0;` 行），每轮 diff；新增带默认实现的虚函数不计入违规，但须登记偏差台账**；DX12/GL 源码 diff 仅含 T1、T2 列出的修复 |
| **C3 vk 内部原生编写** | vk 后端直接使用 VkDevice/VkCommandBuffer/VkDescriptorSet/VkImage 等原生对象实现，不为对齐 DX12/GL 引入中间翻译层 | include/rhi/vulkan/ 全部实现文件直接消费 Vulkan 类型；完整度矩阵 vk 列按原生能力取值 |
| **C4 VRAM 溢出管理为必须项** | 抽象层接口**已存在**：`buffer::set_overflow/ensure_storage/release_storage`（resources.h:44-51 默认空实现，GL 覆写 gl_resources.h:167-225，DX12 未覆写）→ vk 直接覆写，**不新增接口**；且必须明确触发链路（对齐 GL 的调用方路径），不得「实现了但无人调用」 | vk 覆写三接口有专项测试；**端到端触发用例**证明调用方路径能触发溢出卸载与恢复 |
| **C5 完整度 = DX12 ∪ GL 并集对齐** | 50 维度矩阵逐项标注 vk 实现/N/A；凡 DX12 或 GL 有的能力 vk 不得留空缺；不新增任何共同缺口 | 最终质量轮逐行核对矩阵，vk 列无未解释空格；双方共同缺口（render_pass 桩、query 缺失等）在 vk 侧按原生能力补齐或标注差异理由 |
| **C6 保护 HLSL/GLSL 双管线** | 着色器改动不得破坏 DX12 的 HLSL 路径与 GL 的 GLSL 路径 | test_rhi_dx12、test_hlsl_compile、test_rhi_opengl、test_rhi_fp16_ext_probe 全绿 |
| **C7 运行时 GLSL→SPIR-V** | vk 后端 create_shader(GLSL) 运行时编译 SPIR-V 并反射为 shader_reflection_data；**开工前先产出「GLSL/SPIR-V → shader_reflection_data 映射规则表」并评审**；不建离线 .spv 资产管线 | 映射规则表评审通过后实现；**表内字段逐项一致，跨 API 语义差异项（set/binding/location 等）在显式白名单中逐条有据**；仓库无 .spv 资产与编译脚本 |
| **C8 平台与 auto 顺序** | Windows 首期；auto 顺序 Win=dx12→vk→gl、Linux=vk→gl；无 vulkan-loader 时构建自动跳过 vk，保证 Linux 少改动 | context_factory 顺序可验证；缺依赖的 Linux 配置照常生成构建且既有测试不受影响 |
| **C9 注册≠可用：register_fallback 动态口径** | 区分两个概念：**注册状态**（is_backend_registered）与**可用性**（create 是否成功）。test_rhi_register_fallback 断言两条：①未注册后端必须抛「未注册」类异常；②已注册后端**不得**抛「未注册」（骨架期可抛 backend_not_implemented 或其他初始化异常，独立于 backend_not_registered）。**context_factory：T3–T8 期间已注册但创建失败不回退、直接抛错；T10 验收前再评审回退策略**（避免 auto 测试口径随任务推进漂移） | 带 vk 与不带 vk 两种构建下该测试均绿；骨架期 create(vulkan) 抛 backend_not_implemented 而非 backend_not_registered；回退策略评审记录在案 |
| **C10 不碰用户并行基线** | AI/neural_network 等 50 项用户并行改动全程零触碰 | 每轮质量轮对比开工基线 git status，变更清单不含基线内路径 |
| **C11 DX12_已知缺损问题.md 不作缺损依据** | 该文档问题归因 UI 库 rhi-dx12 实现错误，不计入任何缺损矩阵；其教训中**经规范核实成立的**（冗余 layout 转换非法、描述符错误表现为全白、swapchain OUT_OF_DATE 重建）仅作参考注意项。**原「vk 与 GL 同为 Y 向下 NDC」系错误认知，v2 已整条移除**（见决策 Y 修正） | 方案与验收矩阵不引用该文档作为 RHI 层缺损来源；全文无「vk 与 GL 同向」类表述 |
| **C12 开发手册同批同构** | 每个新增 vk 头文件**在其所属任务的实现轮内**同批产出 docs/开发手册/rhi/vulkan/*.md；T11 只做清单核对与总览更新，不重写 | vk 头文件清单与手册文件清单一一对应核对（T11 执行） |
| **C13 submitter 双侧真实化** | dx12_submitter 桩→真实实现；vk_submitter 真翻译 recorded_command；命令覆盖面对齐 gl_submitter 已支持的 command_type 面；**T1 交付 command_type 对照表（写入 include/rhi/directx12/README.md），T5 的 vk 侧对照以该表为基准口径** | dx12 侧无「只计数/返回 false/恒空」路径；双侧各有测试；command_type 逐项对照表无未解释项 |
| **C14 supports_feature 诚实口径** | vk 按 vkPhysicalDeviceFeatures 诚实返回；顺手修 DX12 虚报使其与 dx12_features 一致 | 两后端 supports_feature 与各自特性表逐项一致断言；DX12 测试回归绿 |
| **C15 Vulkan Validation Layer 必开** | debug 构建**默认注入 VK_LAYER_KHRONOS_validation + VK_EXT_debug_utils 消息回调落日志**（T4 起）；layer 缺失时**显式失败，禁止静默跳过**。layout 状态机、barrier stage/access、render pass 依赖、对象生命周期类错误大量只在 validation 中暴露，不开 validation 则 T5/T6/T8 的质量轮审查无效 | T4–T8、T9 与最终质量轮质量门统一含「**validation 零 error**（warning 逐条解释入偏差台账）」；T5 含**负向测试**（故意构造非法 barrier，断言 validation 报错/断言触发） |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| vk 后端代码 | 0 文件（全仓零 Vk 调用，仅 6 处 backend_type::vulkan 枚举预留 + glfwVulkanSupported 探针） | include/rhi/vulkan/ 全套头文件（对齐 DX12/GL 各 16 头的功能面）+ src/rhi_vulkan 注册 TU |
| 注册与 auto 顺序 | 未注册，create(vulkan) 抛异常（test_rhi_register_fallback:104-113 断言）；Win auto=dx12→gl | 注册成功；Win=dx12→vk→gl、Linux=vk→gl；未编译时自动跳过；**注册≠可用语义明确（骨架期抛 backend_not_implemented）** |
| vk 测试 | 0 | 镜像 test_rhi_dx12 全集（vector_add/grayscale/直绘/upload-download 往返/反射）+ VRAM 溢出端到端 + deferred submit --vulkan + submitter 翻译用例 + **MSAA 专项用例** |
| Validation Layer | 未接入 | debug 构建默认注入 + 消息回调落日志 + 全门禁零 error + 非法 barrier 负向测试 |
| 云杼模型预览 | 后端菜单 auto/dx12/gl，无 vk | 后端菜单含 vk，vk 直绘出图（与 dx12 直绘同级证据） |
| 开发手册 | docs/开发手册/rhi/vulkan/ 不存在 | 与 include/rhi/vulkan/ 头文件一一同构（T4–T8 同批产出，T11 核对） |
| dx12_submitter | 桩：submit 只计数、submit_recorder 返回 false、try_dequeue/wait_dequeue 恒空（dx12_command_queue.h:76-103） | 真实实现 + 三队列衔接测试绿 + command_type 对照表交付 |
| dx12 supports_feature | 虚报 true（dx12_device.h:351-362 与 dx12_features:25-28 矛盾） | 与 dx12_features 逐项一致 |
| vcpkg 图形依赖 | 无任何 vulkan 项（仅 opengl/glew/glfw3/sdl2/directx-headers/directx-dxc） | **shaderc（封装 glslang）+ spirv-reflect + vulkan-loader + vulkan-headers + vulkan-validationlayers**（spirv 相关以本机 vcpkg 已验证存在的 port 为准） |
| 抽象层短板 | pipeline_layout 创建无参、framebuffer 无附件接口、swapchain 无 resize 虚函数、semaphore 空壳 | 只加不改新增：pipeline_layout 带参重载、swapchain 默认 no-op resize；semaphore 由 vk 自建子类；DX12/GL 现状不变 |

## 3. 明确不做

- 不解耦 buffer_pool.h 对 AI/network/gpu/gpu_backend.h 的反向依赖（vk 照单全收，解耦另立任务）
- 不做 UI 库（include/UI、src/ui_rhi）的 vk 适配；**云杼模型预览的 GPU 直绘由 include/engine 自行管理，ui 仅提供窗口构建与 GPU 直绘控件依赖（预览无 HUD）**，T10 只动 include/engine 侧与窗口接缝，不引入 UI 库大规模改动
- 不做 Metal / webui 后端变更
- 不建离线 .spv 资产编译管线
- 不修 DX12_已知缺损问题.md 所列问题（归因 UI 库）
- 不改抽象层既有纯虚签名
- Linux 首期不作验收平台（仅保证少改动与可构建）
- 不做光追/网格/VRS 等 DX12 README 标 🔧 的高级特性
- 不修 CONTEXT.md 已挂账的「DX12 compute 全零」「LNK2001 按口径不修」等既有问题

## 4. 关键决策

- 完整度口径 = 对外 API 对齐（RHI 路径不变即可启用 vk）+ 内部 vk 原生编写取最佳能力 + VRAM 溢出管理必须
- 抽象层只加不改：仅新增带默认实现的虚函数/重载，既有纯虚签名不动；**开工时建立纯虚签名快照作 diff 基准（C2）**
- pipeline_layout：新增带 create_info 的重载（默认实现忽略参数回落旧路径），vk 覆写真建 VkPipelineLayout（含 set layout + push constant ranges）
- swapchain resize：新增默认 no-op 虚函数，vk 覆写；DX12/GL 保留各自专属路径
- semaphore 空接口不动，vk 自建子类长原生能力
- render_pass/framebuffer：vk 后端内部按 create_info 惰性创建/缓存 VkRenderPass、VkFramebuffer，不加抽象层附件接口；**缓存键设计先行评审**（见 T5）
- resource_state↔VkImageLayout：vk 内部维护每个 image 的真实 layout 状态机，transition 时算「当前 layout→目标态映射 layout」barrier 杜绝冗余转换；对外枚举不动；**开工前先产出 resource_state→VkImageLayout→(pipeline stage, access mask) 映射表并评审（见 T5）**
- 着色器：**首选 shaderc**（vcpkg port shaderc，封装 glslang，C++ API 简单）做运行时 GLSL→SPIR-V + spirv-reflect 出统一 shader_reflection_data；HLSL 输入经 glslang HLSL 前端（shaderc HLSL 语言模式）作可选路径；保护既有 HLSL/GLSL 双管线；**开工前先产出反射映射规则表并评审（见 T7）**
- submitter：dx12_submitter 桩修复为真实实现 + vk_submitter 真翻译 recorded_command，命令覆盖面对齐 gl_submitter；**T1 交付 command_type 对照表，T5 以它为基准口径**
- **并行批次 P0（v2 新增）：T1→T2（DX12 车道）∥ T3（vk 起步）并行开工**；文件交集为零（T1 动 directx12/ 与 triple 测试，T2 动 dx12_device.h 与断言，T3 动 CMake/注册/骨架）；**构建树隔离**：DX12 车道使用独立临时构建目录（收尾时删除），避免并发编译互踩；屏障：T5 前 T1 对照表就绪、T9 前 T1/T2 闭环
- 平台与顺序：Windows 首期；auto 顺序 Win=dx12→vk→gl、Linux=vk→gl；无 vulkan-loader 自动跳过以保证 Linux 少改动
- register_fallback 改动态口径 + 注册≠可用语义（骨架期 backend_not_implemented；开发期创建失败不回退，T10 前评审回退策略）
- supports_feature：vk 诚实按 vkPhysicalDeviceFeatures + 顺手修 DX12 虚报（用户定制）
- **Validation Layer：debug 构建默认注入、零 error 门禁、缺失显式失败（C15）**
- 开发手册：T4–T8 各任务实现轮随头文件同批产出；T11 只核对清单 + README/CHANGELOG/CONTEXT 总览更新
- 验收方案 1：镜像测试 + register_fallback + 云杼预览 vk 直绘；**预览的 GPU 直绘由 include/engine 自管，T10 主要动 include/engine 侧，UI 仅窗口/直绘控件接缝**
- buffer_pool.h AI 反向依赖先不动（用户确认方案 1）
- DX12_已知缺损问题.md 不作缺损依据；其教训中经核实成立的（冗余 layout 转换、描述符白屏诊断、OUT_OF_DATE 重建）作参考注意项
- **Y 方向修正（v2 硬伤修复）**：按规范逐段推导——**GL：NDC y 向上、屏幕原点左下 y 向上；VK：NDC y 向下、屏幕原点左上 y 向下（viewport 不翻转）；DX12：NDC y 向上、经 viewport 翻转到屏幕原点左上 y 向下**。即 VK **屏幕方向与 DX12 一致、与 GL 相反**，VK **NDC 与 GL 相反**。原方案「vk 与 GL 同为 Y 向下 NDC」为错误认知（源自 DX12_已知缺损问题.md），已从 C11/风险/T8 全部移除；UI 投影按 VK 自身符号逐段推导，不复用 GL 分支、也不默认复用 dx12 分支，以像素级截图用例为准

## 5. 风险

- shaderc/vulkan-loader/vulkan-validationlayers 引入 vcpkg 增加构建时长与体积；本机 vcpkg_installed 已有 spirv 工具链可参考但未入本仓依赖
- **validation layer 运行时可用性依赖 vcpkg vulkan-validationlayers 或系统 Vulkan SDK；缺失必须显式失败（T4 注入逻辑），禁止静默跳过导致门禁失效**
- dx12_submitter 真实化可能暴露三队列衔接的隐藏缺陷，需 test_command_queue_triple 全量回归
- 云杼引擎分支改动可能与用户并行改动相邻，需按开工基线甄别归属
- VkRenderPass/VkFramebuffer 惰性缓存的键（create_info 规范化哈希）设计不当会对象泄漏或缓存爆炸——**缓存键设计先行评审**
- 回缓冲 acquire/present layout 切换与 VK_ERROR_OUT_OF_DATE/SUBOPTIMAL 重建是经典出错点
- **Y 方向：错误认知「vk 与 GL 同向」曾写入初稿（源自 DX12_已知缺损问题.md），v2 已按规范修正；残留风险是实现者沿用错误认知导致 UI 上下颠倒——T8 以像素级截图用例自动判定兜底**
- MSAA 在 vk 可原生真实实现而 DX12/GL 是桩，会形成能力差——按「内部原生取最佳能力」允许，矩阵须标注「vk 原生实现，DX12/GL 桩」，T9 配 vk MSAA 专项用例
- Linux 构建在无 Vulkan SDK 环境必须自动跳过 vk，否则破坏「少改动」约束
- vk_submitter 真翻译需覆盖 gl_submitter 的 command_type 面，漏项会导致 CPU 批路径在 vk 上静默丢命令——以 T1 对照表为基准口径
- **并行批次 P0 期间两车道共用工作区：文件交集已排除，但必须构建树隔离（DX12 车道独立临时构建目录，收尾删除），否则并发编译互踩**

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

> 并行批次 P0：**T1→T2（DX12 车道）∥ T3（vk 车道）**，各自闭环后按屏障汇合；T4 起严格串行。质量门中「validation 零 error」自 T4 起统一适用（C15）。证据文件（截图/日志）按第 8 节归档。

### T1 · rhi-dx12-submitter-real（DX12 车道）

**路线：** 路线 1
**改动意图：** 把 dx12_submitter 从桩修成真实实现（用户确认「dx12 修复桩为真实实现」）：submit(batch) 实际提交、submit_recorder 真翻译 recorded_command、try_dequeue/wait_dequeue 真行为，三队列执行与跨队列 fence 衔接；命令覆盖面对齐 gl_submitter 已支持的 command_type 集合（逐项对照）。**交付物含 command_type 对照表，写入 include/rhi/directx12/README.md（C13），作为 T5 的 vk 侧基准口径。**
**涉及范围：** include/rhi/directx12/dx12_command_queue.h、include/rhi/directx12/README.md（对照表）、include/rhi/command_queue.h（仅消费，不改签名）、tests/rhi/test_command_queue_triple.cpp（扩展）
**并行说明：** 与 T3 并行；文件与 T3 零交集；**使用独立临时构建目录（收尾删除）**，不与 vk 车道并发共用 build/

**质量门：**

- [ ] dx12_submitter 无「只计数/返回 false/恒空」路径（grep 验证）
- [ ] command_type 逐项对照表落盘 README，无未解释项
- [ ] test_command_queue_triple 扩展用例绿
- [ ] DX12 既有测试全量回归绿（独立构建目录内）

### T2 · rhi-dx12-feature-honest（DX12 车道）

**路线：** 路线 1
**改动意图：** 修 dx12 supports_feature 虚报（用户确认「顺手修 DX12」）：dx12_device.h:351-362 对 raytracing/mesh_shader/VRS/sampler_feedback 返回 true 与 dx12_features:25-28 的 false 矛盾，改为与特性表逐项一致。
**涉及范围：** include/rhi/directx12/dx12_device.h、相关测试断言
**并行说明：** DX12 车道内 T1 之后执行，仍与 vk 车道并行；独立构建目录

**质量门：**

- [ ] supports_feature 与 dx12_features 逐项一致断言
- [ ] DX12 测试回归绿
- [ ] debug_device 装饰器透传不受影响

### T3 · rhi-vk-skeleton（vk 车道）

**路线：** 路线 1
**改动意图：** 建立 vk 后端构建与注册骨架：vcpkg 引入 **shaderc（封装 glslang）+ spirv-reflect + vulkan-loader + vulkan-headers + vulkan-validationlayers**；根 CMake 增 MYLIB_RHI_HAS_VULKAN（与目标存在条件严格一致，禁止按目标传播）；新增 src/rhi_vulkan 模块（注册 TU，仿 src/rhi_dx12 的 1TU 结构与非目标平台 return 模式）；backend_registry/force_register_all 前向声明与分支；context_factory auto 顺序改 Win=dx12→vulkan→gl、Linux=vulkan→gl（未注册后端跳过）；**注册≠可用语义落地：骨架期 create(vulkan) 抛 backend_not_implemented（独立于 backend_not_registered），开发期创建失败不回退直接抛错（C9）**；test_rhi_register_fallback 改双断言动态口径；tests/rhi 补链与目标门禁。
**涉及范围：** vcpkg.json、CMakeLists.txt:106-123、cmake/Variables.cmake:196-210、src/CMakeLists.txt、src/rhi_vulkan/{CMakeLists.txt,vk_backend_register.cpp}、include/rhi/vulkan/vk_backend.h、include/rhi/backend_registry.h:50-53、include/rhi/force_register_all.h:56-66、include/rhi/context.h:226-343、tests/rhi/test_rhi_register_fallback.cpp:104-113、tests/rhi/CMakeLists.txt
**并行说明：** 与 T1→T2 并行起步；文件与 DX12 车道零交集；构建树隔离期间用主 build/（DX12 车道让出）

**质量门：**

- [ ] 带 vulkan 与不带 vulkan 两种配置均配置+编译通过
- [ ] register_fallback 两种构建全绿（双断言：未注册抛「未注册」；已注册不抛「未注册」）
- [ ] 骨架期 create(vulkan) 抛 backend_not_implemented（语义验证）
- [ ] auto 顺序在 context_factory 可验证
- [ ] **MYLIB_RHI_HAS_VULKAN 不进入 INTERFACE_LINK_LIBRARIES / INTERFACE_COMPILE_DEFINITIONS（不按目标传播，Q）**
- [ ] 基线外零意外改动

### T4 · rhi-vk-device-core

**路线：** 路线 1
**改动意图：** vk instance/physical device/device/queue 生命周期与 context 初始化（适配器选择、队列族挑选、特性/属性查询）、device 全套资源工厂、buffer/texture/sampler 原生实现、staging 上传/读回、VRAM 溢出管理（必须项；**接口已存在，直接覆写 + 明确触发链路，对齐 GL 调用方路径，C4**）、vk 版 buffer_pool（照单全收 AI 反向依赖）、vk_vram_monitor、get_device_info 真实查询、supports_feature 按 vkPhysicalDeviceFeatures 诚实返回；**debug 构建注入 VK_LAYER_KHRONOS_validation + debug_utils 回调落日志，缺失显式失败（C15）**。
**任务内子步骤与中间门禁（D）：**
- T4a context/device：instance、适配器选择、队列族、特性查询、context 生命周期 — 门禁：初始化测试绿 + validation 零 error
- T4b resources/upload/overflow：buffer/texture/sampler、staging 往返、VRAM 溢出三接口与触发链路 — 门禁：往返测试绿 + **溢出端到端触发用例绿**
- T4c buffer_pool/vram_monitor/device_info/supports_feature — 门禁：池与监视统计断言绿、device_info 真实查询、supports_feature 一致
**涉及范围：** include/rhi/vulkan/{vk_context.h,vk_device.h,vk_resources.h,vk_buffer_pool.h,vk_vram_monitor.h,vk_utils.h}、src/rhi_vulkan/、docs/开发手册/rhi/vulkan/（本任务产出的头文件对应手册）

**质量门：**

- [ ] context 初始化/资源工厂/上传读回往返测试绿
- [ ] VRAM 溢出卸载与恢复专项 + **端到端触发链路**测试绿（C4）
- [ ] get_device_info 数值来自真实 vkPhysicalDeviceLimits 查询
- [ ] supports_feature 与 vkPhysicalDeviceFeatures 一致（C14）
- [ ] **validation 零 error（warning 逐条解释入偏差台账）；layer 缺失时初始化显式失败（C15）**
- [ ] DX12/GL 既有测试不回归

### T5 · rhi-vk-command

**路线：** 路线 1
**改动意图：** command pool/buffer（含 allocator 复用语义）、录制 begin/end、draw/dispatch/copy/clear、内部 layout 状态机 barrier（对外 resource_state 不动，杜绝冗余转换）、render_pass/framebuffer 按 create_info 惰性创建与缓存、fence/延迟提交/submit_deferred、三队列（graphics/compute/copy + 跨队列衔接）、vk_submitter 真翻译 recorded_command（**以 T1 的 command_type 对照表为基准口径**）。
**开工前评审（两项先行，G/H）：**
- ① resource_state→VkImageLayout→(pipeline stage, access mask) **映射表**并评审——映射表逐项覆盖、未定义转移必须断言失败
- ② render pass/framebuffer **缓存键设计**评审锁定——键覆盖附件格式/load-store-op/sample count/初始与最终 layout 全集并规范化哈希；缓存设上限或引用计数清理
**任务内子步骤与中间门禁（D）：**
- T5a 录制/同步：pool/buffer、begin/end、draw/dispatch/copy/clear、fence/deferred、三队列 + 映射表落地 + **负向测试（故意构造非法 barrier，断言 validation 报错/断言触发）** — 门禁：录制提交同步测试绿 + 负向测试绿 + validation 零 error
- T5b render_pass/framebuffer 惰性缓存 — 门禁：重复 begin 不重复创建 + **销毁后无泄漏**
- T5c submitter 真翻译 + 三队列衔接 — 门禁：对照表无未解释项
**涉及范围：** include/rhi/vulkan/{vk_command.h,vk_command_pool.h,vk_command_queue.h,vk_render_pass.h}、docs/开发手册/rhi/vulkan/

**质量门：**

- [ ] 映射表评审记录在案，逐项覆盖、未定义转移断言失败（G）
- [ ] 缓存键设计评审记录在案；重复 begin 不重复创建 + 销毁后无泄漏（H）
- [ ] 命令录制/提交/同步/三队列衔接测试绿
- [ ] layout 状态机断言无冗余/非法转换；**非法 barrier 负向测试触发 validation 报错（B）**
- [ ] vk_submitter command_type 对照表（以 T1 表为基准）无未解释项（C13）
- [ ] **validation 零 error（C15）**

### T6 · rhi-vk-pipeline

**路线：** 路线 1
**改动意图：** pipeline_layout 带 create_info 重载的覆写（VkPipelineLayout 创建需 set layout + push constant ranges，重载默认实现回落旧路径保证 DX12/GL 零影响）、图形/计算 PSO、描述符 layout/set/pool（pool reset 按 vk 原生能力真做，DX12/GL 是桩——按 C3/C5 取原生）、push constant 等价路径、动态状态。
**任务内子步骤与中间门禁（D）：**
- T6a layout/PSO：带参重载覆写 + 图形/计算 PSO — 门禁：创建/绑定/绘制链路测试绿
- T6b descriptor：layout/set/pool + reset 真实现 + push constant — 门禁：描述符可见性测试绿 + PS 常量色自检
**涉及范围：** include/rhi/vulkan/{vk_pipeline.h,vk_descriptor_set.h}、include/rhi/device.h（仅新增带默认实现的 create_pipeline_layout 重载，属 C2 允许的只加不改）、docs/开发手册/rhi/vulkan/

**质量门：**

- [ ] pipeline 创建/绑定/绘制链路测试绿
- [ ] 描述符写入→绘制可见性测试绿（防「清屏正常但全白」类错误，带 PS 常量色自检诊断路径）
- [ ] push constant/root constant 等价路径测试绿
- [ ] device.h 新增默认实现对 DX12/GL 零影响（回归绿 + 纯虚快照 diff 仅含允许项）
- [ ] **validation 零 error（C15）**

### T7 · rhi-vk-shader

**路线：** 路线 1
**改动意图：** 运行时 GLSL→SPIR-V 编译路径（**首选 shaderc**，C++ API 简单）、spirv-reflect 映射到统一 shader_reflection_data、着色器变体（宏）编译缓存、可选 HLSL 输入（glslang HLSL 前端/shaderc HLSL 模式）；不动 DX12 HLSL 与 GL GLSL 既有管线。
**开工前评审（E）：** 先产出「GLSL/SPIR-V → shader_reflection_data **映射规则表**」并评审——GL 的 location 与 VK 的 set/binding 语义不同（UBO/SSBO binding 无 set 概念），**表内字段一致 + 跨 API 语义差异显式白名单**，不追求无条件「逐项一致」。
**涉及范围：** include/rhi/vulkan/{vk_shader.h,vk_shader_reflection.h,vk_shader_variant.h}、docs/开发手册/rhi/vulkan/

**质量门：**

- [ ] 映射规则表评审记录在案（E）
- [ ] GLSL→SPIR-V 编译+反射测试绿：**映射规则表内字段逐项一致，白名单差异项逐条有据**
- [ ] 变体缓存测试绿
- [ ] C6 双管线保护：test_rhi_dx12/test_hlsl_compile/test_rhi_opengl/test_rhi_fp16_ext_probe 全绿
- [ ] **validation 零 error（C15）**

### T8 · rhi-vk-swapchain

**路线：** 路线 1
**改动意图（v2 修正）：** surface 层（Windows SDL2 HWND→VK_KHR_win32_surface，GLFW 路径保留可扩展以兼顾 Linux）、swapchain acquire/present、新增默认 no-op resize 虚函数的覆写与 OUT_OF_DATE/SUBOPTIMAL 重建、semaphore 自建子类、vsync 控制、attach_to_window 覆写；Linux surface 改动最小化。**Y 方向：VK 的 clip→NDC→viewport 三段 Y 符号逐段显式推导（VK NDC y 向下、viewport 不翻转、屏幕原点左上）；UI 投影按 VK 自身符号处理，不复用 GL 分支、也不默认复用 dx12 分支，以像素级测试为准。**
**涉及范围：** include/rhi/vulkan/{vk_swapchain.h,vk_surface.h}、include/rhi/resources.h（仅新增默认 resize 虚函数）、include/rhi/sdl2/、include/rhi/glfw/、docs/开发手册/rhi/vulkan/

**质量门：**

- [ ] acquire/present/resize/OUT_OF_DATE 测试绿
- [ ] **上红下蓝三角形截图验证（自动判定用例）：VK 下红色在上；坐标系层面与 DX12 viewport 行为一致（屏幕左上原点 y 向下）、与 GL 行为相反（原点左下 y 向上）；三段符号推导表与规范一致（A）**；截图按第 8 节归档
- [ ] Windows 窗口直绘出图
- [ ] **validation 零 error（C15）**
- [ ] 无 vulkan 构建下新增默认实现零影响（回归绿）

### T9 · rhi-vk-tests

**路线：** 路线 1
**改动意图：** 镜像 test_rhi_dx12 用例集到 vk（vector_add/grayscale/直绘/upload-download 往返/shader 反射）、VRAM 溢出与 buffer_pool 用例（镜像 test_dx12_buffer_pool，含端到端触发）、deferred submit 增 --vulkan 路径、submitter 翻译与三队列用例、**MSAA 专项用例（vk 原生 rasterization_samples>1 真实路径；DX12/GL 为桩不测，矩阵标注「vk 原生实现，DX12/GL 桩」，F）**；tests/rhi/CMakeLists 增 vk 目标门禁（Vulkan_FOUND）与补链。**开工前提醒：T1/T2 必须已闭环（并行屏障）。**
**涉及范围：** tests/rhi/test_rhi_vk*.cpp、tests/rhi/CMakeLists.txt、docs/开发手册/rhi/（测试数据/基线若有）

**质量门：**

- [ ] vk 全部新用例在带 vulkan 构建下绿
- [ ] **vk 用例运行期间 validation 零 error（C15）**
- [ ] DX12/GL 既有测试全绿（无回归）
- [ ] 无 vulkan 构建下测试配置照常、无红

### T10 · rhi-vk-example

**路线：** 路线 1
**改动意图：** 云杼模型预览接入 vk 后端。**预览使用 include/engine，GPU 直绘由 engine 自行管理；ui 仅提供窗口构建与 GPU 直绘控件依赖（预览无 HUD）——改动主要落在 include/engine 侧与 preview_app 接缝，不引入 UI 库大规模改动（用户确认无纠缠、允许改动）**；后端菜单扩展为 auto/dx12/vk/gl；以「vk 直绘跑通」作为与 dx12 直绘同级的验收证据。
**涉及范围：** include/engine（GPU 直绘管理侧）、examples/云杼/模型预览/preview_app.cpp、UI 窗口/直绘控件接缝（小）

**质量门：**

- [ ] 预览在 vk 后端直绘出图（运行日志/截图证据，按第 8 节归档）
- [ ] auto 顺序 dx12→vk→gl 生效
- [ ] dx12/gl 既有切换不回归
- [ ] **UI 库（include/UI、src/ui_rhi）零改动或仅接缝级改动（diff 证明）**
- [ ] **context_factory 回退策略在此任务前完成评审并落地（C9）**

### T11 · rhi-vk-docs

**路线：** 路线 1
**改动意图（K 澄清）：** 手册在 T4–T8 各任务实现轮内已随头文件同批产出（C12）；**T11 不重写手册**，只做：vk 头文件↔手册清单核对、更新 include/rhi/README.md 后端状态表（Vulkan 🔧→✅）、include/rhi/directx12/README.md（submitter 真实化与 supports_feature 修复记录）、CHANGELOG.md 与 CONTEXT.md 条目。
**涉及范围：** docs/开发手册/rhi/vulkan/（仅核对）、include/rhi/README.md:296-303、include/rhi/directx12/README.md、CHANGELOG.md、CONTEXT.md

**质量门：**

- [ ] vk 头文件清单与手册文件清单一一对应核对通过
- [ ] README 后端状态表更新
- [ ] CHANGELOG/CONTEXT 有 vk 接入与 DX12 两处修复条目

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 最终质量轮检查清单（固定项，M）

- [ ] 所有 test_rhi_* 在带 vk 构建下全绿
- [ ] 无 vk 构建（缺依赖配置）下既有测试全绿
- [ ] **validation 零 error（warning 逐条解释入偏差台账）**
- [ ] 完整度矩阵（50 维度）逐行核对，vk 列无未解释空格
- [ ] vk 头文件 ↔ docs/开发手册/rhi/vulkan/ 清单一一对应
- [ ] DX12/GL 全量回归绿（含 T1/T2 修复面）
- [ ] C2 纯虚签名快照 diff：仅含允许项，新增默认实现虚函数均已登记偏差台账
- [ ] 证据路径归档存在性复核（第 8 节）
- [ ] 基线 git status 对比（C10：用户并行 50 项零触碰）

## 8. 证据归档约定（N）

- 截图/日志等证据文件落 **本会话正式检查点目录下的 `evidence/` 子目录**，命名 `<任务号>-<说明>.png|log`（如 `T8-present.png`、`T10-vk-preview.png`）；正式检查点目录路径以 `longrun {action:"checkpoint"}` 返回值为准，不自行拼接
- 各任务检查点的「验证方式与结果」小节以**相对路径**引用对应证据文件
- 最终质量轮按第 7 节清单复核证据存在性；证据缺失视为门禁未通过

## 9. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里；C2 新增的带默认实现虚函数也登记于此）

## 10. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [2026-11-15T03:56:26.991Z] vulcan-validationlayers 依赖获取必须由父会话内联执行：(1) 用户明确指示「vcpkg 包安装需要你来干，子代理没有这个权限」——安装类命令在子代理会话会被其守卫拦截，不可派发；(2) 当前链路是 curl 经本地代理下载 VVL 源码包（--ssl-no-revoke 绕过 schannel 吊销检查）→ SHA512 对照端口预期哈希 → 置入 E:/Environment/c++/vcpkg/downloads → vcpkg install --classic 离线构建，属 T3 的依赖前置而非实现内容；(3) 代理与直连均不可用的下载问题只能由父会话在有用户通道的条件下处理。此为依赖获取的例外内联，实现轮仍全部走子代理。
- [2026-11-15T04:04:11.979Z] vulkan 依赖获取链续（父会话专属，理由同前条）：VVL 1.4.341 构建失败根因为装机 vulkan-headers 停在 1.4.328 而 ports 树为 1.4.341（classic 不自动升级已装依赖）；需 curl 经代理下载 Vulkan-Headers 与 Vulkan-Utility-Libraries 1.4.341 源码包（SHA512 对照端口哈希）→ 置入 vcpkg downloads → 显式升级 headers → 重建 VVL。安装/下载类命令子代理无权限，只能父会话内联；实现轮仍全部走子代理。
- [2026-11-15T04:13:29.699Z] VVL 依赖策略改为 overlay 固定 1.4.328.0（父会话内联，安装链专属）：本 vcpkg 版本 classic 模式对已装包不做版本比对（显式请求升级 vulkan-headers@1.4.341 仍按已装 1.4.328 跳过，无 --reinstall 开关），remove+重装会级联 vulkan-loader/vulkan-meta/vulkan-tools/volk/vku 六包且需补多个 1.4.341 源码包，爆炸半径大。改为 overlay 端口 pin VVL@1.4.328.0：与装机 headers/loader/spirv 全栈同代（同属 2026-02 SDK），tarball 已在缓存（SHA512 自洽），依赖全数已装，零级联零下载，满足 C15（validation layer 运行时存在即可）。overlay 目录写入 E:\Environment\c++\vcpkg\overlay-ports\（环境工具链目录，非工作区）。实现轮仍全部走子代理。
- [s-f35ec69b56] T1-rhi-dx12-submitter-real-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T1-rhi-dx12-submitter-real-实现轮.md
- [s-f35ec69b56] T1-rhi-dx12-submitter-real-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T1-rhi-dx12-submitter-real-质量轮.md
- [s-f35ec69b56] T1-rhi-dx12-submitter-real-修复轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T1-rhi-dx12-submitter-real-修复轮.md
- [s-f35ec69b56] T1-rhi-dx12-submitter-real-修复审查轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T1-rhi-dx12-submitter-real-修复审查轮.md
- [s-f35ec69b56] T2-rhi-dx12-feature-honest-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T2-rhi-dx12-feature-honest-实现轮.md
- [s-f35ec69b56] T2-rhi-dx12-feature-honest-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T2-rhi-dx12-feature-honest-质量轮.md
- [s-f35ec69b56] T3-rhi-vk-skeleton-实现轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T3-rhi-vk-skeleton-实现轮.md
- [s-f35ec69b56] T3-rhi-vk-skeleton-质量轮 → C:\Users\QQ302\AppData\Local\Temp\dsh-checkpoints\s-f35ec69b56\T3-rhi-vk-skeleton-质量轮.md
- [s-f35ec69b56] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-f35ec69b56（本次 9 个文件，载体共 9 个）
