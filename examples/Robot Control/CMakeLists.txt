# examples/Robot Control/CMakeLists.txt
# Robot Control —— 机器人控制系统主程序（rhi 后端 gl 路径）
#                 + sim_robot_node（跨进程组播模拟驱动节点 demo）
#                 + ext_node_demo（外部第三方节点接入验收物，C3）
#                 + camera_fps_probe（相机组播链路帧率取证探针，独立只订阅 exe）
#
# 构建：cmake --build build --config <Debug|Release>
#       --target robot_control sim_robot_node ext_node_demo camera_fps_probe
#       stereo_camera_node realsense_camera_node（3 期 T3 两个深度相机官方包）
# 运行：build/bin/<配置>/Robot Control/rocore.exe
#       build/bin/<配置>/Robot Control/package/sim_robot_node/sim_robot_node.exe
#       build/bin/<配置>/Robot Control/package/ext_node_demo/ext_node_demo.exe
#       build/bin/<配置>/Robot Control/package/camera_fps_probe/camera_fps_probe.exe
#       build/bin/<配置>/Robot Control/package/stereo_camera_node/stereo_camera_node.exe
#       build/bin/<配置>/Robot Control/package/realsense_camera_node/realsense_camera_node.exe
#       （python_sidecar / yolov8-pose 为外部 py 节点，源在
#         examples/Robot Control Python Node/，构建复制到
#         build/bin/<配置>/Robot Control/package/<包名>/）
#       （UV 工具链复制到 build/bin/<配置>/Robot Control/bin/UV/）
# 包管理：rocore.exe --list（列 exe 旁 package/ 有效包）
#         rocore.exe --run <包名>（按 request.json 链式拉起后进 GUI，见 README §2.1）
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
        TARGET mylib_parser AND TARGET mylib_file AND TARGET mylib_python AND
        OpenGL_FOUND AND GLEW_FOUND AND
        TARGET glm::glm))
    message(WARNING
        "SDL2/ui 后端目标、message::node、parser/file/python(venv+uv)、OpenGL/GLEW 或 glm 未齐备，跳过 Robot Control 示例构建"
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
# 输出目录（方案 2026-11-29 D1）：sim/ext 移入 package/<包名>/，rocore 留根；
# config/MSVC 运行时/vcpkg DLL 复制均走 $<TARGET_FILE_DIR> 自动跟随
set_target_properties(ext_node_demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control/package/ext_node_demo"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control/package/ext_node_demo"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control/package/ext_node_demo"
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
# 包清单（方案 D2）：request.json 源端仅入库这一份，随 target 落到包目录
add_custom_command(TARGET ext_node_demo POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/package/ext_node_demo/request.json"
        "$<TARGET_FILE_DIR:ext_node_demo>/request.json"
    COMMENT "复制 ext_node_demo request.json 到包目录"
)

# 相机组播链路帧率取证探针：独立 exe，只订阅 image/depth 两路组播话题统计帧率。
# 与主门禁内的 ext_node_demo 同款依赖面（无 ui/rhi/engine/SDL2，不需 OpenCV/realsense）。
add_executable(camera_fps_probe tools/camera_fps_probe.cpp)
target_include_directories(camera_fps_probe PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(camera_fps_probe PRIVATE
    mylib_message
    mylib_message_node
    mylib_parser
    mylib_file
    mylib_runtime
    mylib_network
)
set_target_properties(camera_fps_probe PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control/package/camera_fps_probe"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control/package/camera_fps_probe"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control/package/camera_fps_probe"
)
if(MSVC)
    add_custom_command(TARGET camera_fps_probe POST_BUILD
        COMMAND ${CMAKE_COMMAND}
            -DOUTPUT_DIR=$<TARGET_FILE_DIR:camera_fps_probe>
            -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
            -P "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake"
        COMMENT "Copying MSVC runtime DLLs..."
    )
endif()
add_custom_command(TARGET camera_fps_probe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/config"
        "$<TARGET_FILE_DIR:camera_fps_probe>/config"
    COMMENT "复制 Robot Control config 到 camera_fps_probe 输出目录"
)
# 包清单（方案 D2）：request.json 源端仅入库这一份，随 target 落到包目录；
# packages[] 声明 realsense_camera_node 为链式依赖（4 期 T2 对象形态，args --quiet）
add_custom_command(TARGET camera_fps_probe POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/package/camera_fps_probe/request.json"
        "$<TARGET_FILE_DIR:camera_fps_probe>/request.json"
    COMMENT "复制 camera_fps_probe request.json 到包目录"
)

foreach(_rc_target robot_control sim_robot_node)
    target_include_directories(${_rc_target} PRIVATE
        ${CMAKE_SOURCE_DIR}/include
        ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    # 基础链接面：ui core + message（组播节点）+ parser（配置 JSON）+ file（exe 路径/读文件）
    # + runtime（线程池：TCP_Server accept 线程要投任务，未 init 会持续抛错）
    # + python（T2/D9：--run 的 python 包用 python::uv/venv_check/venv_create，
    #   只调用不修改库；传递依赖 mylib_communication 由 mylib_python PUBLIC 带入）
    target_link_libraries(${_rc_target} PRIVATE
        mylib_ui_core
        mylib_message
        mylib_message_node
        mylib_parser
        mylib_file
        mylib_runtime
        mylib_python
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

    # 输出目录见下方「rocore 留根 / sim 移入 package/」块（方案 D1，避免
    # foreach 内平铺写死后又要覆盖）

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

# 门禁补链（2 期 T4）：stl_model 自 T1 起为库内 TU（stl_model.cpp），robot_control
# 与 sim_robot_node 须链 mylib_engine —— 链接面按 T3 验证过的配方放 python 段之后。
# mylib_engine DEPENDS rhi/message/runtime/parser（CMake 传递依赖自动展开），
# 本示例已显式链 mylib_ui_core/mylib_message/mylib_parser/mylib_file/mylib_runtime/
# mylib_python + rhi_opengl —— 无循环（engine 不依赖 ui 示例侧目标）、无重复符号
# （同一静态库多目标共享 T3 实测通过）。
if(TARGET mylib_engine)
    target_link_libraries(robot_control PRIVATE mylib_engine)
    target_link_libraries(sim_robot_node PRIVATE mylib_engine)
else()
    message(WARNING "mylib_engine 目标不存在，robot_control 的 stl_model 符号将无法解析")
endif()

# 输出目录（方案 2026-11-29 D1）：项目约定 build/bin/<配置>/<示例目录>/ ——
# rocore 留根；sim_robot_node 移入 package/sim_robot_node/（ext 见上方块）。
# config/MSVC 运行时/vcpkg applocal DLL 复制全部用 $<TARGET_FILE_DIR>，
# 随新输出目录自动跟随（实现轮从新路径实跑验证 DLL 可解析）。
set_target_properties(robot_control PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control"
)
set_target_properties(sim_robot_node PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control/package/sim_robot_node"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control/package/sim_robot_node"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control/package/sim_robot_node"
)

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
# 包清单（方案 D2）：request.json 源端仅入库这一份，随 target 落到包目录
add_custom_command(TARGET sim_robot_node POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/package/sim_robot_node/request.json"
        "$<TARGET_FILE_DIR:sim_robot_node>/request.json"
    COMMENT "复制 sim_robot_node request.json 到包目录"
)

# T4：STL 资产随构建复制到 exe 旁 assets/（运行期 file::get_executable_path 口径读取；
# 来源与许可见 examples/Robot Control/README.md §STL 资产，方案 §4.7）
add_custom_command(TARGET robot_control POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:robot_control>/assets"
    COMMENT "复制 Robot Control assets 到输出目录"
)

# T1（方案 D1 + 本次 C1 迁移）：外部 py 节点包 python_sidecar —— 三脚本 +
# request.json + requirements.txt 复制到 exe 旁 package/python_sidecar/。
# 源已迁入交付物集 examples/Robot Control Python Node/python_sidecar/；跨示例
# 复制用 ${CMAKE_SOURCE_DIR} 显式源路径；只按文件名复制这 5 个，不用
# copy_directory 整目录，避免带进 __pycache__ 等无关内容（models/cup.pmx 由
# 下方模型样本复制块从 tests/engine/res/models 落到包内 models/）。
set(_PY_SIDECAR_SRC "${CMAKE_SOURCE_DIR}/examples/Robot Control Python Node/python_sidecar")
set(_PY_SIDECAR_DST "$<TARGET_FILE_DIR:robot_control>/package/python_sidecar")
add_custom_command(TARGET robot_control POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_PY_SIDECAR_DST}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_PY_SIDECAR_SRC}/announce.py"      "${_PY_SIDECAR_DST}/announce.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_PY_SIDECAR_SRC}/publish.py"       "${_PY_SIDECAR_DST}/publish.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_PY_SIDECAR_SRC}/subscribe.py"     "${_PY_SIDECAR_DST}/subscribe.py"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_PY_SIDECAR_SRC}/request.json"     "${_PY_SIDECAR_DST}/request.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_PY_SIDECAR_SRC}/requirements.txt" "${_PY_SIDECAR_DST}/requirements.txt"
    COMMENT "复制 python_sidecar 包（三 py + request.json + requirements.txt）到 exe 旁 package/"
)

# T1（方案 C1）：yolov8-pose 交付物复制到 exe 旁 package/yolov8-pose/。
# 该目录文件量大（T4 持续增补，数百文件级），逐文件写死不现实，改用配置期
# file(GLOB_RECURSE ... CONFIGURE_DEPENDS) 求值 + foreach 展开为 POST_BUILD 的
# copy_if_different 序列：glob 在配置期算出文件列表，POST_BUILD 命令里 foreach
# 展开的正是这份配置期列表；CONFIGURE_DEPENDS 保证 T4 新增/删除文件后构建时
# 自动重新配置、列表刷新（方案 §6 T1 已写明此机制）。过滤 __pycache__ 与
# *.pyc，两者既不入库也不出包。
set(_YOLO_SRC "${CMAKE_SOURCE_DIR}/examples/Robot Control Python Node/yolov8-pose")
set(_YOLO_DST "$<TARGET_FILE_DIR:robot_control>/package/yolov8-pose")
if(IS_DIRECTORY "${_YOLO_SRC}")
    file(GLOB_RECURSE _YOLO_FILES CONFIGURE_DEPENDS "${_YOLO_SRC}/*")
    set(_YOLO_COPY_COMMANDS COMMAND ${CMAKE_COMMAND} -E make_directory "${_YOLO_DST}")
    foreach(_yolo_file IN LISTS _YOLO_FILES)
        if(IS_DIRECTORY "${_yolo_file}")
            continue()
        endif()
        if(_yolo_file MATCHES "__pycache__" OR _yolo_file MATCHES "\\.pyc$")
            continue()
        endif()
        file(RELATIVE_PATH _yolo_rel "${_YOLO_SRC}" "${_yolo_file}")
        get_filename_component(_yolo_rel_dir "${_yolo_rel}" DIRECTORY)
        if(_yolo_rel_dir)
            list(APPEND _YOLO_COPY_COMMANDS
                COMMAND ${CMAKE_COMMAND} -E make_directory "${_YOLO_DST}/${_yolo_rel_dir}")
        endif()
        list(APPEND _YOLO_COPY_COMMANDS
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_yolo_file}" "${_YOLO_DST}/${_yolo_rel}")
    endforeach()
    add_custom_command(TARGET robot_control POST_BUILD ${_YOLO_COPY_COMMANDS}
        COMMENT "复制 yolov8-pose 包到 exe 旁 package/（配置期 glob 展开，排除 __pycache__ 与 *.pyc）"
    )
else()
    message(STATUS "Robot Control: yolov8-pose 源目录不存在，跳过复制")
endif()

# T1（方案 C2）：UV 工具链整目录复制到 exe 旁 bin/UV/（uv.exe + uvx.exe），
# 供 uv 查找链的 exe 旁候选探测。仿 手机管理 phone_copy_dependency 先例：
# 源目录缺失只 STATUS 提示跳过，不判构建失败。
set(_UV_SRC "${CMAKE_SOURCE_DIR}/res/bin/UV")
if(IS_DIRECTORY "${_UV_SRC}")
    add_custom_command(TARGET robot_control POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:robot_control>/bin/UV"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${_UV_SRC}" "$<TARGET_FILE_DIR:robot_control>/bin/UV"
        COMMENT "复制 UV 工具链到 exe 旁 bin/UV"
    )
else()
    message(STATUS "Robot Control: res/bin/UV 不存在，跳过复制（运行期回退环境变量/PATH）")
endif()

# 2 期 T4（方案 D7）：模型资产复制 —— 源端不新增第三方模型入库（C5），样本
# 只从 tests/engine/res/models 与本示例 assets/ 复制到构建输出：
#   ① 构建输出 assets/models/（rocore 旁）：robot.stl（本示例自有资产）+
#      cube.obj + minimal.gltf + pmx 小样本（杯.pmx，17KB 目录组外单文件）
#   ② 各包 models/：sim_robot_node ← robot.stl（request.models 声明）、
#      python_sidecar ← pmx 小样本（request.models 声明）、ext_node_demo 不声明
# pmx 样本源路径含中文——cmake -E copy_if_different 对 UTF-8 源路径在
# 中文 Windows 下可能编码失败，实跑验证；失败时退让：仅复制 cube.obj/
# minimal.gltf/robot.stl，并在检查点记录（方案 §5 风险预案）。
set(_ROBOT_MODELS_SRC "${CMAKE_SOURCE_DIR}/tests/engine/res/models")
set(_RC_ASSETS_MODELS "$<TARGET_FILE_DIR:robot_control>/assets/models")
set(_RC_SIM_MODELS "$<TARGET_FILE_DIR:sim_robot_node>/models")
set(_RC_PY_MODELS "${_PY_SIDECAR_DST}/models")
set(_PMX_SAMPLE "${_ROBOT_MODELS_SRC}/茜特拉莉_夏日/杯.pmx")
add_custom_command(TARGET robot_control POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_RC_ASSETS_MODELS}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_RC_SIM_MODELS}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_RC_PY_MODELS}"
    # stl 用本示例自有 assets/robot.stl（T1 已同步进 tests/engine/res/models）
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/robot.stl"
        "${_RC_ASSETS_MODELS}/robot.stl"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/robot.stl"
        "${_RC_SIM_MODELS}/robot.stl"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/cube.obj"
        "${_RC_ASSETS_MODELS}/cube.obj"
    # 取证④用：obj/gltf 样本同步落 sim 包 models/（request.models 临时指向时
    # 无需手工复制；正式声明恢复 robot.stl 后此两份为冗余样本，无害）
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/cube.obj"
        "${_RC_SIM_MODELS}/cube.obj"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/minimal.gltf"
        "${_RC_SIM_MODELS}/minimal.gltf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/minimal.bin"
        "${_RC_SIM_MODELS}/minimal.bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/minimal.gltf"
        "${_RC_ASSETS_MODELS}/minimal.gltf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_ROBOT_MODELS_SRC}/minimal.bin"
        "${_RC_ASSETS_MODELS}/minimal.bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_PMX_SAMPLE}"
        "${_RC_ASSETS_MODELS}/cup.pmx"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${_PMX_SAMPLE}"
        "${_RC_PY_MODELS}/cup.pmx"
    COMMENT "复制模型样本到 assets/models/ 与各包 models/（2 期 T4，D7）"
)

