# communication-adb-rewrite

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-11-28T02:11:53.568Z
> 会话：s-a1291b5ac1（session-7cf7e72d-08e8-441f-92f6-bc565bc4b5da）
> 路线裁定：T1 → T2 → T3 → T4 → T5 → T6 → T7 串行（路线 1，全任务共享 mylib_communication_adb 与 adb_types/transport，A 段一旦开始必须全部跑完），T8 为覆盖全部实现轮的最终质量轮；每任务先实现轮、再只读质量轮，未通过则修复轮 + 修复审查轮，之后才允许进入下一任务。设备冒烟依赖用户模拟器（127.0.0.1:16480，adb 路径 E:\Environment\cmd\ADB\adb.exe），若设备离线则设备用例 SKIP、不得阻塞离线门禁。

---

## 0. 目标与范围

推翻重写库内 adb 分支：删除 include/adb 与 src/adb，新建 include/communication/adb 与 src/communication/adb，命名空间 comm::adb（实现细节放 comm::adb::detail），CMake 目标 mylib_communication_adb，按「上层分发层 → 中层协议层 → 下层传输层（复用 comm::ProcessPipe 等 communicate IPC 能力）」三层组织并以状态机管理会话与流生命周期；复用 runtime 的线程池与内存池（MemoryToken/BufferPool），不建映射表。功能面：screenrecord 常驻推流（优先 h265→h264，PNG 兜底；envelope [version][seq][timestamp][length][payload][checksum] 帧协议；处理 180s 时限），单指触控推流（sendevent 优先、input 兜底、MOVE 合并、ack 可靠），uiautomator dump → XML → 布局树，设备绑定/adb 命令直传（防注入）/push/pull/install 等基础功能，adb 可执行路径绑定。旧分支唯一消费者 tests/communication/test_adb.cpp 重写为 debug::test 套件；无设备时离线单测为默认门禁，设备用例由 MYLIB_ADB_TEST_DEVICE=127.0.0.1:16480（MuMuNX 模拟器）与 MYLIB_ADB_PATH=E:\Environment\cmd\ADB\adb.exe 门控。路线 1：T1..T7 串行实现 + 每任务只读质量轮，T8 全量最终质量轮。

