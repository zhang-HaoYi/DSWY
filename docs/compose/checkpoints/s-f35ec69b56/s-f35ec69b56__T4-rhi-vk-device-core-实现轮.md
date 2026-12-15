# T4-rhi-vk-device-core-实现轮

生成时间：2026-11-15T12:55:15.666Z
> 会话：s-f35ec69b56

## 本轮目标
T4 vk 后端 device 核心三子步骤：T4a context/device（instance+C15 validation 注入+适配器/三队列族+特性查询+context 生命周期）、T4b resources/upload/overflow（buffer/texture/sampler 原生实现+staging 往返+C4 溢出三接口与端到端触发链路+数值一致性）、T4c buffer_pool/vram_monitor/device_info/supports_feature（2 幂分桶/LRU/延迟退役、自分配跟踪显存口径、真实 limits 查询、C14 诚实口径）+ vk_features 表真实填充 + C12 手册同批

## 变更文件
- include/rhi/vulkan/vk_utils.h — 新增：C15 validation 全链（请求判定 env 覆盖/debug 默认、VK_LAYER_PATH best-effort 注入须先验 manifest 存在、layer/扩展缺失显式失败、debug_utils 回调落 print 体系+进程级 error/warning 计数器）、texture/buffer/texture_usage→Vk 枚举映射、三队列族挑选与适配器打分选型、vkGetPhysicalDeviceFeatures2 特性查询（14 字段口径含核心保证项）、vk_gpu_core 共享核心（分配跟踪+immediate submit+幂等 shutdown）、host↔device-local staging 拷贝助手
- include/rhi/vulkan/vk_context.h — 新增：vk_context 实现 context 五纯虚面；initialize 七步链（validation 请求→layer/扩展校验→vkCreateInstance→messenger→适配器选型→逻辑设备三队列+真实 pEnabledFeatures→内部命令池→vk_features 表落地+进程缓存）；任一步失败显式 false+幂等清理（C15 禁止静默跳过）
- include/rhi/vulkan/vk_device.h — 新增：vk_device 全套工厂（buffer/texture/sampler/fence/semaphore 真实现，T5–T8 抛 not_implemented 类信号）、supports_feature 按 vk_features 表诚实返回（C14）、get_device_info 全字段真实 vkPhysicalDeviceLimits/MemoryProperties 查询、upload/download_buffer_to_gpu（含批量覆写一次就绪等待）、T5 三队列族访问器、vk_fence/vk_semaphore 原生同步对象
- include/rhi/vulkan/vk_resources.h — 新增：vk_buffer（VkBuffer+VkDeviceMemory、map/unmap 非 coherent flush/invalidate、host/device-local 双路径、C4 溢出三接口覆写：release 销毁原生对象保留 C++ 对象身份、ensure 按原参数重建、构造期 initial_storage_released 免 churn）、vk_texture（layout 状态机 UNDEFINED→TRANSFER→SHADER_READ、staging 上传/读回带屏障、原生校验显式失败）、vk_sampler
- include/rhi/vulkan/vk_buffer_pool.h — 新增：照单全收 buffer_pool.h gpu_tensor 反向依赖；2 幂分桶+热优先复用+pending 延迟退役+LRU 驻留预算（release_storage 卸载对象保留）+空闲总数超限物理驱逐（池纪元+1）+OOM 跨桶救援（_unlocked 防自死锁）+溢出状态机（85/80 滞回、pct<0 保持）+stats 含 evicted 关键字
- include/rhi/vulkan/vk_vram_monitor.h — 新增：total=VK_EXT_memory_budget heapBudget（回退 DEVICE_LOCAL 堆容量）、used=本后端自分配跟踪（本机硬件报告固定缺陷不入账，hardware_report 仅诊断）、query_usage 相对变化自洽
- include/rhi/vulkan/vk_backend.h — 工厂真实化：register 工厂与 create_vulkan_context 经 detail::create_vk_context_instance()（声明在头/实现在 src，保持本头不含 Vulkan SDK 头）返回真实 vk_context；vk_features 改进程级运行时缓存（set/get，T4 起按真实查询填充）；vk_backend_not_implemented_message 保留不再抛出；头注释同步
- src/rhi_vulkan/vk_backend_register.cpp — 定义 detail::create_vk_context_instance()（include vk_context.h）；注释更新为 T4 工厂语义
- tests/rhi/test_rhi_vk_context.cpp — T4a 门禁：生命周期幂等/shutdown 后 get_device 显式抛错/重新初始化、validation 注入一致性+messenger 计数、layer 缺失显式失败负向（VK_LAYER_PATH 指空目录）+恢复、适配器与三队列族有效、特性表进程缓存一致；每用例末尾断言 validation error==0
- tests/rhi/test_rhi_vk_resources.cpp — T4b 门禁：host-visible map 往返、staging device API 往返+批量读回、device-local 内部 staging 拷贝往返、纹理上传读回逐像素一致（layout 迁移可观测）、sampler 原生、C4 溢出状态机+使用期数值一致性、溢出端到端五阶段（10%→95%→回池释放→复用→10% 恢复→-1 保持）数值逐字节一致+在用缓冲不被驱逐+句柄非 NULL
- tests/rhi/test_rhi_vk_buffer_pool.cpp — T4c 池门禁 9 用例（复用/延迟退役/分桶/统计/2幂共享/LRU 驻留预算对象保留/状态机纯函数/OOM 跨桶救援+纪元/监视器相对自洽：分配32MB used恰+32MB、used≤total）
- tests/rhi/test_rhi_vk_device_info.cpp — T4c：get_device_info 与独立重查 limits/memoryProperties 逐项一致、C14 三方一致（supports_feature==表==独立重查 features2+扩展枚举，核心保证项恒 true，表外字符串全 false）、supports_texture_format 与 FormatProperties 一致（r8g8b8 诚实 false）、fence/semaphore 原生状态
- tests/rhi/CMakeLists.txt — 注册 4 个 vk 测试（mylib_add_simple_test+rhi_vulkan+Vulkan::Vulkan 链接+ENVIRONMENT MYLIB_RHI_VK_VALIDATION=1 与 VK_LAYER_PATH=<vcpkg bin>;debug/bin（从 Vulkan_LIBRARY 推导、\; 转义防列表切分））+ 加入 _RHI_ALL_TESTS 补链 foreach
- tests/rhi/test_rhi_register_fallback.cpp — 断言③⑤从 T3 骨架期 backend_not_implemented 更新为 T4 真实工厂语义（③create(vulkan) 成功返回未初始化 vk_context；⑤create_with_fallback 成功或抛含「Vulkan 后端已注册」的不回退错误，均不得「未注册」）——工厂真实化的必然连带（不在禁止清单，登记为偏差）
- docs/开发手册/rhi/vulkan/{vk_utils,vk_context,vk_device,vk_resources,vk_buffer_pool,vk_vram_monitor}.md — C12 同批新增 6 份手册（定位/依赖/类型/API/行为详解/常见问题，含 C4 触发链路与 used 口径决策）
- docs/开发手册/rhi/vulkan/vk_backend.md — 更新：真实工厂语义、vk_features 进程缓存与运行时填充、5.2 注册≠可用表（T4 行）、API 表、待确认清单闭环

