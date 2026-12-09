# T12-t12-e2e-prof-实现轮

生成时间：2026-12-05T07:07:01.598Z
> 会话：s-5740950a46

## 本轮目标
让「真实图片 → letterbox → 逐节点 → decode/NMS → pose 裁剪」的分段耗时可以被量出来，且不改变任何计算行为；交付产物 yolov8_demo 零损耗（C9）。已达成：compile-time 开关 MYLIB_V3_E2E_PROFILE（缺省 0）+ 专用探针 target，四门全绿，关闭态零符号零字符串零额外分支，性能配对无差异。

## 变更文件
- include/mylib/e2e_profile.h（新增，299 行）— 编译期开关头：宏缺省 0 且只收 0/1（#error 自检）；关闭态只展开 4 个 do{}while(0)；开启态提供 scope_timer(段名,帧号)+recorder（CSV 字段 frame,segment,wall_us,thread_hint，C stdio，逐行 fflush，atomic 聚合，new 出来的单例 + atexit 收尾、不参与静态析构）。为什么：三处零计时点需要一个不改任何计算、关闭态零符号的输出器
- examples/yolov8_demo/run_yolov8.cpp:98-100 — #include "mylib/e2e_profile.h" 与一行用途说明。为什么：插桩总入口
- examples/yolov8_demo/run_yolov8.cpp:2254-2260 — t_decode_nms 包住 v3_decode_det_only 内的 v3pp::decode_detections（原语句一字未改，只在 assert 前后各加一个 #if 块）。为什么：det 路径的 decode/NMS 段
- examples/yolov8_demo/run_yolov8.cpp:2387-2394 — t_pose_crop 包住 v3_run_multitask_derived 内的 v3pp::run_postprocess。为什么：pose 七步裁剪链总耗时
- examples/yolov8_demo/run_yolov8.cpp:2610-2616 — t_merge_raw 包住 v3run::merge_det_kpt。为什么：多任务 raw 合并是帧后处理的前置大块
- examples/yolov8_demo/run_yolov8.cpp:2641-2648 — t_det_decode 包住 v3_build_outcome 里的 v3_decode_det_only 调用。为什么：与 pose_crop 区分 det-only / pose 两条路径
- examples/yolov8_demo/run_yolov8.cpp:3001-3030 — CSV 落盘口：Windows 用 ::_wgetenv(L"MYLIB_V3_E2E_PROFILE_CSV") 取宽串 + v3_path_from_utf8 → _wfopen，非 Windows 走 getenv。为什么：中文路径必须宽字符（踩过 GBK 静默失败）
- examples/yolov8_demo/run_yolov8.cpp:3366-3373 — t_lb_fixed 包住固定图片源的 letterbox_bgr_to_nchw，帧号固定 0。为什么：一次性预处理不该摊进逐帧均值
- examples/yolov8_demo/run_yolov8.cpp:3573-3582 / 3659-3668 / 3762-3771 — t_lb_cpu_live / t_lb_cpu_finite / t_lb_gpu 分别包住实时相机、CPU 有限帧、GPU 三个 arm 的逐帧 letterbox。为什么：三条输入 arm 都要能读数
- examples/yolov8_demo/run_yolov8.cpp:3515-3532 — t_post_total 包住 deliver_one 里的 v3_build_outcome（成功与失败分支各 stop 一次）。为什么：帧后处理总时长，与 frame_ms（执行器 submit→done）之差就是口径差
- examples/yolov8_demo/run_yolov8.cpp:3873 — MYLIB_E2E_CLOSE() 在 run_v3_demo 返回前收尾（否则靠 atexit 兜底）。为什么：确保 CSV 刷盘与汇总行
- examples/yolov8_demo/CMakeLists.txt:+26 行 — 新增 add_executable(run_yolov8_e2e EXCLUDE_FROM_ALL run_yolov8.cpp) + 同一 link 面 + target_compile_definitions(... MYLIB_V3_E2E_PROFILE=1) + POST_BUILD 复制 res/models。为什么：探针独立 target，交付 target run_yolov8 零改动（C9.2/C9.4）

