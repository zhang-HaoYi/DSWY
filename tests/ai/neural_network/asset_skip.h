#pragma once

/// @file asset_skip.h
/// @brief 测试「真实模型资产缺失」的统一跳过 / 严格失败语义（T0b）
///
/// 背景：`test_onnx_standard_export` / `test_ultralytics_recognizer` 过去在资产缺失时
/// 打印 `[SKIP]` 后 `return 0`，CTest 因此把**一个断言都没跑**的测试记成 Passed，与
/// `test_yolov8_config` 同类情形 FAILED 的口径互相矛盾。
///
/// 统一后的语义（三个测试共用本头文件）：
/// - **缺失且未置位 `MYLIB_REQUIRE_ASSETS`**：`main` 返回 `k_skip_return_code`（77）。
///   `tests/ai/neural_network/CMakeLists.txt` 对这三个目标设了
///   `set_tests_properties(... SKIP_RETURN_CODE 77)`，CTest 据此记 **Skipped**
///   （既不是 Passed，也不是 Failed）。
/// - **缺失且 `MYLIB_REQUIRE_ASSETS` 已置位**（任意非空值）：`main` 返回
///   `k_strict_fail_return_code`（1，非 0 且非 77），并打印与 77 明显不同的
///   `[REQUIRE-ASSETS]` 原因行 ⇒ CTest 记 **Failed**。
/// - **资产齐全**：返回 0，测试照常跑完全部断言（用例/断言数不减）。
///
/// 注意：跳过码只在**没有任何真实断言失败**时才生效（调用方先看 `run_all_tests()` 的
/// 返回值），避免把真失败伪装成 Skipped。

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace test_assets {

/// 资产缺失时 main 的退出码（与 CMake 的 SKIP_RETURN_CODE 77 一一对应）
inline constexpr int k_skip_return_code = 77;
/// 严格模式下资产缺失的退出码：非 0、非 77 ⇒ CTest 记 Failed
inline constexpr int k_strict_fail_return_code = 1;

/// `MYLIB_REQUIRE_ASSETS` 是否置位（任意非空值即视为严格模式）
inline bool strict_mode() {
    const char* v = std::getenv("MYLIB_REQUIRE_ASSETS");
    return v != nullptr && v[0] != '\0';
}

/// UTF-8 字符串 → fs::path（宽字符）
/// 仓内工作区路径含中文（`E:/文档/...`），MSVC 窄字符文件 API 按 ANSI 代码页解释路径，
/// 直接用 std::string 调 exists 会"文件不存在"（见 test_ultralytics_recognizer.cpp 注释）。
inline std::filesystem::path fs_path_utf8(const std::string& p) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(p.data()), p.size()));
}

/// 单路径存在性（走宽字符路径）
inline bool exists(const std::string& p) {
    std::error_code ec;
    return std::filesystem::exists(fs_path_utf8(p), ec);
}

/// 探测一组资产，返回**缺失项**（顺序与入参一致）。
/// @param verbose true 时逐条打印 `[SKIP] 真实模型不存在：<路径>（…）`
inline std::vector<std::string> missing_assets(const std::vector<std::string>& paths,
                                               bool verbose = true) {
    std::vector<std::string> missing;
    for (const auto& p : paths) {
        if (exists(p)) continue;
        missing.push_back(p);
        if (verbose) {
            std::cout << "[SKIP] 真实模型不存在：" << p
                      << "（该文件未入库，需要时从备份/训练产物放入）" << std::endl;
        }
    }
    return missing;
}

/// 资产缺失时的统一进程退出码（0 = 齐全，77 = 跳过，1 = 严格模式失败）。
/// 必须传 `missing_assets(..., /*verbose=*/false)` 的结果，以免原因行重复。
inline int missing_assets_exit_code(const std::vector<std::string>& missing) {
    if (missing.empty()) return 0;
    if (strict_mode()) {
        std::cout << "[REQUIRE-ASSETS] 资产缺失：" << missing.front()
                  << "，MYLIB_REQUIRE_ASSETS 已置位，按失败处理" << std::endl;
        return k_strict_fail_return_code;
    }
    std::cout << "[SKIP] 本用例的断言未执行（真实模型资产缺失，不是通过、也不是失败）"
              << std::endl;
    return k_skip_return_code;
}

} // namespace test_assets