## 关键决策
（无）

## 验证方式与结果
T4a 门禁（ctest -R test_rhi_vk_context，环境 MYLIB_RHI_VK_VALIDATION=1+VK_LAYER_PATH=vcpkg bin）：4/4 绿——Validation: ON、messenger_created>0、设备 RTX 5060 Laptop GPU/API 1.4.357、队列族 graphics=0 compute=2(独立) transfer=1(独立)（T5 三队列就绪）、layer 缺失负向 initialize 显式失败+恢复成功、全程 vk_validation_error_count()==0（warning 也是 0，输出无任何 <VK_Validation> 行）。T4b 门禁：test_rhi_vk_resources 7/7 绿——host-visible/staging/device-local(内部拷贝)/纹理逐像素四条往返数值一致；溢出端到端五阶段日志可见「95% 进入溢出→10% 退出」，使用期 !is_storage_released+句柄非 NULL+数值逐字节一致（不复刻 GL 驱逐在用缓冲缺陷），validation error==0。T4c 门禁：test_rhi_vk_buffer_pool 9/9 绿（含 LRU 驻留≤2 幸存者为后归还者、OOM 跨桶 1×2MB 纪元+1、监视器分配32MB→used 恰+32MB→释放回落、hardware_report 诊断 budget=7130MB heapUsage=2MB 不入账）、test_rhi_vk_device_info 4/4 绿（device_info 与独立重查逐项一致 wg_size=1024/ssbo_max=4294967295/vidmem=7898MB、C14 三方一致、表外 false、格式诚实 false）。全量回归：tests/rhi 26 项 ctest → 24 绿，2 失败均为已知豁免（test_rhi_dx12 vector_add/grayscale X3000 既存；test_rhi_buffer_pool 属 tests/ai 因用户并行 aligned_allocator 基线未编译 Not Run，与 T4 前基线一致）；test_rhi_register_fallback 带 vk 构建绿、novk 构建（MYLIB_RHI_WITH_VULKAN=OFF）重配置+编译+运行绿。git status 领地核对：本轮改动仅 include/rhi/vulkan/、src/rhi_vulkan/、tests/rhi/{4 新文件,CMakeLists,test_rhi_register_fallback}、docs/开发手册/rhi/vulkan/；AI 基线（include/AI、src/AI、tests/ai、examples、docs/开发手册/ai）零触碰；include/rhi 抽象头（context/device/resources/buffer_pool）零改动（C2）。构建命令：cmake --build build --config Release --target <4 vk tests>（期间并行车道 LNK1104 竞态 3 次，等待其构建结束后重试通过）；测试：ctest --test-dir build -C Release。

