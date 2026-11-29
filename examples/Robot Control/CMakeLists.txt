# examples/Robot Control/CMakeLists.txt
# Robot Control —— 机器人控制系统主程序（rhi 后端 gl 路径）
#                 + sim_robot_node（跨进程组播模拟驱动节点 demo）
#                 + ext_node_demo（外部第三方节点接入验收物，C3）
#
# 构建：cmake --build build --config <Debug|Release> --target robot_control sim_robot_node ext_node_demo
# 运行：build/bin/<配置>/Robot Control/rocore.exe
#       build/bin/<配置>/Robot Control/sim_robot_node.exe
#       build/bin/<配置>/Robot Control/ext_node_demo.exe
#
# 产物名说明：target 名保持 ASCII（robot_control，C6），产物名 rocore
# （robot control core）—— 用户 2026-11-28 显式裁定覆盖「中文 OUTPUT_NAME」先例，
# 仅限本示例，已记入方案 §7 台账。
#
# 配方来源（C6「照抄现有示例先例」）：
#   · 门禁 return() + 3D/GL 链接配方：examples/云杼/模型预览/CMakeLists.txt
#   · ASCII target 名 + bin/<配置>/<示例目录>/ 输出：
#       examples/云杼/模型预览（model_preview → 模型预览）
#   · SDL2 WHOLE_ARCHIVE 块 / MYLIB_UI_SDL2_ENABLED / copy_msvc_runtime：
#       examples/灵枢、examples/大庚剑阵
#
# 说明：输出子目录名 = 示例目录名「Robot Control」（与先例
#       `examples/云杼/模型预览 → bin/<cfg>/云杼/模型预览` 同一取法），
#       即方案 §8 运行口径里的 `<示例目录>` 占位。

# ── 门禁：SDL2 + ui 目标 + message::node + parser/file + OpenGL/GLEW + glm 不齐则整体跳过 ──
#（与 云杼/模型预览 同款：缺依赖只告警 + return()，不判构建失败）
# glm：T4 起 engine 反哺头（core/coordinate.h 的投影/拾取、orbit_camera、pick_math）
#      以 glm 为数学底座，与 tests/engine 同口径 find_package(glm CONFIG)。
find_package(glm CONFIG QUIET)
if(NOT (TARGET SDL2::SDL2 AND TARGET mylib_ui_core AND TARGET mylib_ui_sdl2 AND
        TARGET mylib_ui_rhi AND TARGET mylib_message AND TARGET mylib_message_node AND
        TARGET mylib_parser AND TARGET mylib_file AND OpenGL_FOUND AND GLEW_FOUND AND
        TARGET glm::glm))
    message(WARNING
        "SDL2/ui 后端目标、message::node、OpenGL/GLEW 或 glm 未齐备，跳过 Robot Control 示例构建"
        "（需要 vcpkg 安装 sdl2/sdl2-image/sdl2-ttf + nlohmann-json + glm）。")
    return()
endif()

set(ROBOT_CONTROL_SOURCES main.cpp)
set(SIM_ROBOT_NODE_SOURCES sim_robot_node.cpp)

add_executable(robot_control ${ROBOT_CONTROL_SOURCES})
add_executable(sim_robot_node ${SIM_ROBOT_NODE_SOURCES})

