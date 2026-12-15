# T10-open-state-质量轮

生成时间：2026-12-10T12:39:16.903Z
> 会话：s-6e661c47ed

## 本轮目标
只读独立验收 T10「开态可测性」实现轮：不采信实现者自述，用自建探针与实跑逐项核对三态语义/零开销/C2位级门/必保4值/timeline双态/禁区红线/注释规范/工作区卫生，并独立裁定「生产路径 timeline 仍空」的归属。

## 变更文件
- 无源码改动：include/mylib/debug_profile.h 曾两次临时插入 `#define MYLIB_DEBUG_PROFILE_FORCE 1` 行取证开态，每次取证后逐字删除；SHA256 回到 BBF9A285C7D259AD981B3A71EFA166553106B44FA62B2EE0731F5AD9A066D9B3（与开工前一致），git diff 该文件仍为 39/4，无 FORCE 1 残留行。
- 构建产物改动（可重建）：开态重建后又全部重建回关闭态，executor.obj/gpu_executor.obj/profile_layer.obj 尺寸精确回到 13801109/12669298/6260。
- 临时探针全部落在 %TEMP%\q10\（probe.cpp / probe_tl.cpp + 独立 CMake 工程），仓库内零残留；自己跑 bench 产生的 v3_profile.{json,csv,_frames.csv} 已删除。

## 关键决策
- A 三态全部自测通过：未定义+Release=0/0/TL0、未定义+Debug=1/1/TL1、FORCE=1+Release=1/1/TL1、FORCE=0+Debug=0/0/TL0、外部 -DMYLIB_V3_PROFILE=1 覆盖=1/1/TL1、外部V3=1+FORCE=0 仍 1/1（外部优先）、FORCE=2 触发 C1189 #error@debug_profile.h(66)、仅 MYLIB_PERF_PROFILE 时 TL=1 而 V3/DBG=0（原语义保留）。
- 「未定义+Release」与改前逐字等价：原 `#ifdef _DEBUG/1/#else/0` 结构完整保留，只是整体嵌进 FORCE 的 #else 分支；FORCE 未定义时展开路径与旧版完全相同。
- B 零开销未被破坏：executor.obj / gpu_executor.obj / profile_layer.obj 对 __prof、prof_frame_ms、next_profile_frame_seq_、timeline_sink、perf_timeline 全部 0 命中；灵敏度对照 V3R1003 命中 8 / 4 / 0，与申报数字逐一吻合。
- C C2 位级门两态都过：关闭态与 FORCE=1 开态均输出 diff=0 outputs=1 fnv1a64=116892407060c9e3，指纹跨构建逐字一致。
- D 必保 4 值两态全保：关闭态 dc1972e3b1876bbb / 9e329b572655bcbb / bb0067336ec62d80 / bench b2=5952f002b21f1ab6+1d023c569bc19417、b4=bb0067336ec62d80+00d2fec441a14819 且两档 equal=1；开态重建后同四项逐字不变、两档 equal=1。开态未污染任何 hash。
- E timeline 双态自建探针取证（%TEMP% 独立工程，真实 DX12，非复用实现轮证据）：attach=1（set_active_device 已发布）⇒ available=1、backend=dx12、3帧×4mark=12 条、标签 f0_node0..f2_node3 单调成组、数值 0.014–0.774 ms 全非零；attach=0（未发布）⇒ available=0、backend=none、timeline:[]、退出码 0 不崩不抛不伪造。
- E 核心裁定独立成立：bench 开态实跑（--device rhi，真 DX12 设备）v3_profile.json 的 timeline 仍为 []。根因自证：src/rhi_dx12/dx12_backend_register.cpp:32-46 的 resolve_active_dx12_target 走 rhi::get_active_device()；全仓 set_active_device 调用者只有 src/CV/gpu/gpu_backend.cpp:3700、include/rhi/debug/debug_layer.h:103、include/UI/Window/adapter/dx12_window_adapter.h:76/100/130（+ src/rhi/active_device.cpp:9 定义），v3 纯 compute 与 bench 均不调。实现轮「生产路径 timeline 仍空」的自述属实，属既有 rhi 设备发布时机问题，归 T16，不判 T10 失败。
- F C6 成立：include/rhi/debug/perf_timeline.h 的 include 段只有 ../../mylib/debug_profile.h 与 <atomic>/<cstdint>/<vector>，AI/ 匹配数 = 0，rhi 仍不依赖 AI。
- F C10 成立：git diff --numstat bench_inference_v1v2.cpp = 539/7，与 T9 时逐字一致。
- F 公开 API 无法用 git 验证：profile_layer.h 与 .cpp 均为未跟踪文件（git 从未提交，ls-files 报 did not match），不存在基线 diff，因此「公开签名一行未动」只能靠阅读判断，不能作为可复核证据。
- G 新增注释合规：debug_profile.h 与 perf_timeline.h 的全部 + 行中 `**`/反引号/三围栏/emoji 命中 0；profile_layer.cpp 中 T10 明确新写的四段注释（:203-225、:440-450、:585-606、:618-626）同样干净。
- H 卫生：实现轮报 535 与实测不符——我开工时实测 537；但 533（开工前）+ 4 = 537 与其「新增 4 个未跟踪文件」自洽。4 个新文件中两个是正经交付物 include/AI/neural_network/v3/run/profile_layer.h(19:22:57) 与 src/.../profile_layer.cpp(19:41:14)，无任何临时探针/运行目录残留，不判 FAIL。

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
- profile_layer.h / profile_layer.cpp 是未跟踪文件，公开 API 稳定性与「只改注释」的自述无法用 git 基线复核，只能靠阅读判断——这是本任务最实质的验收盲区。
- C7「顶层 CMakeLists.txt 与 cmake/ 零改动」在字面口径下不成立（CMakeLists +35/-2、Variables.cmake +7）。虽经 mtime(2026-11-28) 与内容（Vulkan T3 接线、无 T10 关键词）判定非本轮，但若父会话按字面验收会误判。
- timeline 数值量级 0.014–0.774 ms 与实现轮申报的 0.009–0.8 ms 同量级但非逐字相同（探针调用形态不同：我用 3 帧×4 mark 纯打点，实现轮为测试桩路径），不作为不符项，但跨轮数字不可直接相减。
- DX12 时间轴每节点 submit_and_wait 的观测者效应仍在（dx12_perf_timeline.h 文件头自述），attach=1 时 12 次打点本身会改变被测对象；T12 用它取热点时需注明。
- 我在 %TEMP% 建的探针工程依赖仓库 build/ 下的 Release 静态库；若后续任何人 clean 重建，该探针需重新链接才能复跑。

## 下一步建议
父会话据本结论决定：T10 实现轮判通过（A–E 全绿、G/H 合规、C6/C10 成立），需注意三项非阻塞问题——(1) C7 字面不空：CMakeLists.txt +35/-2 与 cmake/Variables.cmake +7 存在改动，但 mtime 2026-11-28、内容为 Vulkan T3 接线、零 DEBUG_PROFILE/FORCE 字样，非本轮产物，建议在方案里把 C7 表述改成「本轮零改动」而非「工作区为零」；(2) 公开 API「一行未动」缺少可复核证据，因 profile_layer.h/.cpp 从未入库，建议后续把这两个文件纳入版本控制以恢复可审计性；(3) timeline 生产路径仍空已确认属 T16，建议 T16 质量门直接复用我这次的探针口径（attach=1 应得 12 条、0.014–0.774 ms、backend=dx12）。
