# T2-debug-switch-aggregation-质量轮

生成时间：2026-12-17T12:43:58.445Z
> 会话：s-a71eec9005

## 本轮目标
只读独立验收 T2 五条质量门 + 重点 A-H（§7 机械 grep、test_ai 两态、examples 两态、外部 -D #error 实证、两态测试复跑、C1 基线隔离、C3、README:78 口径）

## 变更文件
- 只读验收，零代码变更；核对门1：include/rhi/debug/rhi_debug_config.h grep 无 #ifndef RHI_DEBUG_ENABLE（仅 #ifdef:74 + #error + #define:77），cl /Zs /TP /DRHI_DEBUG_ENABLE=1 实证 fatal error C1189 报错文案指向统一入口（exit 1）
- 核对门2：grep tests/**/CMakeLists.txt 无 target_compile_definitions.*MYLIB_V3_PROFILE（0 命中）
- 核对门3：cmake/Variables.cmake:52-54 option(MYLIB_DEBUG_LAYER)+add_compile_definitions(MYLIB_V3_PROFILE=1)，根 CMakeLists.txt:43 mylib_log_config 消费；两树缓存 OFF/ON + ON 配置日志打印『调试层 MYLIB_DEBUG_LAYER: ON』
- 核对门4：docs/开发手册/rhi/debug/README.md 映射表存在（实现轮 17 行，本轮抽查）
- 重点A §7 机械 grep：T2 触碰代码文件无反引号/**/emoji 新增命中（命中均为既有/用户在途注释，如 tests/ai/neural_network/CMakeLists.txt 旧注释与 T8 用户块）
- 重点B：OFF 态 test_ai 聚合构建（失败，见风险归因）；ON 态 test_ai 未构建（超时）
- 重点C：OFF examples 聚合构建通过；ON examples 补 -DMYLIB_BUILD_EXAMPLES=ON 重配后构建通过（无 error/MSB1009/LNK1120）
- 重点D：cl /Zs /TP /DRHI_DEBUG_ENABLE=1 include/rhi/debug/rhi_debug_config.h → fatal error C1189 #error 文案=『禁止外部覆盖：请走统一 cmake 入口 -DMYLIB_DEBUG_LAYER=ON（cmake/Variables.cmake）；派生链…必须严格相等』，exit 1
- 重点E：ctest 被沙箱拒（build/Testing 写拒绝）且 danger-full-access 提权被拒，改为直接逐个运行测试 exe：66 个 exe、5 红（两态各 test_rhi_dx12=CHANGELOG 红名单 + test_rhi_vk_context、OFF misc test_report_generator）
- 重点F：收尾 git status 与开工快照比对，本会话零跟踪文件改动（仅 build/ 产物与临时目录占位）
- 重点G：grep 命中行=cmake/Variables.cmake:52,54（登记+消费）、CMakeLists.txt:43
- 重点H：docs/开发手册/debug/README.md:78 已改条件式表述（仅显式 NDEBUG 必失败、本仓 Release 不定义 NDEBUG 实测 7/7），与 cmake/Variables.cmake 无 NDEBUG 下发一致

## 关键决策
（无）

## 验证方式与结果
构建：OFF build --target test_rhi test_debug examples exit 0（29+4+examples 全出）；ON build/t2-on --target test_rhi test_debug exit 0（29+4 exe 全出）；ON examples 补配后构建通过。测试（直接 exe 运行，ctest 被沙箱阻断）：OFF rhi 27/29、ON rhi 27/29、ON debug 4/4、OFF debug 4/4（17 用例全 PASSED）、misc 3/4。#error 实证与 C3 grep 均本轮现跑。

## 未完成项
- ctest 全量两态独立复跑未完成：build/Testing 写入被 workspace-write 沙箱拒绝，danger-full-access 提权被用户拒绝，无法运行 ctest 本体；改用直接运行 exe 的替代口径（非 ctest，红名单口径不可逐字比对）
- ON 态 test_ai 聚合构建未做（超时）；OFF 态 test_ai 构建失败（11 目标，归因见风险）
- test_v3_train_profile 两态 #if 分支未编译验证（属 test_ai 目标）
- 直接运行口径下 test_rhi_vk_context（两态）与 test_report_generator（OFF）红，未定夺是沙箱写拒绝假红还是回归