已与用户拍板：目标名 mylib_communication_adb；envelope 采用 version 高 4 位承载 flags + CRC32C + u64 微秒；不解码、移除 OpenCV（PNG 仅作兜底，不是 USB 视频首选）；screenrecord 主动重启 + 三阶回退（h265→h264→PNG）；触控 sendevent 优先 + input 兜底，USB 端到端 P50≤5ms / P95≤15ms；命令直传 argv 化 + 元字符拒绝 + raw 需显式开关；线程池 + MemoryToken/BufferPool、不建映射表；adb 基础功能=设备管理 + exec + 文件与安装（不含 logcat/forward/reboot）；单指手势；ProcessPipe 溢出坑用异步泵/回调旁路、不改 communication core。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 命名与边界：公开类型全部进 comm::adb，实现细节进 comm::adb::detail；adb 不新增虚基类、不注册进任何 communicate 分发/注册器，只经 public API 暴露；公共头只放 include/communication/adb（detail 头在同目录 detail/），源码只放 src/communication/adb。** |  | grep -r "namespace comm::adb" include/communication/adb 全覆盖；include/communication/adb 内 virtual 关键字 0 命中；目录清单与方案一致（git status 只出现 include/communication/adb 与 src/communication/adb 下的新增文件）。 |
| **C2 头源分离与导出：public 头不得 include communication/process_pipe.hpp、runtime/thread_pool.hpp 等实现细节头；MYLIB_API 只标公开类型/函数，detail 头按 docker 先例不加 MYLIB_API。** |  | grep 公共头（非 detail/）中 process_pipe|thread_pool|memory_token 包含数为 0；编译通过且 CXX_VISIBILITY_PRESET hidden 下链接测试通过。 |
| **C3 CMake 与登记：用 mylib_add_library(NAME communication_adb ... DEPENDS communication runtime) 建 mylib_communication_adb；从 MYLIB_MODULES_BUSINESS 移除 adb；src/communication/CMakeLists.txt 加 add_subdirectory(adb)；根 CMakeLists.txt 伞目标、cmake/InstallRules.cmake、include/mylib_modules.h 三处同步；tests/communication/CMakeLists.txt 的 test_adb 依赖改为 communication_adb + debug_test；不改动用户未提交的其他 CMake 行。** |  | cmake --build build --config Release --target mylib_communication_adb 成功（自动 reconfigure 无 install(EXPORT) 报错）；grep -n "mylib_adb" CMakeLists.txt cmake/ src/ tests/ = 0 命中；git diff 中变量/根 CMakeLists/InstallRules 只含本次 hunk。 |
| **C4 二进制安全（针对用户指出的旧问题）：adb 交互一律走 comm::ProcessPipe argv 数组，禁止 comm::shell()/文本行解析；二进制流走 exec-out；持久 shell 的 ack 解析剥离 \r，设备侧 stderr 重定向（2>/dev/null 或独立 fd）不混入 stdout；所有字节流经 envelope 校验（CRC32C + 长度上限 + 重同步），不假设干净输出。** |  | grep -n "comm::shell" src/communication/adb = 0；grep -rn "fgets\|popen" src/communication/adb = 0；单测注入 \r\n、stderr 噪声、半帧、乱码、假 envelope 后仍能恢复同步。 |
| **C5 envelope 规格固定：小端 [version:u8][seq:u32][timestamp_us:u64][length:u32][payload][checksum:u32]；version 低 4 位=1，高 4 位 = codec(2b:0=h264/1=h265/2=png) | restart(1b) | keyframe(1b)；checksum=CRC32C(17 字节头 + payload)；length 上限默认 8 MiB 可配，解码拒绝超限。** |  | 单测覆盖 roundtrip、逐字节损坏、跨块切分、空洞重同步、超限拒绝；头文件注释与 README 的字段表逐项一致。 |
| **C6 screenrecord 策略：先探测能力（解析 screenrecord --help + 试跑首字节）→ 优先 --output-format=h265，失败退 h264，均不支持则 PNG 兜底（screencap -p 循环）；--time-limit 0 仅在 help 明示「Set to 0 to remove the time limit」时使用，否则 170s 主动重启；重启前预建新进程、seq/timestamp 单调递增、首帧 flags 标 RESTART、参数集随流重发；看门狗（EOF/无数据超时）独立触发重启；默认 720p（--size 720x1280）与可配置 bitrate。** |  | mock 单测覆盖探测顺序、h265→h264→PNG 回退、重启连续性（seq/timestamp 不倒退、RESTART 置位）、看门狗触发；设备冒烟输出 capability 判定与收帧数（PNG 路径在 127.0.0.1:16480 上必须可跑）。 |
| **C7 触控：单指手势模型（down/move/up + 时间戳），MOVE 合并后批量下发；sendevent 探针 = shell 在 input 组 + /dev/input/eventN 可写 + 试注入 ack 成功率达标才启用；启用时做坐标映射（getevent -pl 范围 + wm size + rotation）与 SYN_REPORT 序列；失败/超时必须强制抬起并报错；input 兜底永不移除；禁止 app_process 注入。** |  | mock 单测覆盖合并/失败强制抬起/模式选择；设备探针日志记录所选模式、sendevent 成功率与延迟样本（P50/P95）；rg "app_process" src/communication/adb = 0。 |
| **C8 命令直传安全：序列号白名单正则校验；所有命令 argv 化并做设备侧 POSIX 单引号转义；控制字符/换行默认拒绝；raw 字符串接口需显式 allow_unsafe 且记审计日志；adb 可执行路径绑定（显式 > MYLIB_ADB_PATH > PATH），校验存在且为文件。** |  | 单测注入 ; | && $() 反引号 换行 等用例全部被拒或正确转义；raw 接口在未开 allow_unsafe 时返回错误；路径绑定单测覆盖三种解析优先级。 |
| **C9 runtime 复用：流读取用专用泵线程（阻塞 IO 不进线程池），envelope 分发/回调经 runtime::thread_pool（池未初始化时退回专用分发线程并写入文档）；帧缓冲用 MemoryToken 预算 + BufferPool 固定块；不新增映射表。** |  | rg "get_pool\(\)|submit" src/communication/adb 有使用且未初始化时不崩溃；超预算用例返回错误；rg "registry|mapping_table" src/communication/adb = 0（允许注释说明不建表）。 |
| **C10 验收口径：默认门禁 = 离线单测（无设备可全过，设备用例打印 SKIP 并退出 0）；设备用例由 MYLIB_ADB_TEST_DEVICE（127.0.0.1:16480）与 MYLIB_ADB_PATH（E:\Environment\cmd\ADB\adb.exe）门控，setup 时自动 adb connect 该 host:port。** |  | ctest --test-dir build -C Release -R test_adb 在无设备环境通过；设置两个环境变量后设备用例全过（能力缺失项显式 SKIP 并说明）。 |
| **C11 文档同步：新增 include/communication/adb/README.md（按兄弟模块固定章节：概述/核心类函数/文件结构/使用示例/依赖/注意事项）与 docs/开发手册/communication/adb.md（新建目录，按固定章节：模块定位/引入与依赖/类型/API/行为与并发/常见问题/待确认）；根 README 与 CONTEXT.md 的模块表属收尾项，需用户授权后改。** |  | 文档中的路径/类型/签名与代码一致（质量轮逐条比对）；docs/开发手册/communication 下文件存在且章节齐全。 |
| **C12 基线保护：只改方案列出的路径；每轮检查点记录 git status --porcelain 摘要；用户并行未提交改动（Vulkan/AI/UI 等 201 项）不得回退或格式化；adb 旧文件当前干净（git status 对 adb/ 0 命中）可整体替换。** |  | 最终 git diff --name-only 是方案路径清单的子集；检查点前后 status 摘要无无关路径新增修改（除用户并行改动外）。 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 分支位置与规模 | include/adb（3 文件）+ src/adb（4 文件），2 头 2 源约 16KB | include/communication/adb（public + detail）+ src/communication/adb，三层分离 |
| 命名空间 | adb:: (AdbDevice/ScreenCap) | comm::adb + comm::adb::detail |
| CMake 目标 | mylib_adb（裸 add_library，未走 mylib_add_library） | mylib_communication_adb（mylib_add_library，DEPENDS communication runtime） |
| 依赖 | PUBLIC communication+message；OpenCV 由 MYLIB_ADB_WITH_OPENCV 可选且默认 OFF（默认构建下 ScreenCap 不存在） | PUBLIC communication+runtime；零 OpenCV/零新增外部依赖 |
| 屏幕流 | screencap 循环 + 12B 头 + cv::Mat，sleep 固定帧率，静默丢帧靠 64KB 前向扫头恢复 | screenrecord h265→h264→PNG 回退 + envelope 帧协议 + 180s 时限处理 + 看门狗重启 + 异步泵/有界环形缓冲 |
| 错误处理 | message::print + 返回空串，无 mylib::result | adb_error + ADL error_message + adb_result<T>，与 communication 现行 result 化一致 |
| 触控/UI 树 | 无 | 单指手势推流（sendevent/input 双模、ack 可靠、强制抬起）+ uiautomator dump → XML → 节点树 |
| 设备绑定/命令直传 | set_device 字符串拼接、comm::shell 文本模式、无注入校验 | serial 白名单 + 会话绑定 + argv 化命令直传 + raw 显式开关 + adb 路径绑定 |
| 测试 | tests/communication/test_adb.cpp 裸 main，仅取设备列表，screencap 用例注释掉 | debug::test 多套件（离线门禁）+ 设备门控用例（127.0.0.1:16480） |
| 文档 | 仅 include/adb/README.md（内容与头注释路径矛盾），docs/开发手册 无 communication 目录 | 模块 README + docs/开发手册/communication/adb.md（章节固定） |
| 模块登记 | Variables.cmake MYLIB_MODULES_BUSINESS=adb；根 CMakeLists 伞目标 mylib_adb；InstallRules mylib_adb；mylib_modules.h register_adb_module deps={message}（与真实依赖不符） | 移除 BUSINESS 项；伞目标/InstallRules 换 mylib_communication_adb；mylib_modules.h deps={communication,runtime} 或按模块实际重写 |
| 线程/内存 | std::thread + std::vector<char>，running_ 非原子 | 专用泵线程 + runtime::thread_pool 分发 + MemoryToken/BufferPool，状态机驱动 |