## 关键决策
- 库侧（letterbox.cpp / decode.cpp / builtin_processors.cpp）不插桩，计时全放在 demo 调用边界：同一线程同步调用 ⇒ 包住的 wall 与原函数内部等价；而把宏开到库 target 会让默认产物带计时字符串与 chrono 调用（违反 C2/C9），另建一套库 target 属越界（禁改顶层/全局 cmake）。C3 是「允许」不是「必须」
- 计时一律用 #if MYLIB_V3_E2E_PROFILE 隔离 + 原语句一字不动 + 事后 timer.stop()，不用 IIFE lambda 包裹（那会重构被包语句），也不用运行期 if(enabled)（违反 C9.1）
- recorder 采用 new 出来的堆单例 + std::atexit 收尾、且只用 C stdio：沿用 src/AI/neural_network/v3/run/profile_layer.cpp 的教训（退出期静态析构竞态 0xC0000005）
- CSV 路径走环境变量 MYLIB_V3_E2E_PROFILE_CSV 而不是新增 CLI 参数：不动 parse_v3_args 既有契约（--entry/--threads/--out 被明确拒绝），侵入最小
- 固定图片源的 letterbox 记 frame=0 而不是摊进 20 帧均值：否则一次性预处理被稀释 20 倍
- 关闭态等价性用「符号表 + 导入表 + 字符串 + 指令计数」四路取证，而不是追求逐字节相同：LTCG 生效下调试行号一变就重排基本块，逐字节相同做不到

## 验证方式与结果
四门逐字全绿（日志在 build/t14_pose_evidence/t12/gate*.log）：门1 t10_pose_prof.exe --frames 20 --warmup 3 --tag t12a → #0 fnv1a64=ae21d4cf168e96a1 sum=598631.374 / #1 fnv1a64=fc9c06627d04c0bb sum=15944529.7；门2 test_pose_e2e.exe → 4 tests ran, PASSED 4，台账 dc1972e3b1876bbb/3438dcde6ccf0240/041c8bda42cf7007/bb0067336ec62d80/9e329b572655bcbb 全与 expected 相等；门3 test_v3_acceptance.exe → frame_checksum=15335827622202720576（frame 0/1/2），=== ALL PASSED failures=0 ===；门4 test_parallel_inference.exe → t9_v1_v2 memcmp_fail=0 elems=204800 max_abs_diff=0.000，15 tests ran / PASSED 15。
C9 取证：① 12 个 token（MYLIB_V3_E2E_PROFILE/e2e_profile/scope_timer/v3_e2e_profile/thread_hint/det_decode/pose_crop/merge_raw/post_total/wall_us/[e2e]/recorder）在 base 与 new 两个 exe 里 0/0 命中；② 交付 obj 与冻结基线 obj 同为 8,557,359 B，dumpbin /symbols 文本各 77,324 行，符号计数与基线**完全相等**（⇒ 零 chrono 调用、零额外符号）。**口径更正（质量轮指出）**：chrono 的 376 是「命中行数」，2308 是「命中次数」，两者都对但必须标明口径；可复现命令与双列结果见 build/t14_pose_evidence/t12/obj_symbol_audit.txt —— 行数口径 `Select-String -Path sym_del.txt -Pattern "chrono" -SimpleMatch | Measure-Object -Line` = 376 行；次数口径 `Select-String -Path sym_del.txt -Pattern "chrono" -AllMatches | % { $_.Matches.Count } | Measure-Object -Sum` = 2308 次；其余 token 同法：steady_clock 170 行/719 次、system_clock 9 行/32 次、_Mtx_ 3 行/4 次、_wfopen 0/0、_wgetenv 0/0、e2e_profile 0/0、scope_timer 0/0、thread_hint 0/0、MYLIB_V3_E2E_PROFILE 0/0，del 与 base 两列逐项相同；③ exe 同为 5,049,344 B，导入 DLL 集合全等；④ .text 段（0x400, 0x3C4E00，3952128 B）逐字节差异=3660 B/200 段、全部集中在 0x2AE5D5–0x2AF471 的 ~4KB 窗口，指令计数 E8 call base=78563 new=78563、E9 jmp 19602/19602、0F84 8004/8004、0F85 3198/3198 全部相等，仅 EB 短跳 +1（⇒ 无新增调用/无新增条件分支，只是同一函数内基本块重排）；⑤ run_yolov8.vcxproj 里 MYLIB_V3_E2E_PROFILE 0 处，run_yolov8_e2e.vcxproj 8 处（各配置 PreprocessorDefinitions 均含 =1）；⑥ 配对 perf（build/t14_pose_evidence/t12/perf_ab_paired_final.log，30 帧×8 轮交替+1 轮预热丢弃）：base p50 med=645.21（min 383.15 max 687.43 sd 98.06）/ new p50 med=644.78（min 349.76 max 715.48 sd 111.94），p50 中位比 0.9993、wall 中位比 0.9719、配对 Δp50 mean=−0.98ms sd=20.86、new 更快 3/8 轮（≈抛硬币），16 次运行校验和全是 0x13011407581550764724 ⇒ 无可测系统性回归。
构建：`cmake --build build --config Release --target run_yolov8 run_yolov8_e2e --parallel 1`（ZERO_CHECK 自动重配，未用 --clean-first，未传 sandbox_permissions）。探针实测：pose 20 帧 CSV 62 行，letterbox 2560us×1 / pose_crop 43086us n=20（≈2.15ms/帧）/ merge_raw 63416us n=20（≈3.17ms/帧）/ post_total 111881us n=20（≈5.59ms/帧）；office det-only 10 帧 decode_nms 363988us（≈36.4ms/帧）/ det_decode 370750us / post_total 435371us。

