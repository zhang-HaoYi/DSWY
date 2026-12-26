/**
 * @file test_robot_package_deps.cpp
 * @brief yolov8pose 依赖判定与 Python 入口取证测试（2026-12-25 T2）
 *
 * 钉住六项口径：
 * 1. requirements 解析把发行名映射到真实导入模块（opencv-python→cv2、pillow→PIL、
 *    pyyaml→yaml）并保留版本约束，忽略 --find-links/--extra-index-url 选项行；
 * 2. uv pip list 解析拒绝噪音行（Resolved/Using/warning 等），不把任意字母开头
 *    文本误判为已安装包；
 * 3. run_capture_detailed 同时捕获 stdout、stderr 与退出码，且重复运行不丢 stderr；
 * 4. probe_key_modules 实测导入缺模块/版本不符时输出可读 FAIL 与 Traceback，
 *    CRLF requirements 不产生 SyntaxError 且保留版本约束；
 * 5. yolov8-pose/node_main.py 顶层导入失败时把完整 Traceback 写到 stdout 与 stderr
 *    并以非零退出，不再零日志崩溃；
 * 6. py_literal 对 \r/\n/\t 等控制字符做 Python 字面量转义。
 *
 * 运行依赖本机 python（3.8+；stdlib 即可，不需要 torch/ultralytics）；
 * python 不可用时相关用例按 STANDARDS §4.8 直接跳过，不判失败。
 */

#include <debug/test.hpp>

#include <filesystem>
#include <string>
#include <vector>

#include "communication/python/process_capture.hpp"
#include "communication/python/uv.hpp"
#include "package_manager.h"

namespace {

std::string FindPython() {
    const auto cap = python::detail::run_capture_detailed("python", {"--version"}, 10000);
    return cap.exit_code == 0 ? std::string("python") : std::string();
}

} // namespace

DEBUG_TEST(robot_package_deps, parse_requirements_modules_maps_import_names) {
    const std::string requirements =
        "# cu128 轮子镜像\n"
        "--find-links https://mirrors.aliyun.com/pytorch-wheels/cu128/\n"
        "--extra-index-url https://pypi.tuna.tsinghua.edu.cn/simple\n"
        "torch==2.9.1+cu128\n"
        "torchvision==0.24.1+cu128\n"
        "ultralytics==8.4.99\n"
        "opencv-python==5.0.0.93\n"
        "pyyaml==6.0.3\n"
        "numpy==2.5.4\n"
        "pillow==13.0.0\n";

    const auto reqs = robot_control::parse_requirements_modules(requirements);
    DEBUG_EXPECT_EQ(reqs.size(), static_cast<size_t>(7));

    auto find_req = [&reqs](const std::string& dist) -> robot_control::ImportRequirement {
        for (const auto& r : reqs) {
            if (r.dist_name == dist) return r;
        }
        return robot_control::ImportRequirement{};
    };
    DEBUG_EXPECT_STREQ(find_req("torch").import_name.c_str(), "torch");
    DEBUG_EXPECT_STREQ(find_req("torch").version_spec.c_str(), "==2.9.1+cu128");
    DEBUG_EXPECT_STREQ(find_req("opencv-python").import_name.c_str(), "cv2");
    DEBUG_EXPECT_STREQ(find_req("opencv-python").version_spec.c_str(), "==5.0.0.93");
    DEBUG_EXPECT_STREQ(find_req("pyyaml").import_name.c_str(), "yaml");
    DEBUG_EXPECT_STREQ(find_req("pillow").import_name.c_str(), "PIL");
    DEBUG_EXPECT_STREQ(find_req("numpy").version_spec.c_str(), "==2.5.4");
    DEBUG_EXPECT_STREQ(find_req("ultralytics").version_spec.c_str(), "==8.4.99");

    const auto names = robot_control::parse_requirements(requirements);
    DEBUG_EXPECT_EQ(names.size(), static_cast<size_t>(7));
    DEBUG_EXPECT_TRUE(robot_control::requirements_satisfied(
        {"torch", "cv2", "numpy"}, {"torch", "cv2", "numpy", "pillow"}));
}