## 3. 明确不做

- 不实现 H.264/H.265 解码，不链 ffmpeg 解码器，不产出 cv::Mat，不保留 OpenCV 依赖与 MYLIB_ADB_WITH_OPENCV 宏
- 不做 app_process 注入（scrcpy server 式）方案
- 不自实现 adb server 协议（host:transport / framebuffer: 直连），传输层只经 adb CLI + communicate IPC
- 不做多指/双指手势（单指接口预留 pointer id，二期扩展）
- 不做 logcat 流、forward/reverse、reboot、fastboot、无线配对
- 不保留 include/adb 转发头，不保留旧 adb:: 命名空间兼容别名
- 不修改 communication core（ProcessPipe/Communication/shell）行为；如需改 core 必须另立任务并单独质量门（本期以异步泵+回调旁路规避 10MiB 静默清空）
- 不新增 vcpkg 依赖
- 不做设备聚合/映射表/多设备统一调度（多会话各自绑定各自设备即可）
- 不动 examples/ 与其他模块实现（除本方案列出的登记点）
- 不做 Android 端 helper 安装（无 push/install 到 /data/local/tmp 的常驻服务）

## 4. 关键决策

- 用户裁定 2026-11-28：CMake 目标名 mylib_communication_adb（遵循全库 mylib_ 前缀，放弃 communicate_adb 字面名）；旧 include/adb 与 src/adb 整体删除，旧唯一消费者 test_adb 重写，不保留转发头/旧 adb:: 命名空间。
- 用户裁定 2026-11-28：envelope 采用方案 1 —— 保持 [version][seq][timestamp][length][payload][checksum] 六字段，version 低 4 位=1、高 4 位放 flags（codec2/restart/keyframe），checksum=CRC32C(header+payload)，timestamp=u64 微秒单调；并针对旧实现乱码/PTY 换行/stderr 落入 stdout/分帧错位问题，强制走 exec-out 原始字节、剥离 \r、设备侧 stderr 重定向、重同步容错。
- 用户裁定 2026-11-28：不解码 H.264/H.265，移除 OpenCV 与 cv::Mat；PNG 只作兜底路径，不作为 USB 视频首选。
- 用户裁定 2026-11-28：screenrecord 主动 170s 重启 + 三阶回退（h265→h264→PNG）；实现时先探测设备能力，且当设备 help 明示 --time-limit 0 可去限时则优先无限长 + 看门狗（127.0.0.1:16480 的 screenrecord v1.4 help 正是这种）。
- 用户裁定 2026-11-28：触控 sendevent 优先 + input 兜底，端到端 P50≤5ms / P95≤15ms（USB/本机模拟器实测记录）；单指手势，多指二期。
- 用户裁定 2026-11-28：命令直传 argv 化 + 元字符拒绝 + raw 需显式开关并审计；adb 可执行路径绑定必须支持（显式 > MYLIB_ADB_PATH > PATH），测试用 E:\Environment\cmd\ADB\adb.exe。
- 用户裁定 2026-11-28：复用 runtime 线程池与内存池（MemoryToken/BufferPool），不建映射表；ProcessPipe 溢出坑用异步泵/回调旁路，不改 communication core。
- 用户裁定 2026-11-28：adb 基础功能范围 = 设备管理 + exec（shell/exec-out/exec-in）+ 文件与安装（push/pull/install），不含 logcat/forward/reboot。
- 技术决策：三层映射 —— 上层分发层 comm::adb::{adb_client,adb_session,screen_stream,touch_input,ui_inspector}（组合而非虚函数分发）；中层协议层 detail::{envelope,nal,screenrecord_backend,stream_state,touch_device,touch_encoder,ui_xml}；下层传输层 detail::transport（只经 adb CLI + comm::ProcessPipe）。
- 技术决策：阻塞读取用专用泵线程，解析/分发/回调走 runtime::thread_pool（未初始化退回专用分发线程）；帧缓冲 MemoryToken 预算 + BufferPool 固定块（读块），变长 NAL 用 token 直分配。
- 技术决策：包注册走编译期静态登记（CMake add_subdirectory + mylib_modules.h register_all_modules），不进 communication_module.hpp 伞头（该伞头本身不完整，且 adb 不参与分发）。
- 技术决策：uiautomator 采集用 dump 到 /data/local/tmp 再 exec-out cat（避免 /dev/tty 文本混流），XML 用自包含最小解析器（零新依赖），不依赖 parser::html。
- 统一命令口径：构建 cmake --build build --config Release --target mylib_communication_adb；测试构建 --target test_adb；运行 build/tests/Release/communication/test_adb.exe 或 ctest --test-dir build -C Release -R test_adb --output-on-failure；设备用例环境变量 MYLIB_ADB_PATH=E:\Environment\cmd\ADB\adb.exe、MYLIB_ADB_TEST_DEVICE=127.0.0.1:16480（测试 setup 若 devices 无该 serial 则自动 adb connect）。
- 检查点模板沿用仓库既有方案格式：任务号-任务名-轮次.md（任务名 ASCII），至少含 本轮目标/变更文件/关键决策/验证方式与结果/未完成项/遗留风险/下一步建议，并附 git status 摘要与构建/测试命令原文。

