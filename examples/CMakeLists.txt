# 示例程序构建配置
# 仅保留真正的示例程序，测试程序已统一迁移到 tests/ 目录

# ------------------------------------------------------------------------------
# T3 Vulkan 符号面补链（目录级，覆盖 examples/ 全部子目录目标）
# ------------------------------------------------------------------------------
# 全局存在性宏 MYLIB_RHI_HAS_VULKAN 下，凡触达 force_register_all() /
# backend_registry::instance() / context_factory::create 的 TU 都会引用
# rhi::vulkan::register_backend（实现随 mylib_rhi_vulkan、最终 exe 解析）
# ⇒ 该 exe 须链接本构建全部已构建后端，否则 LNK2001。
# 此处目录级 link_libraries 一次性覆盖全部示例目标（等价于逐目标补链，
# 静态库未触达符号不拉入 obj；各示例既有的 WHOLE_ARCHIVE dx12/opengl 行不动）。
if(TARGET mylib_rhi_vulkan)
    link_libraries(mylib_rhi_vulkan)
endif()

# docker-helper — Docker 容器管理平台（前端+后端架构）
add_subdirectory(docker-helper)

# ai_cli — 统一 AI 命令行工具（前端+后端架构，Phase 1 模拟数据）
add_subdirectory(ai_cli)

# my-cloud 私有云系统（客户端/服务器示例，测试已迁出）
add_subdirectory(my-cloud)

# 大庚剑阵 —— WindowUI(SDL2) 复刻 three.js 飞剑粒子群动画
add_subdirectory(大庚剑阵)

# 灵枢 —— 单 exe 多角色本地 AI 工具示例（前端启动器 / 后端常驻 / 业务命令）
add_subdirectory(灵枢)

# yolov8_train —— YOLOv8 交互式训练配置和启动程序
add_subdirectory(yolov8_demo)

# model —— 交互式训练 + 实时推理单 exe（yolov8_demo 的拆分整合）
add_subdirectory(model)

# 脚本管理器 —— AI::tool 多格式工具统一前端（三区终端客户端 / --server MCP stdio 服务）
add_subdirectory(脚本管理器)
add_subdirectory(云杼)

# 智能体陪伴 —— AI::agent 自流转轮转引擎控制台 demo（llm_config + config 预设 → agent_loop → stdin 插话）
add_subdirectory(智能体陪伴)

# 数据集标注 —— WindowUI(SDL2) 图像目标检测标注软件
add_subdirectory(数据集标注)

# 手机管理 —— adb 设备管理主程序（--list / --show，屏幕流实时显示；原 tests adb_demo 迁入）
add_subdirectory(手机管理)
add_subdirectory(网关)
add_subdirectory("Robot Control")

# ------------------------------------------------------------------------------
# examples 聚合构建目标（STANDARDS §4.6「examples（需补建）」，本轮补建）
# ------------------------------------------------------------------------------
# 递归收集机制：从 examples/ 根出发，用 DIRECTORY 属性读每个已 add_subdirectory
# 处理过的目录——BUILDSYSTEM_TARGETS 给该目录内直接定义的构建目标，
# SUBDIRECTORIES 继续下钻——汇总后挂到聚合目标 examples 上；不硬编码目标名
# 清单，新增示例目录自动纳入。用途见 §4.6：库代码改动后的回归构建。
function(_mylib_collect_example_targets dir out_var)
    get_property(_targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
    get_property(_subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
    set(_all ${_targets})
    foreach(_sub IN LISTS _subdirs)
        _mylib_collect_example_targets("${_sub}" _sub_targets)
        list(APPEND _all ${_sub_targets})
    endforeach()
    set(${out_var} "${_all}" PARENT_SCOPE)
endfunction()

# 在定义聚合目标之前收集，避免 examples 自依赖
_mylib_collect_example_targets("${CMAKE_CURRENT_SOURCE_DIR}" _MYLIB_EXAMPLE_TARGETS)
add_custom_target(examples)
add_dependencies(examples ${_MYLIB_EXAMPLE_TARGETS})