DEBUG_TEST(robot_package_deps, parse_installed_packages_rejects_noise) {
    const std::string pip_list =
        "Package           Version\n"
        "----------------- -------\n"
        "numpy             2.5.4\n"
        "torch             2.9.1+cu128\n"
        "opencv-python     5.0.0.93\n"
        "Resolved 42 packages in 3s\n"
        "Using CPython 3.12.7\n"
        "warning: Failed to read metadata\n"
        "error: broken package\n"
        "UV_EXIT=0\n";
    const auto installed = robot_control::parse_installed_packages(pip_list);
    DEBUG_EXPECT_EQ(installed.size(), static_cast<size_t>(3));
    DEBUG_EXPECT_TRUE(installed.count("numpy") == 1);
    DEBUG_EXPECT_TRUE(installed.count("torch") == 1);
    DEBUG_EXPECT_TRUE(installed.count("opencv-python") == 1);
    DEBUG_EXPECT_TRUE(installed.count("resolved") == 0);
    DEBUG_EXPECT_TRUE(installed.count("using") == 0);
    DEBUG_EXPECT_TRUE(installed.count("42") == 0);
    DEBUG_EXPECT_TRUE(installed.count("warning") == 0);
    DEBUG_EXPECT_TRUE(installed.count("uv-exit=0") == 0);
}