## 未完成项
- decode_nms 段在 pose 资产上量不到：不带 --task 时 det-only 解码被 V3P1001（raw.kpt_channels=9 与 head.kpt_channels=0 不一致）挡在 decode/NMS 之前，因此该路径只有 det_decode=57us 的 **V3P1001 失败路径快照**——**它不是解码成本，任何引用都必须带此标注**（口径说明见 build/t14_pose_evidence/t12/NOTES.md）；改用 yolov8n-office 才拿到 decode_nms=36.4ms/帧。要在 pose 资产上同时量 decode_nms 与 pose_crop，需要一份真正的单任务 det 模型，或给 pose IR 补 kpt_shape 参数——都超出本轮范围
- pose_finalize（finalize_pose_records / count_pose_records）未单独计时：records 在 demo 里作用域出不来，单独包必须改语句，风险高于价值（post_total 已覆盖它）
- build/t14_pose_evidence/t6_pose_task.json 未入库（用户明确不新增资产），仍是 gitignored 的 build 资产；探针复现需它存在
- obj 里 221 B 差异未能按 section 名归因：归属脚本被 CC Safety Net 以 secret.ext-pattern.key 规则拦截，按规则未绕过、未重试

## 遗留风险
- 关闭态产物并非逐字节相同：.text 内 3,660 B / 200 段局部重排 + EB 短跳 +1。原因是 LTCG 生效（链接日志有『正在使用 /LTCG 重新启动链接』），调试行号一变即重排基本块。语义/符号/导入/指令计数/行为/性能均等价，但『逐字节相同』在该 TU 内插桩的前提下做不到
- CSV 路径必须宽字符：Windows 的 getenv 返回 ANSI/GBK，再按 UTF-8 转宽会把中文目录转坏 ⇒ _wfopen 拿到空指针、CSV 静默不落盘（rows 计数照涨，极易误判为成功）。已改 _wgetenv，后续复用该头的人应沿用
- 探针与基线副本 exe 落在交付目录：build/bin/Release/yolov8_demo/run_yolov8_e2e.exe 与 run_yolov8_base_audit.exe（A/B 用基线副本）。前者是 EXCLUDE_FROM_ALL 探针、后者是临时副本，打包交付时应剔除
- thread_hint 在本次全部为 0：CPU 有限帧与固定图源都是主线程同步调用，工作线程路径（GPU/实时相机）本轮未实测，其计时覆盖仅为代码路径存在性

## 下一步建议
T12-B：用探针读数做真实端到端画像（把 letterbox/decode_nms/pose_crop/post_total 与 frame_ms 的口径差补齐，给出各段占比表）；T12-C：决定是否把 pose_crop 拆细到 v3.pp.nms/class_gather/box_gate/temporal 四步，以及是否为 decode_nms 在 pose 资产上补一条可量路径。
