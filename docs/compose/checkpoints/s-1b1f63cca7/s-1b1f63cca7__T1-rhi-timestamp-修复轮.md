# T1-rhi-timestamp-修复轮

生成时间：2026-11-21T13:11:23.845Z
> 会话：s-1b1f63cca7

## 本轮目标
修 dx12_perf_timeline 的 allocator 复用缺陷（每 query 独立 allocator/list；复用前 fence 水位把守）

## 变更文件
- include/rhi/directx12/dx12_perf_timeline.h — submit_query 的 list_index 由 query_index/2 改为 query_index，allocator/list 池由 k_max_slots 扩到 k_query_capacity(=k_max_slots*2)：原实现里 begin(2*slot) 与 end(2*slot+1) 整除后同索引，前一提交仍在飞时 Reset 同一 allocator，属 D3D12 明令禁止的未定义行为
- include/rhi/directx12/dx12_perf_timeline.h — 新增 m_submit_seq/m_signaled_seq/m_fenced_seq/m_list_seq 提交序号水位；submit_query 在 Reset 前若该 allocator 上次提交序号 > m_fenced_seq 则先 signal+wait 收敛；resolve_and_wait 同样把 Resolve 列表纳入水位（m_resolve_seq）
- include/rhi/directx12/dx12_perf_timeline.h — 新增 converge_in_flight()，begin_frame() 与析构改用它（以提交水位判定，而非原 m_in_flight 布尔位），确保跨帧复用前所有在飞 allocator 已被 fence 确认；删除已被水位取代的 m_in_flight 成员
- include/rhi/directx12/dx12_perf_timeline.h — 同步订正头注释 :17-40（池口径、每 query 独立 allocator/list 帧内不复用、collect 一次等待为何足够、水位的真实字段名），消除注释与实现不一致

## 关键决策
- collect() 仍只需等待最后一个 fence 值——已确认正确：所有提交（含 Resolve 列表）都进同一条 DIRECT 队列，Signal 排在其后，fence 达成即代表此前每个列表都已在 GPU 侧执行完；且 submit_query 本身不发 Signal，全帧仅 end_frame + collect 两次 Signal，不存在「每 query 一次 Signal」的 256 次膨胀，故不需要『一次 ExecuteCommandLists 提交多条 query』的替代方案
- 用「提交序号水位」而非「帧序号水位」做复用判据：即便调用方漏掉 begin_frame 或在帧中途 reset() 重开账本，复用判断依然精确，不依赖调用顺序的礼貌
- 水位把守放在 submit_query 的 Reset 之前（唯一的 Reset 点），正常路径（每帧每 query 至多一次、上一帧已在 begin_frame/collect 收敛）不触发等待，故不给热路径引入额外阻塞
- 关闭态零开销靠 MYLIB_PERF_TIMELINE 整体 #if 剥离，本次改动全在该宏内部，未触碰开关形态

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- 真实 DX12 设备上的运行期行为未验证：本轮只做到编译通过 + 关闭态零开销 + 既有两测试不回归；未在真实 GPU 上跑 begin/end/collect 一轮取证（探针仅做语法检查）
- k_query_capacity 从 128 增到 256，allocator+list 对象数翻倍（每帧资源占用上升，创建期开销增加），未实测其对首帧延迟的影响
- 水位判据依赖同队列 FIFO + Signal 排在 ExecuteCommandLists 之后这一 D3D12 语义；若将来本设施改到多条队列提交，该论证需重新推导
- 构建期间与 T2 并发，首次链接遇到文件占用（LNK1104），等 30 秒重试后成功；本轮测试结果取自重试后的构建

## 下一步建议
修复审查轮：复核 submit_query 水位判据与 converge_in_flight 的等价性、collect 单次等待论证、池容量自洽性（k_query_capacity 与 2*slot/2*slot+1 索引上界）