# ==============================================================================
# 3 期 T3（方案 §6 T3 / D13 / D16 / R9 / R10）：两个深度相机官方包
#   stereo_camera_node     —— CV::StereoCamera，单进程 3 个 node_handle 发
#                             depth(米制) / pointcloud / image_stereo 三路
#   realsense_camera_node  —— CV::RealSenseCamera（PIMPL 零 SDK 泄漏，D13），
#                             同构三路，红外两路不发布（D16）
#
# R10 红线：上方主门禁（:34-44）是「缺依赖整体 return()」，绝不可把 mylib_CV /
# OpenCV 加进去 —— 那会把依赖面小得多的 rocore/sim/ext 一并连累。故本段单独开
# 一道小门禁：mylib_CV 或 OpenCV 缺失时只跳过这两个包并告警，主门禁三产物照常。
# ==============================================================================
find_package(OpenCV QUIET)
find_package(realsense2 CONFIG QUIET)

if(NOT (TARGET mylib_CV AND TARGET mylib_message_node AND TARGET mylib_parser AND
        TARGET mylib_file AND TARGET mylib_runtime AND TARGET mylib_engine AND
        OpenCV_FOUND))
    message(WARNING
        "mylib_CV / OpenCV / message·parser·file·runtime·engine 任一未齐备，"
        "跳过 stereo_camera_node 与 realsense_camera_node 两个官方包"
        "（3 期 T3 小门禁 R10，不影响 robot_control / sim_robot_node / ext_node_demo）。")