## 未完成项
- Debug 配置（_DEBUG 默认开 validation 路径）未在 Debug 构建树实跑 —— 共享构建树为 Release，C15 门禁经 MYLIB_RHI_VK_VALIDATION=1 Release 强制通道完成；Debug 默认路径的实跑留 T9/最终质量轮
- vk 纹理压缩格式（BC1-7）的 upload/readback 未覆盖 —— vk_format_texel_size 对压缩格式返回 0 走显式失败路径，T4 范围外（手册已如实标注）
- AI 层（gpu_backend.cpp/compute_context_vram.cpp）的 vk_buffer_pool 接线未做 —— C10 用户并行基线零触碰，属后续任务（池对 gpu_tensor 反向依赖已照单收好）
- tests/rhi/test_rhi_register_fallback 断言③⑤语义更新 —— 工厂真实化必然连带，已改并双构建验证绿，需父会话知悉（T3 检查点丢失，此为偏差登记）

## 遗留风险
- 共享 build/ 与用户并行 v3 车道持续竞态：本轮 LNK1104 出现 3 次（mylib_message.lib 等被并行 MSBuild 占用），需等其构建结束后重试——后续轮次同策略
- layer 发现链：exe 按名加载到 System32 系统 loader（其同目录无 vcpkg manifest），VK_LAYER_PATH 由测试 CMake 从 Vulkan_LIBRARY 推导注入；T10 宿主/预览进程需同样设置 VK_LAYER_PATH 或改用 vcpkg loader，否则 C15 显式失败（这是设计行为非缺陷）
- vk_vram_monitor used=自分配跟踪口径：若未来要全局显存水位需先修 hardware heapUsage 本机固定缺陷（当前 hardware_report 仅诊断不入账）
- 溢出模式下 pool 新建缓冲走 initial_storage_released（免分配再释放），与 GL「构造后立即 release」终态等价但路径不同——后续质量轮如对照 GL 源码需知此差异（已在手册 vk_buffer_pool/vk_resources 记录）
- test_rhi_register_fallback 的 T3 骨架断言已按 T4 语义重写；若父会话按 T3 检查点核对会看到差异（检查点丢失背景下以本轮为准）

## 下一步建议
T5 rhi-vk-command：开工前先产出 ①resource_state→VkImageLayout→(stage,access) 映射表评审 ②render_pass/framebuffer 缓存键设计评审（G/H 两项先行）；vk_command/vk_command_pool/vk_command_queue/vk_render_pass 落地 + 负向 barrier 测试 + vk_submitter（以 T1 command_type 对照表为基准）
