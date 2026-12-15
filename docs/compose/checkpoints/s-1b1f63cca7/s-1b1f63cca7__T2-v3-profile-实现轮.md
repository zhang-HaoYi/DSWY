# T2-v3-profile-实现轮

生成时间：2026-11-21T13:17:16.563Z
> 会话：s-1b1f63cca7

## 本轮目标
V3 执行器性能调试层：编译期开关（MYLIB_V3_PROFILE）+ 退出期析构直接 I/O，采集四类证据、固定 schema JSON+CSV 双写，关闭态零足迹

## 变更文件
- include/AI/neural_network/v3/run/profile_switch.h — 新增。编译期开关 MYLIB_V3_PROFILE（缺省 0）+ 0/1 合法性自检；不经 CMake option（C7）
- include/AI/neural_network/v3/run/profile_layer.h — 新增。开启态完整声明（op_row/frame_row/timeline_sink/task_scope/layer）+ 关闭态只留 V3PROF_* 宏（展开为 false/(void)0，无类型无函数）。字段口径与四类证据写进文件头注释
- src/AI/neural_network/v3/run/profile_layer.cpp — 新增。冻结 schema 常量表（k_row_fields 13 项 / k_frame_fields 6 项 / k_json_top_keys 6 项）、采样单元（原子活跃计数+峰值+时长数组+span）、CSV/JSON 双写共用 cells_of 与 fmt_ms（同名字段逐字符一致）、~layer 走 fopen/fwrite/fflush/fclose+stderr 绝不碰 message、退出期不释放 samples（防 UAF）、timeline_sink 弱挂接点（rhi 头三条前提 gate）
- src/AI/neural_network/v3/run/executor.cpp — 插桩：块内核 conv 提交循环（每节点 begin_node_pool + 块 lambda 进出 task_scope）、整节点前向派发、内联 execute_inline_job、submit_locked 帧提交、maybe_complete_node_locked 节点/帧收口（end_node_frame 是唯一收口点，内联与池共用）
- src/AI/neural_network/v3/run/gpu_executor.cpp — 插桩：顺序单帧逐节点 begin_mark/end_mark + record_gpu_node（backend 取实际路由）、帧级 frame_submitted/frame_completed；全部包在 #if MYLIB_V3_PROFILE 内
- src/AI/neural_network/CMakeLists.txt — 纯追加 profile_layer.cpp 到 v3_executor 源列表（4 行，0 删除）
- tests/ai/neural_network/CMakeLists.txt — 纯追加 test_v3_profile_layer 目标 + add_test（31 行，0 删除；含 WHOLE_ARCHIVE opengl/dx12 与 vulkan 补链）
- tests/ai/neural_network/v3/test_v3_profile_layer.cpp — 新增。硬门：ON/OFF 两态同输入输出 memcmp==0；ON 构建额外校验逐算子行数==plan 节点数、node/op_key/backend 与 plan 一致、peak>1 与 ==1 各至少 1 个、CSV-JSON 逐字符交叉校验、顶层键与行内字段序冻结；--exit-smoke 用静态实例验证退出期析构写出

## 关键决策
- 插桩点最终做成宏（V3PROF_*）而非空 inline 函数：MSVC /O2 /GL 下空 inline 虽不产指令，但函数名与 node_probe 类型元数据仍留在 .obj 的 IL 流里（strings 可查）。用户裁定「未定义则整段剔除，不留函数」，宏在预处理期消失，实测 obj/lib/exe 三级的 17 条 schema 串 + 函数名 + 类型名全部 0 命中
- 节点收口只设一个点（maybe_complete_node_locked 里的 end_node_frame）：内联与池任务两条路径共用，避免「两条收口各写一份」的漂移；收口幂等（sample::ended CAS）保证每节点恰一行
- task_ms_* 只统计真正执行计算的执行单元（完成令牌不计）：conv 节点样本数==blocks、整节点前向==1、内联==1；dispatched_tasks 如实记录投递数（含令牌）
- 传输字节按节点/帧取层全局原子计数的前后差分（不是累加器传参），因此并发路径也不会丢字节
- 退出期只用 C 标准 I/O（fopen/fwrite/fflush/fclose + stderr），句柄在 flush_now 内显式关闭；~layer 先 CAS 摘掉 active 再 flush；impl_ 与 samples 故意 release 不释放（静态析构顺序不可控，留给 OS 比 UAF 安全）
- GPU 时间轴做成后端无关的 timeline_sink 函数指针槽 + attach_rhi_timeline() 稳定声明：T1 的头现在存在但其整个接口在 MYLIB_PERF_TIMELINE==0 时消失，故适配段用 __has_include && MYLIB_PERF_TIMELINE 双前提 gate，否则恒返回 false（不假装可用）；这不影响 CPU 侧四类证据
- 帧级行由逐算子行聚合（唯一事实源），不另记一套账
- 测试用例在两种构建态都通过：OFF 走位级门+输出指纹，ON 自动补上三项 schema/并发/交叉校验证据；指纹 fnv1a64=116892407060c9e3 在 ON 与 OFF 两次构建下完全一致

## 验证方式与结果
（未填写）

## 未完成项
（无）

## 遗留风险
（无）

## 下一步建议
质量轮复核索引：①C1 关闭态零足迹（obj/lib/exe 三级 strings：17 条 schema 串 + v3::profile 函数名 + node_probe 类型名全 0；已用 build/src/AI/neural_network/Release/mylib_ai_neural_network_v3_executor.lib 与 build/tests/Release/neural_network/test_v3_profile_layer.exe 实测）②C2 位级门（test_v3_profile_layer 在 ON 与 OFF 两次构建均 PASS，指纹 116892407060c9e3 相同）③C3 退出期无 message（profile_layer.cpp 的 include 只有算法/格式化/文件 I/O，退出路径只有 fopen/fwrite/fflush/fclose/fwrite(stderr)；--exit-smoke 实测退出码 0、产物三件）④C4/C8/C9 git diff --stat 为空（已验）⑤并发度可分辨（conv peak=8，内联 peak=1）⑥CSV-JSON 13 字段逐字符 0 mismatch ⑦帧级聚合自洽（nodes=2 tasks=9 frame_ms>0）。**质量轮需注意的遗留**：(a) GPU 侧 gpu_seq 行未被任何用例覆盖（无 DX12 设备路径实跑；只做了编译验证）——T5 取证时应确认 gpu_seq 行产出与 timeline 段 (b) T1 的 perf_timeline 适配段当前不参与编译（其 MYLIB_PERF_TIMELINE==0），T5 若同时开两个宏需复核该适配是否真能挂上 (c) profile_layer.obj 在关闭态仍有 12KB（含编译选项调试信息的空 TU），不影响链接产物零足迹 (d) 观测者效应未量化：640 输入下的插桩开销未测，T5 若要绝对值需先做 on/off 耗时比
