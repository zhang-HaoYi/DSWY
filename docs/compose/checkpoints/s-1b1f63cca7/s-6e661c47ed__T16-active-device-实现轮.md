# T16-active-device-实现轮

生成时间：2026-12-10T13:47:51.828Z
> 会话：s-6e661c47ed

## 本轮目标
让 compute_context 在初始化成功出口发布 active device，使 v3 纯 compute 路径与 bench 真正产出 GPU 时间轴数据（T12 前置）

## 变更文件
- include/AI/neural_network/compute/compute_context.h — 新增 #include "rhi/active_device.h"；initialize 成功出口（initialized_=true 之后、++generation_ 之前）调 publish_active_device()；shutdown 首行调 withdraw_active_device()；析构补 withdraw_active_device()；新增私有 publish_active_device/withdraw_active_device 与成员 published_device_（共 +83 行）
- tests/ai/neural_network/v3/probe/t16_active_device.cpp — 新增取证探针：发布时机 / 幂等 / 生命周期三轮 / 无设备安全，14 条断言全 PASS
- tests/ai/neural_network/v3/probe/t16_timeline.cpp — 新增端到端时间轴探针：走 GpuExecSession 同形路径跑 3 帧，打印 budget=2/4 两档 plan_hash+bitmap，并提供 --no-device 空时间轴模式
- tests/ai/neural_network/v3/probe/CMakeLists.txt — 追加两个 EXCLUDE_FROM_ALL 探针目标（无 option、无 -D、不改缓存）
- include/mylib/debug_profile.h — 临时置 MYLIB_DEBUG_PROFILE_FORCE=1 做取证，已逐字还原（文件 SHA256 bbf9a285… 与 diff SHA256 0566bf98… 均与改动前一致）

## 关键决策
- 发布点选在 initialized_=true 之后而非设备刚创建时：只有 device+dispatcher+buffer_pool+limits 全部就绪（available() 为真的形态）才对外发布，中途失败不留半成品指针
- shutdown 首行撤销而非末尾：若放末尾，device_.reset() 与 context_->shutdown() 之间的窗口里 get_active_device() 会指向已释放对象
- 槽位被其它非本上下文设备占用时不抢占：属改变既有 UI/CV 宿主行为，严格禁止；只认空槽或自己发布的那一个，withdraw 同样精确回收
- GL 后端不发布：src/ui_rhi/glyph_atlas.cpp 与 rhi_ui_font_impl.cpp 把「无活跃设备」当安全降级信号，且 GL 上下文不保证与 compute 同线程 current；DX12 惰性解析也不认 GL，故 GL 保持不可用（不伪造）
- 不改 rhi 契约：rhi 侧没有清空 active device 的入口，安全性靠在 shutdown 出口自行发布 nullptr 实现，dx12_backend_register.cpp 一字未动

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- bench 目标未能实跑：build\tests\Release\neural_network\bench_inference_v1v2.exe 被并行会话的运行实例长时间占用（PID 35984/35140），LINK1104 无法重链接。改用 t16_timeline 探针在同一条 GpuExecSession 路径上取 bench 两档台账（5952f002b21f1ab6/1d023c569bc19417 与 bb0067336ec62d80/00d2fec441a14819 逐字吻合），但 [BENCH-V3-PLAN-EQ] equal=1 这一行本身未经 bench 实跑复核
- dx12_perf_timeline 的 bind 是一次性的（bind 成功即常驻 m_bound），shutdown 后时间轴不会自动失效。本任务未改该契约（属 rhi 侧，禁改）；单进程内 shutdown→initialize 重建后设备指针变化，已绑定的旧目标理论上可能陈旧。实测三轮 shutdown/initialize 未触发（时间轴只在有帧时才用），但这是遗留风险，建议 T12 或后续在 rhi 侧加 rebind/unbind 入口
- t16_timeline 的 111 条 mark 是逐节点注入一次 submit_and_wait 的观测者效应结果，ms 量级（0.11–49.4ms）大于纯计算时间，不可当性能基线

## 下一步建议
T12 可直接消费本任务成果：compute_context 初始化后 get_active_device() 已非空、perf_timeline.available()==true、timeline 产出 111 条非零 mark。T12 实现时注意 dx12_perf_timeline 无 rebind 入口这一遗留风险；bench 侧仍建议在并行会话空闲后补跑一次 bench 确认 [BENCH-V3-PLAN-EQ] equal=1。
