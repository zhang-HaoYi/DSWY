# ==============================================================================
# communication/adb 子模块构建配置
# 安卓调试（下层传输层）：adb 路径绑定、serial 白名单、argv 化 exec/exec-out/exec-in、
# 持久 shell 会话与设备侧单引号转义。目标名 dswy_communication_adb（真实目标 dswy_communication_adb）。
# 中层协议层（T2）：envelope 帧编解码（CRC32C + 重同步）与 Annex-B NAL 切分。
# 屏幕流后端（T3）：screenrecord 能力探测/三阶回退/重启看门狗/状态机与公共 screen_stream。
# 触控推流（T4）：触摸设备发现与坐标映射、sendevent/input 双模编码、批 ack 与强制抬起。
# UI 布局树（T5）：uiautomator dump 采集（落盘+cat+清理）、自包含 XML 解析、节点查询。
# 上层门面（T6）：adb_client（设备发现/connect/会话创建）与 adb_session（绑定/命令直传/
# push/pull/install/惰性组件），命令 argv 化 + 序列号白名单 + raw 显式开关与审计。
# 三段结构：CMake 变量声明区 -> 变量别名向后兼容区 -> 正文要求合规区
# ==============================================================================

# ------------------------------------------------------------------------------
# CMake 变量声明区（DSWY_* 规范名）
# ------------------------------------------------------------------------------
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/DSWYDebugConfig.cmake")

mylib_add_library(
    NAME communication_adb
    SOURCES
        adb_config.cpp
        adb_client.cpp
        adb_session.cpp
        screen_stream.cpp
        touch_input.cpp
        ui_inspector.cpp
        detail/escape.cpp
        detail/transport.cpp
        detail/envelope.cpp
        detail/nal.cpp
        detail/screenrecord_backend.cpp
        detail/stream_state.cpp
        detail/touch_device.cpp
        detail/touch_encoder.cpp
        detail/ui_xml.cpp
    HEADERS
        ${CMAKE_SOURCE_DIR}/include/communication/adb/adb_error.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/adb_types.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/adb_config.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/adb_client.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/adb_session.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/envelope_view.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/screen_stream.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/touch_input.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/ui_inspector.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/escape.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/transport.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/envelope.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/nal.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/screenrecord_backend.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/stream_state.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/touch_device.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/touch_encoder.hpp
        ${CMAKE_SOURCE_DIR}/include/communication/adb/detail/ui_xml.hpp
    DEPENDS
        communication
        runtime
)

# ------------------------------------------------------------------------------
# 变量别名向后兼容区（保留 dswy_communication_adb 目标名）
# ------------------------------------------------------------------------------
set(_DSWY_COMMUNICATION_ADB_REAL_TARGET dswy_communication_adb)

# ------------------------------------------------------------------------------
# 正文要求合规区
# ------------------------------------------------------------------------------
# 说明：runtime 在根模块列表中晚于 communication 配置；CMake 在 generate
# 阶段解析 target_link_libraries 的裸目标名，因此这里的前向引用是合法的。
