# T2-v3-profile-质量轮

生成时间：2026-11-21T14:00:32.653Z
> 会话：s-1b1f63cca7

## 本轮目标
只读复核 T2 v3 性能调试层（编译期开关 + 退出期直接 I/O + 四类证据 + CSV/JSON 双写）

## 变更文件
- 无代码改动（只读轮）

## 关键决策
- C1 字符串零足迹 PASS：用 36 条 profile 专属 token 扫 profile_layer.obj(6161B)/mylib_ai_neural_network_v3_executor.lib/test_v3_profile_layer.exe，0 命中；灵敏度对照 V3R1003/intraop_subtask_scope/blocks_dispatched 在 lib 命中 6 条，证明检索有效。exe 内唯一 [v3-profile] 属测试自身字面量（上下文可证）
- profile_layer.obj 关闭态确为空 TU：无 .text/.rdata/.pdata 段名、6.1KB 全为编译器命令行+PDB 路径+头文件路径+std typed-IL 元数据，但残留 profile/v3/neural_network/AI 四段命名空间串 ⇒ 实现者『不留函数名/类型名』表述过强
- C1 源码级有真漏：executor.cpp 全文 0 条 #if，prof_frame_ms 在 1372-1374 无条件计算；gpu_executor.cpp:499 无条件 ++next_profile_frame_seq_，:623 无条件成员；三处 lambda 多捕获一个 bool(prof)，executor.obj 残留 __prof ×3 / prof_frame_ms ×1
- 开启态确有构建与运行：C:/Users/QQ302/AppData/Local/Temp/mylib_v3_profile_on 三件产物（csv 281B/json 1053B/frames 85B，21:15:12）+ exit_smoke/exit_smoke2，schema 串存在 ⇒ ON 可编译可跑；但当前工作树已回退为 0（profile_switch.h 21:15:15 改写、obj 21:15:46、exe 21:16:20），build/ 下无任何 ON 产物（findstr schema id 全仓 0 命中），我无法独立重建 ON
- CSV/JSON 同源属实：cells_of + fmt_ms 单一路径（profile_layer.cpp:209-238），两侧共用；我独立解析 ON 产物：13 字段 × 2 行、mismatches=0、顶层键序 schema/row_fields/frame_fields/rows/frames/timeline、行内字段序与 k_row_fields 完全一致
- 并发度采样可信但作用域有限：task_scope 在池任务 lambda 内进出（executor.cpp:882/959/981），active.fetch_add + atomic_max 单调取峰 ⇒ 不漏峰；实测 conv peak=8（blocks=8）、内联 peak=1。但只按 (帧,节点) 计，回答不了『池整体未被用满』；且 begin_node_pool 在执行器锁内做 make_unique+字符串分配（锁内堆分配，观测者效应）
- 传输级证据缺失（必须修）：V3PROF_NOTE_UPLOAD/V3PROF_NOTE_DOWNLOAD/note_upload/note_download 全仓 0 个调用点 ⇒ g_transfers 恒 0 ⇒ upload_bytes/download_bytes 在 CPU 与 GPU 两条路径永远 0，T5 的『上传/下载字节与次数』分段拿不到数据
- T1 适配段确认默认构建从未编译：perf_timeline.h 自身把 MYLIB_PERF_TIMELINE 缺省定义为 0，profile_layer.cpp:31-38 的 __has_include && MYLIB_PERF_TIMELINE 双前提因此恒假，attach_rhi_timeline() 落 615 行恒 false 兜底；且全仓无任何 attach_rhi_timeline()/set_timeline_sink() 调用者 ⇒ JSON timeline 恒 []，GPU 时间轴『消费 T1』当前不可达
- C4/C8/C9 PASS：git diff --stat 对 include/runtime src/runtime、v3 processors/train/loss/data（src 与 include 两侧）、inference/infer_rev.h 均空
- 改动面 PASS：executor.cpp +48/-21、gpu_executor.cpp +49/-0、src CMakeLists +4/-0、tests CMakeLists +31/-0；未碰 conv2d_operator.*（mtime 11-10，diff 无 profile 字样）、未碰 bench_inference_v1v2.cpp（mtime 20:22，早于 T2，diff 无 profile 字样）
- ctest 登记与回归 PASS：Test #191 test_v3_profile_layer；ctest -C Release 两项全过；手跑 test_executor_parity(diff=0)、test_executor_delivery_stats(3 tests PASS)、test_executor_stress(diff=0) 均 PASS
- on/off 位级硬门在单构建内退化：OFF 构建的 #else 分支两侧都无 layer（profile_layer.h 关闭态连类型都不存在），diff 恒 0 ⇒ ctest 里这条硬门形同虚设；跨构建只能靠人工比对指纹。当前 OFF 构建实测 fnv1a64=116892407060c9e3 与检查点自述一致（可复核一半），ON 侧指纹在任何产物/日志中均无留存
- 退出期并发风险：~layer→flush_now→emit_all 读 rows/frames 与排序都不持 impl_->mu，而 close_sample 持锁 push；write_json 还会锁 g_tl_mutex（跨 TU 静态析构顺序 UB）；by_key/open_frames/samples 只增不减

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
修复轮：①把 prof_frame_ms 计算与 next_profile_frame_seq_ 自增纳入 V3PROF 开关；②补 note_upload/note_download 在 GPU 上传下载点的调用（或删掉该字段避免假数据）；③给 demo/bench 入口加静态 layer 实例 + attach_rhi_timeline() 调用，否则 T5 无法取证；④flush_now 全程持 impl_->mu、避免静态析构期跨 TU 锁 g_tl_mutex；⑤父会话裁定『宏替代 #if』是否满足 C1 落地检查口径，以及 OFF 构建下位级硬门退化的替代验收方式