## 5. 风险

- 127.0.0.1:16480 的 screenrecord v1.4 help 未列出 --output-format：若该设备实际不支持，h265/h264 路径只能靠 mock 单测与其他设备验证，本机冒烟只剩 PNG 兜底（帧率低）。实现 T3 必须先跑能力探测并如实记录，不得假装 h26x 可用。
- adb server 在本会话每次 pwsh 命令结束后随进程树被回收（表现为每次 * daemon not running），且 TCP 设备连接丢失：测试与冒烟脚本必须在同一进程内 connect+使用，或测试 setup 自动 connect；文档需写明。
- screenrecord --time-limit 0 的语义在不同版本/机型不一致（部分设备仍强制 180s 上限）；若 0 被忽略，流会在 ~180s 结束时被看门狗拉起重启，必须保证 seq/timestamp 单调与 RESTART 标志正确，不能默认相信 0。
- ProcessPipe 内部 output_buffer 超 10MiB 会静默 clear（src/communication/core/process_pipe.cpp:320）；本期不改 core，用异步泵线程及时 drain + 有界环形缓冲规避，但消费者长期卡死时仍可能丢数据：流层需在环形缓冲满时显式重启并上报，不许静默续流。
- 持久 adb shell 的 PTY 行为（\r\n 翻译、命令回显、stdin echo）与设备侧 stderr 混流：ack 解析必须剥离 \r、容忍非 ack 行、设备侧 stderr 重定向；若 adb 版本支持 -T 则优先禁用 PTY，否则按剥离策略兜底。
- sendevent 权限因机型/模拟器而异（shell 是否在 input 组、SELinux）；探针必须实测 ack 成功率，未达标直接降级 input，并记录原因，不允许假设可用。
- sendevent 坐标映射需要 getevent -pl 的范围 + 屏幕尺寸 + rotation；多分辨率/旋转下映射可能错位，需单测 + 设备冒烟双重验证，留 override 配置。
- 用户工作区有 201 项未提交改动（Vulkan/AI/UI 等），且根 CMakeLists.txt、cmake/Variables.cmake、tests/CMakeLists.txt 本身处于 M 状态：本次必须只做增量 hunk，不改无关行；若自动 reconfigure 因用户并行改动失败，质量轮需如实报告并暂停由用户处理（不得自动回退用户改动）。
- 构建目录 build 为 VS 18 2026 + Release 缓存，MYLIB_BUILD_TESTS=ON；新目标依赖 runtime（在 MYLIB_MODULES_SYSTEM 中晚于 communication configure），若出现 target 未创建/导出集错误，需在 adb CMakeLists 内显式校验或在 src/CMakeLists 调整顺序，并记录。
- 线程池未初始化时 submit 抛异常；adb 必须检测 is_initialized 并退回专用分发线程，否则消费方首次使用即崩溃。
- uiautomator dump 在部分设备需要无障碍/开发者设置，模拟器可能返回空或报错：采集失败要重试+明确错误码，设备用例按能力 SKIP，不得挂死。
- 旧分支删除会影响 README.md/CONTEXT.md 中的模块表引用（当前 root README 与 CONTEXT 提到 adb）：本期不自动改根文档，收尾阶段用户授权后再同步；实现期只在模块 README/开发手册中描述新位置。

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · 骨架、传输层与元数据迁移