DEBUG_TEST(robot_package_deps, run_capture_detailed_captures_stderr_and_exit_code) {
    const std::string py = FindPython();
    if (py.empty()) return;
    const auto cap = python::detail::run_capture_detailed(
        py, {"-c", "import sys; print('DEP_OUT'); print('DEP_ERR', file=sys.stderr); sys.exit(7)"},
        15000);
    DEBUG_EXPECT_EQ(cap.exit_code, 7L);
    DEBUG_EXPECT_TRUE(cap.stdout_text.find("DEP_OUT") != std::string::npos);
    DEBUG_EXPECT_TRUE(cap.stderr_text.find("DEP_ERR") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, probe_key_modules_detects_missing_module) {
    const std::string py = FindPython();
    if (py.empty()) return;

    std::vector<robot_control::ImportRequirement> reqs;
    reqs.push_back(robot_control::ImportRequirement{
        "json", "json", ""});
    reqs.push_back(robot_control::ImportRequirement{
        "nonexistent-dep-xyz", "nonexistent_module_xyz", "==1.0.0"});

    const auto res = robot_control::probe_key_modules(py, reqs, 20000);
    DEBUG_EXPECT_FALSE(res.ok);
    DEBUG_EXPECT_EQ(res.exit_code, 2L);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("RESULT FAIL") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.missing_summary().find("nonexistent_module_xyz") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.stderr_text.find("Traceback") != std::string::npos ||
                      res.stderr_text.find("ModuleNotFoundError") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, probe_key_modules_passes_fast_path) {
    const std::string py = FindPython();
    if (py.empty()) return;

    const std::vector<robot_control::ImportRequirement> reqs = {
        robot_control::ImportRequirement{"json", "json", ""},
        robot_control::ImportRequirement{"sys", "sys", ""},
    };
    const auto res = robot_control::probe_key_modules(py, reqs, 20000);
    DEBUG_EXPECT_TRUE(res.ok);
    DEBUG_EXPECT_EQ(res.exit_code, 0L);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("RESULT OK") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, probe_key_modules_rejects_version_mismatch) {
    const std::string py = FindPython();
    if (py.empty()) return;

    // 先确认 pip 的元数据版本可读，再以故意错误的版本约束钉住「版本不符即 FAIL」
    const auto baseline = robot_control::probe_key_modules(
        py, {robot_control::ImportRequirement{"pip", "pip", ""}}, 20000);
    if (!baseline.ok) return;

    const auto res = robot_control::probe_key_modules(
        py, {robot_control::ImportRequirement{"pip", "pip", "==0.0.1"}}, 20000);
    DEBUG_EXPECT_FALSE(res.ok);
    DEBUG_EXPECT_TRUE(res.missing_summary().find("version_mismatch") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, uv_run_reports_real_exit_code_and_stderr) {
    const std::string py = FindPython();
    const std::filesystem::path uv_exe =
        std::filesystem::path(ROBOT_CONTROL_SOURCE_DIR) / "res" / "bin" / "UV" / "uv.exe";
    if (py.empty() || !std::filesystem::is_regular_file(uv_exe)) return;
    DEBUG_EXPECT_TRUE(python::set_uv_path(uv_exe).ok());
    // 指向不存在的 requirements 文件：uv 必失败且把原因写到 stderr，退出码非 0
    const std::string missing_req =
        std::string(ROBOT_CONTROL_SOURCE_DIR) + "/tests/communication/__no_such_req_t2__.txt";
    const auto res = python::uv_run("pip install --python '" + py + "' -r '" + missing_req + "'");
    DEBUG_EXPECT_NE(res.exit_code, 0L);
    DEBUG_EXPECT_FALSE(res.stderr_text.empty());
    DEBUG_EXPECT_TRUE(res.stderr_text.find("error") != std::string::npos ||
                      res.stderr_text.find("No such file") != std::string::npos ||
                      res.stderr_text.find("not found") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, node_main_import_guard_prints_traceback) {
    const std::string py = FindPython();
    if (py.empty()) return;

    const std::string node_main =
        std::string(ROBOT_CONTROL_SOURCE_DIR) +
        "/examples/Robot Control Python Node/yolov8-pose/node_main.py";
    // 用 runpy 模拟 cv2 缺失（无需真卸载依赖），验证顶层导入引导异常捕获：
    // Traceback 同时落 stdout 与 stderr，并以 exit=1 结束而非零日志崩溃。
    const std::string wrapper =
        "import sys, runpy\n"
        "class _Block:\n"
        "    def find_spec(self, fullname, path=None, target=None):\n"
        "        if fullname == 'cv2':\n"
        "            raise ModuleNotFoundError(\"No module named 'cv2' (simulated)\", name='cv2')\n"
        "        return None\n"
        "sys.meta_path.insert(0, _Block())\n"
        "runpy.run_path(" + robot_control::py_literal(node_main) + ", run_name='__main__')\n";
    // -X utf8 与 rocore 给 python 子进程设的 PYTHONUTF8=1 同口径，
    // 保证中文提示以 UTF-8 落 stdout/stderr
    const auto cap = python::detail::run_capture_detailed(py, {"-X", "utf8", "-c", wrapper}, 30000);
    DEBUG_EXPECT_EQ(cap.exit_code, 1L);
    DEBUG_EXPECT_TRUE(cap.stdout_text.find("启动依赖导入失败") != std::string::npos);
    DEBUG_EXPECT_TRUE(cap.stdout_text.find("Traceback") != std::string::npos);
    DEBUG_EXPECT_TRUE(cap.stdout_text.find("cv2") != std::string::npos);
    DEBUG_EXPECT_TRUE(cap.stderr_text.find("启动依赖导入失败") != std::string::npos);
    DEBUG_EXPECT_TRUE(cap.stderr_text.find("Traceback") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, run_capture_detailed_stderr_not_lost_under_repeat) {
    const std::string py = FindPython();
    if (py.empty()) return;

    // 进程退出前集中写大块 stderr 并以非零码退出：等待读线程 flush 完成后再 drain，
    // 任一次丢 stderr 或丢退出码即视为捕获时序竞态回归。
    for (int i = 0; i < 25; ++i) {
        const std::string tag = "STDERR_TIMING_" + std::to_string(i);
        const std::string code =
            "import sys; sys.stderr.write('" + tag + "' + 'x' * 100 + 'TAIL_" +
            std::to_string(i) + "'); sys.stderr.flush(); sys.exit(9)";
        const auto cap = python::detail::run_capture_detailed(py, {"-c", code}, 15000);
        DEBUG_EXPECT_EQ(cap.exit_code, 9L);
        DEBUG_EXPECT_TRUE(cap.stderr_text.find(tag) != std::string::npos);
        DEBUG_EXPECT_TRUE(cap.stderr_text.find("TAIL_" + std::to_string(i)) != std::string::npos);
    }
}

DEBUG_TEST(robot_package_deps, parse_requirements_modules_handles_crlf) {
    const std::string crlf =
        "# CRLF 注释\r\n"
        "--find-links https://example.invalid/wheels/\r\n"
        "torch==2.9.1+cu128\r\n"
        "opencv-python==5.0.0.93\r\n"
        "pyyaml>=6.0\r\n"
        "requests>=2.31 ; python_version >= '3.8'\r\n";

    const auto reqs = robot_control::parse_requirements_modules(crlf);
    DEBUG_EXPECT_EQ(reqs.size(), static_cast<size_t>(4));
    auto find_req = [&reqs](const std::string& dist) -> robot_control::ImportRequirement {
        for (const auto& r : reqs) {
            if (r.dist_name == dist) return r;
        }
        return robot_control::ImportRequirement{};
    };
    DEBUG_EXPECT_STREQ(find_req("torch").version_spec.c_str(), "==2.9.1+cu128");
    DEBUG_EXPECT_STREQ(find_req("opencv-python").import_name.c_str(), "cv2");
    DEBUG_EXPECT_STREQ(find_req("opencv-python").version_spec.c_str(), "==5.0.0.93");
    DEBUG_EXPECT_STREQ(find_req("pyyaml").import_name.c_str(), "yaml");
    DEBUG_EXPECT_STREQ(find_req("pyyaml").version_spec.c_str(), ">=6.0");
    DEBUG_EXPECT_STREQ(find_req("requests").version_spec.c_str(), ">=2.31");
    for (const auto& r : reqs) {
        DEBUG_EXPECT_TRUE(r.version_spec.find('\r') == std::string::npos);
        DEBUG_EXPECT_TRUE(r.version_spec.find('\n') == std::string::npos);
    }
}

DEBUG_TEST(robot_package_deps, py_literal_escapes_control_chars) {
    const std::string raw = "a\r\nb\t\"\\";
    const std::string lit = robot_control::py_literal(raw);
    DEBUG_EXPECT_TRUE(lit.find('\r') == std::string::npos);
    DEBUG_EXPECT_TRUE(lit.find('\n') == std::string::npos);

    const std::string py = FindPython();
    if (py.empty()) return;
    const auto cap = python::detail::run_capture_detailed(
        py, {"-X", "utf8", "-c",
             "import sys; sys.stdout.buffer.write((" + lit + ").encode('utf-8'))"},
        15000);
    DEBUG_EXPECT_EQ(cap.exit_code, 0L);
    DEBUG_EXPECT_STREQ(cap.stdout_text.c_str(), raw.c_str());
}

DEBUG_TEST(robot_package_deps, crlf_requirements_probe_preserves_version_spec_and_reports_missing) {
    const std::string py = FindPython();
    if (py.empty()) return;
    const auto baseline = robot_control::probe_key_modules(
        py, {robot_control::ImportRequirement{"pip", "pip", ""}}, 20000);
    if (!baseline.ok) return;

    const std::string crlf_reqs =
        "# CRLF 依赖\r\n"
        "--extra-index-url https://example.invalid/simple\r\n"
        "pip>=1\r\n"
        "nonexistent-dep-crlf-t2==1.0.0\r\n";
    const auto parsed = robot_control::parse_requirements_modules(crlf_reqs);
    DEBUG_EXPECT_EQ(parsed.size(), static_cast<size_t>(2));

    const auto res = robot_control::probe_key_modules(py, parsed, 20000);
    DEBUG_EXPECT_FALSE(res.ok);
    DEBUG_EXPECT_EQ(res.exit_code, 2L);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("SyntaxError") == std::string::npos);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("[dep-probe] OK dist=pip") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.missing_summary().find("nonexistent-dep-crlf-t2") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.missing_summary().find("nonexistent_dep_crlf_t2") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.stderr_text.find("ModuleNotFoundError") != std::string::npos);
}

DEBUG_TEST(robot_package_deps, crlf_requirements_probe_fast_path) {
    const std::string py = FindPython();
    if (py.empty()) return;
    const auto baseline = robot_control::probe_key_modules(
        py, {robot_control::ImportRequirement{"pip", "pip", ""}}, 20000);
    if (!baseline.ok) return;

    const auto parsed = robot_control::parse_requirements_modules("pip>=1\r\n");
    DEBUG_EXPECT_EQ(parsed.size(), static_cast<size_t>(1));
    const auto res = robot_control::probe_key_modules(py, parsed, 20000);
    DEBUG_EXPECT_TRUE(res.ok);
    DEBUG_EXPECT_EQ(res.exit_code, 0L);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("[dep-probe] RESULT OK") != std::string::npos);
    DEBUG_EXPECT_TRUE(res.stdout_text.find("SyntaxError") == std::string::npos);
}

int main(int argc, char** argv) {
    auto config = debug::test::init(&argc, argv);
    return debug::test::run_all_tests(config);
}