else()
    add_executable(stereo_camera_node stereo_camera_node.cpp)
    add_executable(realsense_camera_node realsense_camera_node.cpp)

    foreach(_cam_target stereo_camera_node realsense_camera_node)
        target_include_directories(${_cam_target} PRIVATE
            ${CMAKE_SOURCE_DIR}/include
            ${CMAKE_CURRENT_SOURCE_DIR}/src
        )

        # 链接面（方案 §6 T3）：组播节点 + 配置 JSON + exe 路径 + 线程池/定时器
        # + 网络（network::init）+ mylib_CV（相机类，D13）+ mylib_engine
        # （depth_backproject.h 内参反投影，纯头实现）+ glm（反投影数学底座）
        target_link_libraries(${_cam_target} PRIVATE
            mylib_message
            mylib_message_node
            mylib_parser
            mylib_file
            mylib_runtime
            mylib_network
            mylib_CV
            mylib_engine
            glm::glm
        )

        # 输出目录（方案 D1，与 sim/ext 同构）：package/<包名>/
        set_target_properties(${_cam_target} PROPERTIES
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/Robot Control/package/${_cam_target}"
            RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}/bin/Debug/Robot Control/package/${_cam_target}"
            RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}/bin/Release/Robot Control/package/${_cam_target}"
        )

        # MSVC 运行时 DLL 构建后自动复制（同 sim/ext）
        if(MSVC)
            add_custom_command(TARGET ${_cam_target} POST_BUILD
                COMMAND ${CMAKE_COMMAND}
                    -DOUTPUT_DIR=$<TARGET_FILE_DIR:${_cam_target}>
                    -DMSVC_TOOLS_DIR=${CMAKE_CXX_COMPILER}
                    -P "${CMAKE_CURRENT_SOURCE_DIR}/copy_msvc_runtime.cmake"
                COMMENT "Copying MSVC runtime DLLs..."
            )
        endif()

        # config/ 随构建复制到 exe 旁（节点运行期读组播地址与话题名）
        add_custom_command(TARGET ${_cam_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${CMAKE_CURRENT_SOURCE_DIR}/config"
                "$<TARGET_FILE_DIR:${_cam_target}>/config"
            COMMENT "复制 Robot Control config 到输出目录"
        )

        # 包清单（方案 D2）：request.json 源端仅入库这一份，随 target 落到包目录
        add_custom_command(TARGET ${_cam_target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/package/${_cam_target}/request.json"
                "$<TARGET_FILE_DIR:${_cam_target}>/request.json"
            COMMENT "复制 ${_cam_target} request.json 到包目录"
        )
    endforeach()

    # R9：realsense2 运行时 DLL 部署。vcpkg 布局下 realsense2_DIR =
    # <triplet>/share/realsense2，DLL 分别在 <triplet>/bin/realsense2.dll（Release）
    # 与 <triplet>/debug/bin/realsense2d.dll（Debug）。
    #
    # 3 期 T4 收尾修复（O1/O2，依据 logs/run3_t4_48 与 run3_t4_62）：
    #   ① 复制面收窄到 realsense_camera_node —— stereo_camera_node.exe 的导入表对
    #      realsense2 引用数为 0（它只用 CV::StereoCamera/OpenCV），此前对两个包都
    #      复制两变体是 12-03 遗留的惰性文件，包内还留着不可加载的 DLL；
    #   ② 变体与其 lz4 依赖成对复制 —— realsense2.dll 静态依赖 lz4，包内缺 lz4.dll
    #      时 LoadLibrary 直接报 err=126（Release 变体此前的实测现象）。
    # 四个文件各自按存在性复制，缺失只跳过不判构建失败；实跑验证口径见 README §5.4
    # 与 logs/run3_t4_48_t3_dll_r9_o1_o2.log（修复前矩阵）。
    if(realsense2_DIR)
        get_filename_component(_RS_TRIPLET_ROOT "${realsense2_DIR}/../.." ABSOLUTE)
        foreach(_rs_dll
                "${_RS_TRIPLET_ROOT}/bin/realsense2.dll"
                "${_RS_TRIPLET_ROOT}/bin/lz4.dll"
                "${_RS_TRIPLET_ROOT}/debug/bin/realsense2d.dll"
                "${_RS_TRIPLET_ROOT}/debug/bin/lz4d.dll")
            if(EXISTS "${_rs_dll}")
                add_custom_command(TARGET realsense_camera_node POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        "${_rs_dll}"
                        "$<TARGET_FILE_DIR:realsense_camera_node>"
                    COMMENT "复制 realsense 运行时 DLL 到包目录: ${_rs_dll}"
                )
            endif()
        endforeach()
    endif()
endif()
