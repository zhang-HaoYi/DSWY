# T1-rhi-timestamp-修复审查轮

生成时间：2026-11-21T13:45:42.362Z
> 会话：s-1b1f63cca7

## 本轮目标
复核 allocator 复用缺陷修复是否闭环

## 变更文件
- 无代码改动（只读轮）；仅写本检查点

## 关键决策
- 修复闭环：旧缺陷（begin/end 别名同一 allocator，仍在飞时 Reset）已被 D3D12 调试层对照实验证实为真缺陷（id=552 报 3 条），修复后同一驱动路径 0 错误
- list_index=query_index + 池 256，begin 用 2*slot、end 用 2*slot+1，上界 255<256，无别名、无越界（静态断言编译通过）
- Reset 点全库仅 2 处（submit_query:401 / resolve_and_wait:455），两处均有 m_list_seq / m_resolve_seq > m_fenced_seq 前置 signal+wait 守卫；复位/析构/begin_frame 均无绕过路径
- collect 单次等待正确：Resolve 列表 Execute 后 ++m_submit_seq 并 m_resolve_seq=... → signal() 覆盖到该序号 → wait_once 达成即 Resolve 已执行完，Map 读到的是本帧值（实测 frame1/frame2 数值随时间推进、非过期）
- 新发现（低–中）：collect 的 ResolveQueryData 覆盖 [0, m_query_count)，而 m_query_count 是「高水位」；若某 slot 只 begin 未 end（submit_query 失败路径 / T2 早退），会 Resolve 从未执行过 EndQuery 的索引，调试层报 id=1319 错误。修复前同源存在，非本轮引入；建议按 slot 成对 Resolve 或只 Resolve 已闭合区间
- 新发现（低）：池从 128 翻到 256，bind() 期一次性建全部 allocator+list。实测 256 套 ≈ 197MB 常驻私有内存（vs 128 套 ≈ 99MB）、首次建池 58–83ms，且发生在首次 available()/begin_frame()，会落在首帧测量里；建议报告排除首帧或改为惰性/预建
- C7 字面口径未满足但不归因本轮：git diff -- CMakeLists.txt cmake/ 有 40 行增（Vulkan/T3），两份文件 mtime 为 2026-11-15，早于 T1 今日全部改动，diff 内 0 处 perf 标记
- 关闭态零开销成立：两库对 10 个 schema 串 ASCII/UTF16 双编码均 0 命中，且灵敏度对照有效（mylib_rhi.lib 'fence_wait_count'=11、mylib_rhi_dx12.lib 'DX12_Command_Buffer'=88、profile-on 探针 obj 'perf_timeline'=121/'timeline_mark'=328）

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- collect 的 ResolveQueryData 高水位区间包含未执行查询（调试层 id=1319）；debug 构建会刷错误，release 下被跳过槽位不影响数值
- 256 套池使首帧多付 ~60–140ms 与 ~100MB 常驻；若 T5 报告取首帧会污染口径
- 本设施非线程安全，正确性依赖 T2 的 g_tl_mutex 串行化
- 退出期进程级槽位不置空，~dx12_perf_timeline 之后若仍有静态析构触及槽位为理论 UAF（当前无此类调用者）

## 下一步建议
修复轮提出的三项重点复核全部通过，可关闭该缺陷。遗留：① collect 的 Resolve 区间应改为按已闭合 slot 成对下发（消除 id=1319）；② 池 256 的建池成本建议在 T5 报告中排除首帧或在 init 期预建；③ T2 的 timeline_begin_frame 未检查 begin_frame 返回值（安全不受影响，但收敛失败后账本会继续沿用）；④ 退出期 install 槽位从不置空，~dx12_perf_timeline 后若仍有静态析构触碰槽位属理论 UAF（当前无调用者，登记即可）；⑤ 该修复未在真实 v3 GPU 执行体上端到端取证，仍沿用独立设备探针