**路线：** 路线 1
**改动意图：** 推翻重写的第一步：删旧建新并打通底层。删除 include/adb、src/adb（旧分支当前干净，唯一消费者 test_adb 重写）；新建 include/communication/adb/{adb_types.hpp,adb_error.hpp,adb_config.hpp,detail/transport.hpp,detail/escape.hpp} 与 src/communication/adb/{CMakeLists.txt,adb_config.cpp,detail/transport.cpp,detail/escape.cpp}。transport 层基于 comm::ProcessPipe：adb 路径解析（显式>env MYLIB_ADB_PATH>PATH）、serial 白名单、argv 化 exec/exec-out/exec-in、持久 shell 会话（ack 哨兵+超时+重试+stop 清理）、设备侧单引号转义与元字符拒绝、raw 显式开关与审计。同步 6 处登记：cmake/Variables.cmake 移除 adb、src/communication/CMakeLists.txt 加 add_subdirectory(adb)、根 CMakeLists.txt 伞目标、cmake/InstallRules.cmake、include/mylib_modules.h 的 register_adb_module（deps 改 communication+runtime）、tests/communication/CMakeLists.txt（test_adb 改 dep communication_adb + debug_test）。test_adb.cpp 先改成能编译的新 API 空壳（真正用例在 T7 收口）。
**涉及范围：** include/adb/**（删除）、src/adb/**（删除）、include/communication/adb/**（新增）、src/communication/adb/**（新增）、src/communication/CMakeLists.txt、cmake/Variables.cmake、CMakeLists.txt、cmake/InstallRules.cmake、include/mylib_modules.h、tests/communication/CMakeLists.txt、tests/communication/test_adb.cpp

**质量门：**

- [ ] cmake --build build --config Release --target mylib_communication_adb 成功，reconfigure 无 install(EXPORT) 报错
- [ ] grep 全库 build 配置中 mylib_adb/"adb" 模块项 0 命中；git status 显示 include/adb、src/adb 已删除
- [ ] transport 单测：路径解析优先级、serial 非法值拒绝、POSIX 转义注入用例（; | && $() 反引号 换行）、exec-out 二进制（含 \r\n 与 NUL）往返、持久 shell ack 超时与重启
- [ ] include/communication/adb 公共头不依赖 process_pipe/thread_pool（grep=0）；adb 目录内 comm::shell 调用 0 命中
- [ ] 检查点已写：git status 摘要、构建命令与结果、遗留风险（用户并行改动）

### T2 · envelope 协议层（编解码、CRC32C、NAL 切分、重同步）

**路线：** 路线 1
**改动意图：** 实现中层协议核心。envelope.hpp/cpp：按 C5 规格编码/解码，CRC32C（Castagnoli，查表实现，Windows/POSIX 一致）；解码器支持流式喂入（跨块半帧）、逐字节重同步、长度上限、seq/timestamp 单调性校验与 restart 标志。nal.hpp/cpp：H.264/H.265 Annex-B 解析（3/4 字节起始码、参数集/IDR/IRAP 判定、忽略首部脏字节、零长 NAL 丢弃、跨块缓冲）。对外只暴露 comm::adb 的 envelope/frame 视图与 codec/kind 元数据，不暴露 ProcessPipe。
**涉及范围：** include/communication/adb/envelope_view.hpp、include/communication/adb/detail/envelope.hpp、include/communication/adb/detail/nal.hpp、src/communication/adb/detail/envelope.cpp、src/communication/adb/detail/nal.cpp

**质量门：**

- [ ] roundtrip（含 0 长度与 8MiB 上限边界）单测通过
- [ ] 逐字节损坏/丢弃字节/垃圾前缀/跨块切分/一次喂入多帧 单测通过并输出 seq 连续性结论
- [ ] h264/h265 NAL 切分：3/4 字节起始码、SPS/PPS/IDR/IRAP 分类、跨块、首尾脏字节 单测通过
- [ ] version 高 4 位 flags 语义有单测（codec/restart/keyframe 组合）且与 README 字段表一致
- [ ] 检查点已写（单测命令与结果）

### T3 · screenrecord 流后端与状态机（h265→h264→PNG、180s 时限、重启与看门狗）

**路线：** 路线 1
**改动意图：** 下层传输之上的流协议实现。能力探测：解析 screenrecord --help 判定 --output-format 与 --time-limit 0 支持，试跑取首字节判定真实编码；命令构造（默认 --size 720x1280、可配 bitrate/size、--time-limit 0 或 175）；h265 失败退 h264，均不支持退 PNG（screencap -p 循环，可配间隔）；180s 时限处理：支持 0 则无限长 + 看门狗，否则 170s 主动重启（预建新进程、seq/timestamp 单调、首帧 RESTART、参数集随流）；数据通路：专用泵线程吃 ProcessPipe 输出→有界环形缓冲→NAL 切分→envelope→runtime 池分发给消费回调（池未初始化退回专用分发线程）；MemoryToken 预算 + BufferPool 固定块；状态机（idle/starting/streaming/restarting/degraded/stopped/failed）显式转移表。
**涉及范围：** include/communication/adb/screen_stream.hpp、include/communication/adb/detail/screenrecord_backend.hpp、include/communication/adb/detail/stream_state.hpp、src/communication/adb/screen_stream.cpp、src/communication/adb/detail/screenrecord_backend.cpp、src/communication/adb/detail/stream_state.cpp

**质量门：**

- [ ] mock 传输单测：探测顺序 h265→h264→PNG、--time-limit 0 与 175 两条路径、170s 重启（假时钟）seq/timestamp 不倒退且 RESTART 置位、看门狗（无数据/EOF）重启、缓冲上界与丢弃策略
- [ ] 状态机单测覆盖全部合法/非法转移（非法转移返回错误，不崩溃）
- [ ] 设备冒烟（MYLIB_ADB_TEST_DEVICE=127.0.0.1:16480）：capability 判定输出、启动流、收到 ≥30 帧（PNG 路径可接受；h26x 不可用时 SKIP 并说明）、stop 后进程无残留
- [ ] 检查点已写（含设备输出摘要与延迟/帧率样本）

### T4 · 触控推流（单指手势、sendevent 优先、input 兜底、ack 可靠）

**路线：** 路线 1
**改动意图：** 触摸设备发现与坐标映射：getevent -pl 解析 ABS_MT_POSITION_X/Y 范围与设备节点，结合 wm size/density 与 rotation 做映射；探针顺序：sendevent 存在 → shell 在 input 组/节点可写 → 试注入 ack 成功率（阈值可配，默认 100% 且 ≥20 次）；手势模型（down/move/up+时间戳，pointer id 预留），MOVE 合并（默认 8ms 窗口或积压阈值），批量下发并逐批 ack；失败/超时强制抬起（跟踪 id=-1/UP/SYN_REPORT）后报错；input 兜底用 input tap/swipe/motionevent（Java 进程开销记入延迟统计，兜底永不移除）。
**涉及范围：** include/communication/adb/touch_input.hpp、include/communication/adb/detail/touch_device.hpp、include/communication/adb/detail/touch_encoder.hpp、src/communication/adb/touch_input.cpp、src/communication/adb/detail/touch_device.cpp、src/communication/adb/detail/touch_encoder.cpp

**质量门：**

- [ ] mock shell 单测：合并窗口行为、sendevent 协议序列（DOWN/MOVE/UP+SYN）、失败强制抬起、探针失败自动降级 input、input 兜底命令构造
- [ ] 坐标映射单测：多分辨率/rotation 输入→raw 输出边界（含越界钳制）
- [ ] 设备冒烟：探针输出所选模式与成功率；tap/swipe 各 ≥5 次 ack 全成功；延迟样本写入检查点（sendevent 路径 P50≤5ms、P95≤15ms 若设备可达）
- [ ] 检查点已写（含模式判定与延迟统计）

### T5 · UI 布局树（uiautomator dump → XML → 节点树）

**路线：** 路线 1
**改动意图：** 采集：uiautomator dump /data/local/tmp/mylib_ui.xml + exec-out cat（避免 /dev/tty 文本混流），失败重试一次并清理设备临时文件；解析：自包含最小 XML 解析器（元素/属性/实体/自闭合/注释，容错尾随垃圾），构建 ui_node 树（class/resource-id/text/content-desc/package/bounds 等常用属性 + 子节点 + 深度/索引），对外提供 dump()、root()、find_by_text/id/class、bounds_rect、可选原始 XML；不做 AccessibilityNodeInfo 级直接访问。
**涉及范围：** include/communication/adb/ui_inspector.hpp、include/communication/adb/detail/ui_xml.hpp、src/communication/adb/ui_inspector.cpp、src/communication/adb/detail/ui_xml.cpp、tests/communication/adb_fixtures/window_dump.xml（测试夹具）

**质量门：**

- [ ] 夹具单测：真实 uiautomator dump 样例解析出节点数/关键属性/bounds 矩形；容忍尾随 "UI hierchary dumped to" 噪声与 CRLF
- [ ] 错误路径单测：无权限/超时/空输出/非 XML 输出返回 adb_error 而非崩溃
- [ ] 设备冒烟：dump 解析成功且 root 节点数 >0、rotation 与设备一致；find_by_text 命中样例
- [ ] 检查点已写

### T6 · 上层门面、设备绑定、命令直传安全、文件与安装

**路线：** 路线 1
**改动意图：** comm::adb 上层：adb_client（路径绑定、devices -l 解析、connect/disconnect、create_session）、adb_session（serial 绑定、shell(argv)/exec_out/exec_in、push/pull/install、生命周期与错误映射、状态机查询）、以组合而非虚函数分发把请求路由到协议层；命令直传：argv 化 + 设备侧转义 + 元字符/控制字符拒绝 + raw allow_unsafe 审计；文件与安装：push/pull（本地/远端路径校验）、install（-r，失败透出 stderr 摘要）；与 communication 错误体系对齐（adb_error + ADL）。
**涉及范围：** include/communication/adb/adb_client.hpp、include/communication/adb/adb_session.hpp、src/communication/adb/adb_client.cpp、src/communication/adb/adb_session.cpp

**质量门：**

- [ ] mock/离线单测：devices -l 解析、session 状态机、错误映射、raw 开关、push/pull/install 命令构造与失败路径
- [ ] 注入用例全拒（含 shell 元字符与换行）；session 析构不残留子进程（进程句柄清理）
- [ ] 设备冒烟：devices 列表含 127.0.0.1:16480、bind 成功、shell 回显、push/pull 往返一个临时文件（设备端 /data/local/tmp）、install 错误路径透出（无 APK 时）
- [ ] 检查点已写

### T7 · 测试收口、文档与模块说明

**路线：** 路线 1
**改动意图：** 把 tests/communication/test_adb.cpp 从空壳补成完整 debug::test 套件（离线套件 + 设备门控套件，环境变量 MYLIB_ADB_TEST_DEVICE/MYLIB_ADB_PATH，自动 adb connect host:port，SKIP 语义）；新增 tests/communication/adb_test_support.hpp（设备/夹具/假时钟/伪流辅助）；编写 include/communication/adb/README.md（按兄弟模块章节）与 docs/开发手册/communication/adb.md（新建目录，按固定章节）；核对 C11 与 C12（文档/代码一致、路径清单）。
**涉及范围：** tests/communication/test_adb.cpp、tests/communication/adb_test_support.hpp、tests/communication/CMakeLists.txt、include/communication/adb/README.md、docs/开发手册/communication/adb.md

**质量门：**

- [ ] 无设备环境：ctest -R test_adb 全过，设备用例打印 SKIP 且退出 0
- [ ] 有设备环境（127.0.0.1:16480 + E:\Environment\cmd\ADB\adb.exe）：设备用例全过或能力缺失项显式 SKIP
- [ ] README 章节齐全、示例可编译；开发手册六章齐全并与代码签名一致
- [ ] 检查点已写（含两套环境运行结果）

### T8 · 最终质量轮（路线 1 全量）

**路线：** 路线 1
**改动意图：** 只读全量审查，不改代码：全量构建 mylib_communication_adb + test_adb（Release）并跑 ctest；核对 C1–C12 逐条；检查旧分支残留（include/adb、src/adb、mylib_adb、adb::、MYLIB_ADB_WITH_OPENCV、comm::shell 调用）0 命中；核对元数据登记/导出/伞目标；抽查 envelope 规格与实现一致、设备冒烟结论；审查最终 diff 路径集合是否 ⊆ 方案清单；输出通过/未通过与具体问题清单（未通过则派修复轮）。
**涉及范围：** 全量读取，无写入

**质量门：**

- [ ] 全量构建 + ctest 结果（无设备）通过；设备冒烟结论引用自 T3–T7 检查点
- [ ] C1–C12 逐条勾选并附证据命令/输出
- [ ] 残留与导出检查 0 命中；diff 路径 ⊆ 方案清单
- [ ] 输出最终质量轮结论（通过/未通过 + 问题清单）

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-11-28T02:18:51.374Z] 用户追加了两条硬性要求（日志统一走 message 且默认不刷屏；测试程序放 tests/communication/adb 并对齐 build/tests/<CONFIG>/communication/adb 输出，含 >3 分钟实时显示的可视化连续解码观看程序）。方案文件是父会话负责的契约载体，必须由父会话把 C13/C14 补进 docs/compose/plans/2026-11-28-communication-adb-rewrite.md 后，子代理才能按定稿方案实现；子代理无权改方案。因此这一次直接编辑方案文件，不改任何代码。
- [2026-11-28T02:27:43.192Z] 用户更新了设备环境（7555 已关闭；模拟器改为 127.0.0.1:16480；另接入真机 078BD08041A00540，真机只允许用于视频推流验证，其余测试一律不用真机）。方案 C10 与 T3–T7 里的设备环境变量仍写 127.0.0.1:16480，会误导后续子代理与质量轮；必须由父会话把设备 env 与真机使用边界写进方案文件后才能继续派发实现，故本次直接编辑方案文件（不改代码）。
- [2026-11-29T03:38:59.791Z] 收尾阶段（文档更新 + 只暂存本次路径的提交 + 清理 + 删载体）按 workflow 由父会话执行：最终提交的暂存清单与 hunk 级筛选（CMakeLists.txt、cmake/Variables.cmake、README.md 三个文件混有用户并行改动）需要父会话直接核对，避免把并行改动带入提交；其余轮次仍由子代理执行。
- [2026-11-29T03:40:03.941Z] 收尾续做：hunk 级暂存脚本首次解析失败（README/CHANGELOG/CMakeLists/Variables 混有用户并行改动，必须逐 hunk 选入），需父会话修正解析后重跑并核对暂存清单再提交。
- [2026-11-29T03:40:42.613Z] hunk 补丁对 CMakeLists.txt 上下文不匹配（工作树与索引的 hunk 边界差异），改用「HEAD blob + 仅本次替换 → hash-object/update-index」的确定性方式暂存；这是收尾提交前的必要修正，仍不动用户并行改动。
- [2026-11-29T03:41:00.132Z] hash-object 写入的 blob 丢失 CRLF，导致 CMakeLists/Variables 暂存成整文件重写；需先 git reset 索引再以字节保真方式（cat-file 重定向读、保持 CRLF）重建 blob。仅改索引，不动工作树与用户改动。
- [2026-11-29T03:41:57.754Z] 用 --no-filters 绕过 autocrlf 的 clean 转换，让暂存 blob 与 HEAD 的 CRLF 一致（否则整文件行尾重写会污染提交）；同时补齐 adb 目录整体暂存并在校验 numstat 通过后提交。
- [2026-11-29T03:42:22.936Z] 暂存清单校验因 core.quotepath 把中文路径转义成八进制而误报「清单外」；改为 core.quotepath=false 复核后提交（暂存内容本身已正确：CMakeLists 1/1、Variables 0/1）。
- [2026-11-29T03:43:00.587Z] 收尾最后一步：核对 HEAD 树完整性、定位 fsck 报告的缺失 tree 是否与本次提交无关、清理 %TEMP% 中间文件（上次 Filter 参数写法错误未执行）。
- [2026-11-29T05:22:18.298Z] 无人值守阶段按用户「进入无人值守、自行推进」授权提交 T9 成果（6 个文件，修复审查轮已批准）；HEAD 因用户并行提交前进到 a1a02c4e，父会话需核对暂存清单后提交，避免带入用户改动。
- [2026-11-29T05:59:54.937Z] 修复审查轮已批准 T10；按无人值守授权补 CHANGELOG（T9+T10 条目）并提交 T10 的 5 个路径，父会话需核对暂存清单，避免带入用户并行改动。
- [2026-11-29T06:36:13.310Z] 修复审查已批准轮询修复；按无人值守授权提交（4 个 T9 文件 + 顺带修正审查指出的 adb.md 停止顺序措辞 + CHANGELOG 补一行），父会话核对暂存清单。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）

---
- [s-a1291b5ac1] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-a1291b5ac1（本次 19 个文件，载体共 19 个）
- [s-a1291b5ac1] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-a1291b5ac1（本次 22 个文件，载体共 22 个）

## 9. 用户追加要求（2026-11-28，补充约束，与上文同等效力）

### C13 日志规范（走 message，不刷屏）

- adb 模块所有日志统一走 message 模块：默认使用 `MES::_log`（`MES::get_log_enable()` 默认 false ⇒ 控制台不输出、由 `LogFileManager` 写盘归档）；禁止自建日志文件、`std::cout`/`printf` 或绕开 message 的打印。
- 热路径（每帧、每个 MOVE 点、每次 ack、每次读块）禁止逐次打日志；只允许状态变化/重启/降级/错误打点，必要时按时间窗限流（默认同一类 ≥1s 一条）。
- `MES::_err`/`MES::_war` 仅用于用户可见的一次性失败，不得在重连/重试循环里反复刷。
- 落地检查：`grep -rn "std::cout\|printf(" src/communication/adb` = 0；60s 流运行期间日志行数可控（检查点记录行数）；重连循环有单测或代码审读确认限流。

### C14 测试程序位置与可视化连续解码观看

- 测试程序目录按模块名取 `tests/communication/adb/`（用户原话写作 "tests/communicate/adb"，按现有 communication 命名规整；若坚持 communicate 另行确认），可执行输出到 `build/tests/<CONFIG>/communication/adb/`（在 CMakeLists 里显式设置 `RUNTIME_OUTPUT_DIRECTORY`，<CONFIG> 由生成器展开）。
- 必须包含一个「连续解码观看」程序：启动屏幕流 → 解码 → 实时显示图像；连续运行超过 3 分钟（默认 200s，参数可调），用于人工判断帧连续性、180s 时限处理与长跑稳定性；统计行输出 codec/seq/fps/restart/drop/bytes，便于肉眼判断。
- 解码只存在于测试程序内：H.264/H.265 用 ffmpeg（`res/bin/FFMPEG/ffmpeg.exe` 或 PATH 中的 ffmpeg）解到 rawvideo 再转 `cv::Mat`；PNG 帧用 `cv::imdecode`；库本体仍不解码（不违反「不做解码」）。
- 无设备/无显示环境：程序打印 SKIP 并退出 0；该程序不纳入 ctest 默认门禁（人工判据），但 T7 质量门与 T8 最终质量轮必须引用其构建结果与运行记录。
- 对 T7 的修订：T7 的 scope 增加 `tests/communication/adb/**`，T7 质量门追加「观看程序构建通过、无设备/无显示 SKIP 正常、有设备时连续 >3 分钟不出图/崩溃即未通过」；T8 最终质量轮核对 C1–C14。

### C15 设备使用边界（2026-11-28 更新，取代 C10 中的旧设备号）

- 模拟器（默认测试设备）：`127.0.0.1:16480`（旧 7555 已关闭；`adb connect 127.0.0.1:16480` 后 serial 即该地址）。除视频推流以外的所有设备用例（设备管理、命令直传、文件/安装、触控、UI 树、错误路径）一律只用这台。
- 真机：`078BD08041A00540`（Xiaomi 15 / dijun，用户设备）。**只允许用于视频推流验证**（screenrecord h26x 实机链路、envelope 收流、T7 观看程序），不得在真机上跑触控注入、push/pull/install、shell 直传等会产生设备副作用的用例；真机用例必须由独立开关 `MYLIB_ADB_TEST_REAL_DEVICE` 门控并显式打印所用 serial，未设置时 SKIP。
- 设备门控语义不变：`MYLIB_ADB_TEST_DEVICE=<serial>` 指定默认设备，`MYLIB_ADB_PATH=<adb.exe>` 指定 adb 路径；测试 setup 若 `devices` 中无该 serial 则自动 `adb connect`（仅当 serial 含 `:`）。
- 落地检查：T3/T4/T5/T6/T7 检查点必须写明本次用的 serial；真机运行记录只出现在视频推流相关条目；`rg "078BD08041A00540" src/` = 0（真机号不得硬编码进库代码）。