# T5：外部第三方节点接入验收物（方案 C3）。
# 只链接 message::node + parser + file + runtime —— **不链接** ui/rhi/engine/SDL2，
# 以证明第三方节点无需本程序任何 UI 侧模块即可接入同一组播协议。
add_executable(ext_node_demo tools/ext_node_demo.cpp)
target_include_directories(ext_node_demo PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(ext_node_demo PRIVATE
    mylib_message
    mylib_message_node
    mylib_parser
    mylib_file
    mylib_runtime
    mylib_network
)
set_target_properties(ext_node_demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control"
)
if(MSVC)
    add_custom_command(TARGET ext_node_demo POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:ext_node_demo>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()
add_custom_command(TARGET ext_node_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:ext_node_demo>/config"
    COMMENT "复制 Robot Control config 到输出目录"
)

foreach(_rc_target robot_control sim_robot_node)
    target_include_directories(${_rc_target} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    # 基础链接面：ui core + message（组播节点）+ parser（配置 JSON）+ file（exe 路径/读文件）
    # + runtime（线程池：TCP_Server accept 线程要投任务，未 init 会持续抛错）
    target_link_libraries(${_rc_target} PRIVATE
        mylib_ui_core
        mylib_message
        mylib_message_node
        mylib_parser
        mylib_file
        mylib_runtime
    )

    # SDL2 后端 + RHI OpenGL 适配器工厂：WHOLE_ARCHIVE 保证静态注册器不被剥除。
    # SDL2::SDL2main 在 mylib_ui_sdl2 中为 PRIVATE 链接不向下传递，故显式补链
    # （提供真正的入口 main/WinMain，回调 SDL_main）。
    target_link_libraries(${_rc_target} PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_sdl2>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_ui_rhi>
        SDL2::SDL2
        $<IF:$<TARGET_EXISTS:SDL2::SDL2main>,SDL2::SDL2main,>
        $<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image>,SDL2_image::SDL2_image,$<IF:$<TARGET_EXISTS:SDL2_image::SDL2_image-static>,SDL2_image::SDL2_image-static,>>
        $<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf>,SDL2_ttf::SDL2_ttf,$<IF:$<TARGET_EXISTS:SDL2_ttf::SDL2_ttf-static>,SDL2_ttf::SDL2_ttf-static,>>
    )
    target_compile_definitions(${_rc_target} PRIVATE MYLIB_UI_SDL2_ENABLED)

    # OpenGL/GLEW（rhi_ui_context / opengl_window_adapter 引用 GL 符号，
    # ui_rhi 为 PRIVATE 链接需补链 —— 同 云杼/模型预览）
    # glm：T4 engine 反哺头（coordinate/orbit_camera/pick_math）的数学底座
    target_link_libraries(${_rc_target} PRIVATE
        OpenGL::GL
        GLEW::GLEW
        glm::glm
    )

    # RHI 后端符号面补链（force_register_all / 后端注册 TU）
    target_link_libraries(${_rc_target} PRIVATE
        $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_opengl>
    )
    if(WIN32 AND TARGET mylib_rhi_dx12)
        target_link_libraries(${_rc_target} PRIVATE
            $<LINK_LIBRARY:WHOLE_ARCHIVE,mylib_rhi_dx12>
            d3d12
            dxgi
            dxguid
        )
    endif()

    # 输出目录：项目约定 build/bin/<配置>/<示例目录>/
    set_target_properties(${_rc_target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control"
    )

    # MSVC 运行时 DLL 构建后自动复制（同 灵枢/大庚剑阵）
    if(MSVC)
        set(_RUNTIME_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake")
        add_custom_command(TARGET ${_rc_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                -DOUTPUT_DIR=$<TARGET_FILE_DIR:${_rc_target}>
                -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
                -P "${_RUNTIME_SCRIPT}"
            COMMENT "Copying MSVC runtime DLLs..."
        )
    endif()
endforeach()

# 可执行名：target 保持 ASCII（C6），产物名 rocore（用户 2026-11-28 裁定，
# 覆盖「中文 OUTPUT_NAME」先例，仅限本示例；见方案 §7 台账）。
set_target_properties(robot_control PROPERTIES OUTPUT_NAME "rocore")

# 配置文件随构建复制到 exe 旁 config/（运行期 file::get_executable_path() 口径读取）
add_custom_command(TARGET robot_control POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:robot_control>/config"
    COMMENT "复制 Robot Control config 到输出目录"
)
add_custom_command(TARGET sim_robot_node POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:sim_robot_node>/config"
    COMMENT "复制 Robot Control config 到输出目录"
)

# T4：STL 资产随构建复制到 exe 旁 assets/（运行期 file::get_executable_path 口径读取；
# 来源与许可见 examples/Robot Control/README.md §STL 资产，方案 §4.7）
add_custom_command(TARGET robot_control POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:robot_control>/assets"
    COMMENT "复制 Robot Control assets 到输出目录"
)
