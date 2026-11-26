# examples/网关/CMakeLists.txt
# 网关项目聚合目录：门禁 + 收录网关主程序（examples/网关/插件 为插件开发目录，不参与构建）
#
# 构建：cmake --build build --target gateway --config Release
# 运行：build/bin/<配置>/网关/网关主程序/网关主程序.exe
#       （三级落位；POST_BUILD 把 res/web 复制为同级 web/、examples/网关/插件 复制为同级 插件/）
# 注意：构建前须杀净网关进程，否则链接期 LNK1104（exe 被占用）。

# ── 门禁：examples/ 整体由根 CMakeLists 按 MYLIB_BUILD_EXAMPLES 收录；
#    此处再判一次，保证单独进入本目录时不越权构建（MYLIB_BUILD_EXAMPLES 默认值不动）。
if(NOT MYLIB_BUILD_EXAMPLES)
    return()
endif()

add_subdirectory(网关主程序)