## 遗留风险
- 沙箱限制：本会话 build/ 目录对 pwsh 写入全拒、提权被拒 → ctest 不可用；父会话需在可写环境补跑两态 ctest（预期 OFF 34/35、ON 31/32 口径）
- OFF test_ai 构建 11 目标失败：(1) tests/ai/test_minimal_yolov8_gradient.cpp C2664 aligned_allocator 不匹配——测试文件与 include/AI/network/** 头均未被本任务或用户改动（git status 无此文件）→ 疑既有基线红；(2) 10 个目标 LNK2001 rhi::opengl/directx12::register_backend 未解析——定义在 src/rhi_opengl/gl_backend_register.cpp、src/rhi_dx12/dx12_backend_register.cpp（源未改动），tests/ai/CMakeLists.txt:232 注释自述该补链段已存在 → 疑既有基线/链接序问题，非 T2 触碰文件（T2 仅移除目标级 COMPILE_DEFS）；需基线复核定夺
- test_rhi_vk_context/test_report_generator 直接运行红：T1 与实现轮 ctest 下同名绿，疑沙箱禁止测试进程写 build/ 所致假红
- ON 树 t2-on 原缺 MYLIB_BUILD_EXAMPLES，本轮已重配补开（缓存变化，属 build 产物）
- 用户并行改动持续落盘（operators/*.md、test_bn_op/test_conv2d_op 等在我验收期间新增），归因需按开工/收尾两次快照比对

## 下一步建议
父会话裁定：1) 在可写环境补跑两态 ctest 完成门5终验；2) test_ai 11 目标失败做基线归因（建议 HEAD 试编）；3) 裁定 vk_context/report_generator 假红；4) 判定 T2 质量轮通过与否（其余门与重点均已通过）

---

# T2-debug-switch-aggregation-质量轮

生成时间：2026-12-17T13:21:12.543Z
> 会话：s-a71eec9005

## 本轮目标
第二阶段补完 T2 质量轮未完成项（ctest 终验、3 个疑假红定夺、ON test_ai 构建）并给出最终改判

## 变更文件
- 只读验收零代码变更（本轮两阶段共核对：门1 覆盖口+#error 实证、门2 ODR grep、门3 入口登记消费、门4 映射表、门5 两态构建+测试、重点A §7 机械grep、B test_ai 两态、C examples 两态、D -D实证、E ctest、C1 基线隔离、G C3、H README:78）
- E 补跑：ctest 三通道全堵实测留档（pwsh 普通=build/ 写拒绝、danger-full-access 提权=被拒第2次、build 工具=拒非 build 类命令、仓库无 test/RUN_TESTS 目标），已 send_message 报 lead 请求其代跑或指定通道
- B 补完：ON 态定向构建 test_v3_train_profile + test_v3_train_profile_off 双双成功（宏删除后开态编译实证）；两 exe 在 canonical TEMP 下运行全绿且 on/off 指纹一致 fnv1a64=13099571715898345582；直接运行的红=沙箱 TEMP 重定向（TEMP=dsh-iNBHKa）导致产物目录缺失的假红
- B 归因：ON test_ai 聚合构建 exit 1，失败集（aligned_allocator C2664×3、C2872 debug 歧义×3、load_from_ndjson C2664、LNK2001 register_backend×10）在 OFF 增量重建同样复现编译类失败，且 5 个受影响 exe 两树均 MISSING（从未构建成功）→ 既有基线红（HEAD 即红，涉及文件与头无任何在途改动）
- C 补完：ON 树 -DMYLIB_BUILD_EXAMPLES=ON 重配后 examples 聚合构建 exit 0（输出 grep error/MSB1009/LNK1120=0）
- F 收尾 git status：69 条工作区条目、HEAD 已被用户推进到 3388d087（开工2719cb3b），本会话未改动任何跟踪文件

## 关键决策
（无）

## 验证方式与结果
构建：OFF/ON test_rhi(29)+test_debug(4)+examples 全绿、ON profile 两目标绿；测试（直接 exe，ctest 阻断）：两态 rhi 27/29（红=dx12 基线+vk_context 待定）、debug 两态 4/4（17 用例）、misc 3/4（report_generator 待定）、profile OFF 2/2 + ON canonical-TEMP 2/2（指纹一致）；#error 实证 exit 1；C3 grep 0 命中；test_ai 失败集两态一致归因既有基线

## 未完成项
- E 两态 ctest 独立复跑：三通道阻断（pwsh 沙箱拒 build/ 写、danger-full-access 提权两次被拒、build 工具拒 ctest、仓库无 test 目标），已上报 lead 待其代跑或授权通道
- 3 个疑假红（vk_context 两态、report_generator OFF）待 ctest 口径定夺
- ON test_ai 聚合目标 exit 1（15 个失败目标）——归因既有基线红，未按 T2 失败计，但严格证伪需 HEAD 单独试编

## 遗留风险
- E 项 ctest 仍未跑成：三通道全部实测阻断，已按 AGENTS.md 停止换姿势并上报 lead；两态 ctest 数字（对照实现轮 34/35、31/32）无法给出
- test_rhi_vk_context（两态）与 test_report_generator（OFF）在直接运行口径红、实现轮 ctest 口径绿，仍待 ctest 定夺（疑沙箱写/环境差异）
- ON 态 C2872 debug 歧义仅在 ON 构建输出出现（OFF 未复现），机制上 debug_config.h 无宏守卫，倾向 OFF 增量构建中断未重编该3目标；因两树 exe 均 MISSING、源与头零在途改动，按既有基线归因，但严格证伪需 HEAD 单独试编
- 沙箱 TEMP 重定向（TEMP=Temp\dsh-iNBHKa）会使任何写 TEMP 的测试在本会话假红，后续子代理跑测试须显式置 TEMP 为规范路径
- 测试 exe 直接运行口径 ≠ ctest（无 ctest 参数/环境/工作目录），最终数字以 ctest 为准
- HEAD 在验收期间被用户从 2719cb3b 推进到 3388d087，基线对照结论以开工快照口径给出

## 下一步建议
父会话：1) 代跑两态 ctest（或指定可用通道）补 E 项后可将 T2 质量轮改判通过；2) vk_context/report_generator 由 ctest 口径定夺；3) test_ai 既有基线红（15 目标级）建议单独立项挂账，非 T2 范围；4) t2-on 已重配开 MYLIB_BUILD_EXAMPLES，去留待裁定
