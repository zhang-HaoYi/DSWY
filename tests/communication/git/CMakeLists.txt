# ==============================================================================
# git 通讯模块测试（库级：argv 构造 / 路径解析 / mock 执行层 / 本机 git fixture）
# 源文件固定为 test_git.cpp，链接 mylib_communication_git 与 mylib_debug_test，
# 输出至 build/tests/<构建类型>/communication/git/（STANDARDS §4.5 新约定）
# ==============================================================================

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests/$<CONFIG>/communication/git")

mylib_add_simple_test(test_git communication_git debug_test)
