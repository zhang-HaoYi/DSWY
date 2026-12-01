// ==============================================================================
// examples/Robot Control/src/package_manager.h
// 包管理（方案 2026-11-29 robot-control-package-launcher）
//   T1：定位 + 解析校验 + 枚举（--list）
//   T2：--run 启动器（链式展开 + 逐包启动 + 子进程生命周期）
//
// 2 期 T3（方案 2026-11-30 phase2，D1/D2）：每包 CREATE_NEW_CONSOLE 独立
//   可见控制台窗口（不落日志文件，子进程 stdout 归其自己的控制台）；启动判定
//   升级为「CreateProcess 成功 + ResumeThread 成功 + ready_ms 存活探测」
//   （默认 1500ms，--ready-ms 覆盖，0 = 跳过探测），探测失败即终止已启动链、
//   非零退出、不进 GUI。
//
// 2 期 T4（方案 2026-11-30 phase2，D3）：launcher 暴露根包解析结果
//   root_package_info（根包名 + models 列表 + 包目录）——start() 全部成功后
//   填写（链式展开 order 的末位即根包），main.cpp 取 models[0] 相对包目录
//   解析主界面模型路径，未声明回退 exe 旁 assets/robot.stl。
//
// 口径（方案 §4 D1/D2）：
//   · 包根 = exe 旁 package/（file::get_executable_path().parent_path()/"package"）
//   · 单包 = package/<包名>/request.json（构建时 POST_BUILD 复制到输出）
//   · request schema（D2）：
//       name        可选 string，缺省 = 文件夹名
//       type        必填 string，仅 "exe" | "python"
//       entry       必填非空 string（相对包目录）
//       python      type=python 必填非空 string（如 "3.12"）
//       requirements type=python 必填非空 string（相对包目录的依赖文件）
//       models      可选 string[]（相对包目录，缺失仅告警 —— T2 消费）
//       packages    可选 string[]（链式包名 —— T2 消费）
//   · 有效性判定 = JSON 可解析 + is_object + type 合法 + entry 非空字符串
//     +（type=python 时 python、requirements 也是非空字符串）；任何失败 = 非有效包
//   · 枚举 = 包根一级子目录中「有效」者，按包名字典序稳定输出；
//     .venv（T2 创建）等无 request.json 的目录自然被排除
//
// 全部失败路径回退为 false/空表，不抛异常（与 src/app_config.h load_config 同口径）。
// header-only，与既有 src/*.h 风格一致。
// ==============================================================================
#pragma once

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cwctype>
#include <filesystem>
#include <functional>
#include <set>
#include <string>
#include <vector>

#include "communication/shell.hpp"      // comm::shell_w（T2 venv 解释器版本探测，同库口径）
#include "file/file.hpp"                // file::read_text
#include "file/path.hpp"                // file::get_executable_path
#include "parser/json/json_value.h"     // parser::json::json_value

#include "ros_log.h"                    // log_info（[run] 行与既有日志同风格）

#if defined(_WIN32)
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
    #define NOMINMAX
  #endif
  #include <windows.h>                                 // CreateProcessW / Job Object
  #include "communication/python/uv.hpp"               // python::uv（D9 只调不改）
  #include "communication/python/venv.hpp"             // python::venv_check/venv_create
#endif

namespace robot_control {

namespace fs = std::filesystem;

/// 单个包的 request 声明（D2 schema 解析结果）
struct package_request {
    std::string name;                       ///< 包名（缺省 = 文件夹名）
    std::string type;                       ///< "exe" | "python"
    std::string entry;                      ///< 入口（相对包目录）
    std::string python;                     ///< type=python 的解释器版本，如 "3.12"
    std::string requirements;               ///< type=python 的依赖文件（相对包目录）
    std::vector<std::string> models;        ///< 模型文件（相对包目录，可选）
    std::vector<std::string> packages;      ///< 链式依赖包名（可选，T2 消费）
    fs::path dir;                           ///< 包目录（定位到的绝对路径）
};

/// 包根 = exe 旁 package/（D1：rocore 留 bin/<cfg>/Robot Control/ 根）
inline fs::path package_root_dir() {
    return file::get_executable_path().parent_path() / "package";
}

/// C++20 path::u8string() → std::u8string，窄化到 std::string（与 app_config 同口径）
inline std::string u8_to_narrow(const std::u8string& u8) {
    return std::string(u8.begin(), u8.end());
}

/// 解析 + 结构校验单个包目录的 request.json；失败返回 false（不抛异常）
inline bool load_package(const fs::path& pkg_dir, package_request& out) {
    const fs::path req_path = pkg_dir / "request.json";

    // ① request.json 必须是普通文件
    std::error_code ec;
    if (!fs::is_regular_file(req_path, ec)) return false;

    // ② 读取失败 → 无效
    auto text = file::read_text(req_path);
    if (!text) return false;

    // ③ JSON 可解析（parse 抛异常 → 捕获 = 坏 JSON 无效）+ 根是对象
    parser::json::json_value root;
    try {
        root = parser::json::json_value::parse(text.value());
    } catch (...) {
        return false;
    }
    if (!root.is_object()) return false;
    const parser::json::json_value& r = root;   // const 重载：缺键返回静态 null

    // ④ type 必填且 ∈ {exe, python}
    const auto& type_v = r["type"];
    if (!type_v.is_string()) return false;
    const std::string type = type_v.as_string();
    if (type != "exe" && type != "python") return false;

    // ⑤ entry 必填非空字符串
    const auto& entry_v = r["entry"];
    if (!entry_v.is_string() || entry_v.as_string().empty()) return false;

    // ⑥ type=python 另需 python、requirements 非空字符串
    std::string python;
    std::string requirements;
    if (type == "python") {
        const auto& py_v = r["python"];
        if (!py_v.is_string() || py_v.as_string().empty()) return false;
        python = py_v.as_string();
        const auto& req_v = r["requirements"];
        if (!req_v.is_string() || req_v.as_string().empty()) return false;
        requirements = req_v.as_string();
    }

    // ⑦ name 缺省取文件夹名
    std::string name;
    const auto& name_v = r["name"];
    if (name_v.is_string() && !name_v.as_string().empty()) {
        name = name_v.as_string();
    } else {
        name = u8_to_narrow(pkg_dir.filename().u8string());
    }
    if (name.empty()) return false;

    // ⑧ 可选数组字段：类型错/含非字符串项则跳过该项（不因此判无效）
    auto read_str_array = [&r](const char* key, std::vector<std::string>& dst) {
        const auto& v = r[key];
        if (!v.is_array()) return;
        for (const auto& item : v.as_array()) {
            if (item.is_string() && !item.as_string().empty()) {
                dst.push_back(item.as_string());
            }
        }
    };
    std::vector<std::string> models;
    std::vector<std::string> packages;
    read_str_array("models", models);
    read_str_array("packages", packages);

    out.name = std::move(name);
    out.type = type;
    out.entry = entry_v.as_string();
    out.python = std::move(python);
    out.requirements = std::move(requirements);
    out.models = std::move(models);
    out.packages = std::move(packages);
    out.dir = pkg_dir;
    return true;
}

/// 枚举包根一级子目录中的有效包名（字典序升序，稳定；package/ 不存在 → 空表）
inline std::vector<std::string> list_package_names(const fs::path& root) {
    std::vector<std::string> names;

    std::error_code ec;
    if (!fs::is_directory(root, ec)) return names;   // 不存在/不可用 → 空（不报错）

    fs::directory_iterator it(root, ec);
    if (ec) return names;
    const fs::directory_iterator end;
    while (it != end) {
        std::error_code entry_ec;
        const bool is_dir = it->is_directory(entry_ec);
        if (!entry_ec && is_dir) {
            package_request req;
            if (load_package(it->path(), req)) {
                names.push_back(std::move(req.name));
            }
        }
        it.increment(ec);
        if (ec) break;
    }

    std::sort(names.begin(), names.end());   // 字典序（UTF-8 字节序）稳定输出
    return names;
}

/// 默认包根（exe 旁 package/）的重载，main.cpp --list 直接用
inline std::vector<std::string> list_package_names() {
    return list_package_names(package_root_dir());
}

// ==============================================================================
// T2：--run 启动器（方案 §4 D3/D4/D5/D6/D8/D9）
//
// 调用序（main.cpp --run → package_launcher::start）：
//   ① 包名校验（D8）：非空、无 '/' '\' 路径分隔符、不含 ".." → 否则报错中止
//   ② 定位 + D2 校验 + packages[] 链式展开（D4）：声明序 DFS、**子先父后**、
//      in_stack 访问集检环（发现环 → 报错中止）；done 集保证同包只启动一次
//   ③ models 存在性校验（D8）：缺失**仅告警**，不中止
//   ④ 逐包启动（D6）：
//      · exe    ：CreateProcessW 直启 entry（相对包目录解析出的绝对路径），
//                 cwd=包目录，**不接管管道/输出**（stdout 继承，规避管道写满挂死）
//      · python ：venv = exe 旁 package/.venv/python-<request.python>（D3，同版本
//                 包间共享）——**先探测后创建**（2 期 T2，见下「env 四段探测」）；
//                 四段全 PASS → 复用不重建；目录在但任一 FAIL → 判损坏/不匹配
//                 → 清空重建（删前打印绝对路径并校验位于 package/.venv/ 之下）；
//                 目录不存在 → 创建（库 python::venv_create 优先，失败按风险预案
//                 改调库 python::uv 单引号形态、仍用库 venv_check 判定，不改库），
//                 创建后再跑一遍探测确认；随后按 request.requirements 每次幂等装
//                 依赖（uv pip install -r，空/仅注释 → no-op 成功）；最后用该 venv
//                 的 python.exe 启 entry（-u 不缓冲），cwd=包目录
//
// env 四段探测（2 期 T2 核心诉求「启动前先检测环境是否可用，而不是直接创建」；
// 方案 §4 D6/D8、§2 基线第一行。全部只读、零库改动，逐段打 [run] 日志）：
//   ① uv 可调用          —— 既有 uv_available()（PATH 自动发现 + `uv --version`）
//   ② venv python 可执行 —— 既有 python::venv_check()（跑 -c print('this is python')）
//   ③ 版本匹配           —— `<venv>/Scripts/python.exe -c` 打印 major.minor，
//                           与 request.python 比对（venv_check 只验「能跑」，不验版本）
//   ④ uv 侧 pip 可用     —— `uv pip list --python '<venv python>'` 退出码 0
//                           即算可用；**不查 venv 自带 pip**（用户裁定 D6）
// 顺序硬约束：四段探测全部发生在任何创建/删除动作之前。
//   ⑤ 任一步失败（entry 文件不存在 / uv 创建失败 / 依赖安装失败 /
//      CreateProcessW 失败 …）→ 终止已启动子进程 + 返回 false → main 非零退出不建窗
//   ⑥ 全部成功 → main 继续既有 GUI 流程（config/network/建窗/主循环不变）
//
// 生命周期（D5）：子进程句柄全登记；优先 Job Object
// （JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE）收管 —— 正常退出与失败退出都由
// shutdown()/析构 关闭 job 句柄收割；job 创建或 AssignProcessToJobObject 失败时
// 回退为退出路径显式 TerminateProcess 兜底（每子进程行日志标注 [job]/[no-job]）。
// uv 建 venv 的瞬时进程不收管（自行退出），只管 --run 拉起的常驻子进程。
//
// 全部为示例侧代码（C1 白名单）；不改库（C2），python 侧只调用
// include/communication/python/ 既有 API（D9：链接面只动本示例 CMakeLists）。
// ==============================================================================

/// D8：包名参数校验 —— 非空、无路径分隔符、不含 ".."（仅允许简单文件夹名）
inline bool is_valid_pkg_name(const std::string& name) {
    if (name.empty()) return false;
    if (name == "." || name == "..") return false;
    if (name.find('/') != std::string::npos) return false;
    if (name.find('\\') != std::string::npos) return false;
    if (name.find("..") != std::string::npos) return false;
    return true;
}

/// D4：链式展开 —— packages[] 声明序 DFS、子先父后、in_stack 检环、done 去重。
/// 成功时 order 为「启动顺序」（子包在前、父包在后）；失败时 err 带原因。
inline bool expand_launch_order(const std::string& root_name,
                                std::vector<package_request>& order,
                                std::string& err) {
    order.clear();
    err.clear();
    if (!is_valid_pkg_name(root_name)) {
        err = "包名非法（非空、不含路径分隔符 / 与 \\、不含 ..）: " + root_name;
        return false;
    }

    const fs::path root = package_root_dir();
    std::set<std::string> in_stack;   // 当前 DFS 栈 → 环检测
    std::set<std::string> done;       // 已展开 → 同包只启动一次

    std::function<bool(const std::string&)> visit;
    visit = [&](const std::string& name) -> bool {
        if (done.count(name)) return true;
        if (!is_valid_pkg_name(name)) {
            err = "packages[] 中的包名非法（拒绝路径分隔符/..）: " + name;
            return false;
        }
        if (in_stack.count(name)) {
            err = "检测到 packages[] 依赖环: " + name;
            return false;
        }
        const fs::path dir = root / name;
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) {
            err = "包目录不存在: " + u8_to_narrow(dir.u8string());
            return false;
        }
        package_request req;
        if (!load_package(dir, req)) {
            err = "request.json 缺失或未通过 D2 校验: " +
                  u8_to_narrow((dir / "request.json").u8string());
            return false;
        }
        in_stack.insert(name);
        for (const auto& child : req.packages) {   // 声明序；子包先于父包入 order
            if (!visit(child)) return false;
        }
        in_stack.erase(name);
        done.insert(name);
        order.push_back(std::move(req));           // 自己最后入队 → 父包后启动
        return true;
    };
    return visit(root_name);
}

/// D8：models 存在性校验 —— 缺失只产出告警文案，由调用方打印后继续启动
inline std::vector<std::string> collect_models_warnings(
    const std::vector<package_request>& order) {
    std::vector<std::string> warns;
    for (const auto& req : order) {
        for (const auto& m : req.models) {
            std::error_code ec;
            if (!fs::exists(req.dir / m, ec) || ec) {
                warns.push_back("包 " + req.name + " 的 models 项不存在（仅警告，继续启动）: " + m);
            }
        }
    }
    return warns;
}

#if defined(_WIN32)

/// 已登记的子进程（D5：句柄全登记，退出路径统一回收）
struct launched_child {
    std::string pkg;            ///< 包名（日志/取证用）
    HANDLE process = nullptr;   ///< 保留进程句柄（回收与等待用）
    bool in_job = false;        ///< 是否已收进 Job Object
};

/// 2 期 T4（方案 D3）：根包解析结果 —— --run 成功后由 start() 填写，
/// main.cpp 据此选择主界面模型（models[0] 相对 dir 解析；未声明回退默认）。
struct root_package_info {
    std::string name;                   ///< 根包名（--run 未执行/失败时为空）
    std::vector<std::string> models;    ///< 根包 request.models（相对包目录）
    fs::path dir;                       ///< 根包目录（绝对路径）
};

/// --run 启动器：定位/展开/校验/逐包启动/失败中止/生命周期回收
class package_launcher {
public:
    package_launcher() {
        // D5：优先 Job Object —— 关闭句柄即收割全部子进程（含 rocore 崩溃场景）
        job_ = CreateJobObjectW(nullptr, nullptr);
        if (job_ != nullptr) {
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};
            info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            if (!SetInformationJobObject(job_, JobObjectExtendedLimitInformation,
                                         &info, sizeof(info))) {
                CloseHandle(job_);
                job_ = nullptr;
            }
        }
        job_ok_ = (job_ != nullptr);
    }
    ~package_launcher() { shutdown(); }
    package_launcher(const package_launcher&) = delete;
    package_launcher& operator=(const package_launcher&) = delete;

    /// ①~④：全部成功返回 true；任一步失败 → 已启动子进程已回收 → 返回 false
    bool start(const std::string& pkg_name) {
        launched_names_.clear();
        root_ = root_package_info{};   // 2 期 T4：每次 start 重置根包信息（失败=空）
        log_info("[run] 包根: " + u8_to_narrow(package_root_dir().u8string()));
        log_info(std::string("[run] Job Object: ") +
                 (job_ok_ ? "已创建(KILL_ON_JOB_CLOSE)" : "不可用，退出路径显式终止兜底"));
        // 2 期 T3：启动判定口径 = CreateProcess 成功 + ResumeThread 成功
        // + ready_ms_ 毫秒存活探测（0 = 跳过探测），每次 --run 打一行留证
        log_info("[run] 存活探测窗口: " + std::to_string(ready_ms_) + "ms" +
                 std::string(ready_ms_ > 0 ? "" : "（0 = 跳过存活探测）"));

        // ①② 定位 + D2 校验 + 链式展开（D4）
        std::vector<package_request> order;
        std::string err;
        if (!expand_launch_order(pkg_name, order, err)) {
            log_info("[run] 定位/校验/展开失败，中止: " + err);
            return false;
        }
        std::string seq;
        for (const auto& p : order) seq += (seq.empty() ? "" : " -> ") + p.name;
        log_info("[run] 启动顺序（子先父后）: " + seq);

        // ③ models 存在性（D8：仅告警）
        for (const auto& w : collect_models_warnings(order)) {
            log_info("[run] WARN " + w);
        }

        // ④ 逐包启动（D6）；任一步失败 → 回收已启动者 + 返回 false（D4）
        for (const auto& p : order) {
            std::string e;
            if (!launch_one(p, e)) {
                log_info("[run] 启动失败 [" + p.name + "]: " + e);
                reap("失败中止，已终止已启动的子进程");
                return false;
            }
        }
        log_info("[run] " + std::to_string(order.size()) +
                 " 个包全部启动成功，继续进入 GUI");

        // 2 期 T4（D3）：全部启动成功后填写根包解析结果 —— order 的末位即
        // --run 指定的根包（链式展开子先父后）；models 相对包目录由 main.cpp 解析。
        root_ = root_package_info{};
        root_.name = order.back().name;
        root_.models = order.back().models;
        root_.dir = order.back().dir;
        return true;
    }

    /// 回收全部子进程（幂等）：显式终止不在 job 的 + 关 job 收割 job 内的
    void shutdown() { reap("rocore 退出，回收子进程"); }

    const std::vector<std::string>& launched() const { return launched_names_; }

    /// 2 期 T4（D3）：根包解析结果（根包名 + models 列表 + 包目录）。
    /// start() 成功后有效；--run 未执行或失败时 name 为空（回退默认模型）。
    const root_package_info& root_package() const { return root_; }

    /// 2 期 T3：设置每包启动后的存活探测窗口（毫秒）。
    /// ready_ms > 0：ResumeThread 后等这么久——WAIT_TIMEOUT = 存活（启动成功）、
    ///               WAIT_OBJECT_0 = 提前退出（GetExitCodeProcess 取退出码判失败）；
    /// ready_ms == 0：跳过存活探测，启动成功只看 CreateProcess + ResumeThread。
    /// 须在 start() 之前调用；默认 1500ms（方案 D2）。
    void set_ready_timeout(long ready_ms) { ready_ms_ = ready_ms < 0 ? 0 : ready_ms; }

private:
    /// 启动单个包（entry 预检 → exe 直启 / python venv+依赖+启 entry）
    bool launch_one(const package_request& req, std::string& err) {
        // entry 文件存在性预检（启动前，避免起个必死的进程）
        std::error_code ec;
        fs::path entry_abs = fs::absolute(req.dir / req.entry, ec);
        if (ec) entry_abs = req.dir / req.entry;
        if (!fs::is_regular_file(entry_abs)) {
            err = "entry 文件不存在: " + u8_to_narrow(entry_abs.u8string());
            return false;
        }

        fs::path app;
        std::wstring cmdline;
        if (req.type == "exe") {
            app = entry_abs;
            cmdline = L"\"" + app.wstring() + L"\"";
        } else {
            fs::path py;
            if (!ensure_python_env(req, py, err)) return false;
            if (!install_requirements(req, py, err)) return false;
            app = py;
            // -u：子进程 stdout 不缓冲 → 日志与 rocore 控制台实时混排（D6 继承
            // stdout 的取证需要；不改三 py、不改解释器与 entry 本身）
            cmdline = L"\"" + app.wstring() + L"\" -u \"" + entry_abs.wstring() + L"\"";
        }

        std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
        buf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        // D6：不接管管道/不重定向输出（stdout 继承，规避管道写满挂死）；cwd=包目录。
        // CREATE_SUSPENDED：先收进 job 再放行，堵住启动即逃逸的窗口。
        // 2 期 T3（D1）：追加 CREATE_NEW_CONSOLE —— 每包一个独立可见控制台窗口，
        // 子进程 stdout 归其自己的控制台（用户裁定不落日志文件）；两个标志并存
        // 语义 = 新控制台 + 主线程先挂起，仍可先 AssignProcessToJobObject 再 ResumeThread。
        // python 子进程：临时置 PYTHONUTF8=1 —— 子进程 stdout 与 rocore（UTF-8
        // 控制台/日志文件）落在同一字节流，否则 Python 按本地 GBK 写出、混排即乱码。
        // 先读原值、跑完原样还原（含"原本不存在"），不污染 rocore 自身环境。
        const bool py_child = (req.type == "python");
        const std::wstring py_prev =
            py_child ? get_env_var(L"PYTHONUTF8") : std::wstring();
        const bool py_set = py_child && py_prev != L"1";
        if (py_set) SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
        const DWORD creation_flags = CREATE_SUSPENDED | CREATE_NEW_CONSOLE;
        const BOOL created = CreateProcessW(app.wstring().c_str(), buf.data(), nullptr,
                                            nullptr, TRUE, creation_flags, nullptr,
                                            req.dir.wstring().c_str(), &si, &pi);
        if (py_set) {
            SetEnvironmentVariableW(L"PYTHONUTF8",
                                    py_prev.empty() ? nullptr : py_prev.c_str());
        }
        if (!created) {
            err = "CreateProcessW 失败，GetLastError=" + std::to_string(GetLastError());
            return false;
        }
        // 2 期 T3：CREATE_NEW_CONSOLE 已由系统为子进程分配独立控制台窗口
        // （窗口标题默认 = 镜像路径，取证用窗口清单核对）
        log_info("[run] 已分配独立控制台窗口 (CREATE_NEW_CONSOLE): " + req.name +
                 " pid=" + std::to_string(pi.dwProcessId));

        bool in_job = false;
        if (job_) {
            if (AssignProcessToJobObject(job_, pi.hProcess)) {
                in_job = true;
            } else {
                log_info("[run] WARN AssignProcessToJobObject 失败（GetLastError=" +
                         std::to_string(GetLastError()) +
                         "），该子进程改由退出路径显式终止兜底");
            }
        } else {
            log_info("[run] WARN Job Object 创建/设置失败，全部子进程由退出路径"
                     "显式终止兜底");
        }

        if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
            err = "ResumeThread 失败，GetLastError=" + std::to_string(GetLastError());
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return false;
        }
        CloseHandle(pi.hThread);

        // ── 2 期 T3（D2）：N 毫秒存活探测 ─────────────────────────────────
        // 启动判定从「CreateProcess + ResumeThread 返回值」升级为三段：
        //   ① CreateProcessW 成功 ② ResumeThread 成功 ③ ready_ms_ 存活探测。
        // WAIT_TIMEOUT  = 存活（窗口期结束仍在运行）→ 启动成功；
        // WAIT_OBJECT_0 = 进程提前退出 → GetExitCodeProcess 取退出码，判启动
        //                 失败（由 start() 终止已启动链、非零退出、不进 GUI）；
        // ready_ms_ == 0 → 跳过探测（日志注明 skipped，口径退回 ①+②）。
        // 其余等待值（WAIT_FAILED 等）按失败处理，附 GetLastError。
        if (ready_ms_ > 0) {
            const DWORD wait_rc = WaitForSingleObject(pi.hProcess,
                                                      static_cast<DWORD>(ready_ms_));
            if (wait_rc == WAIT_TIMEOUT) {
                log_info("[run] ready 判定 [存活]: 包 " + req.name +
                         " pid=" + std::to_string(pi.dwProcessId) +
                         " 等待 " + std::to_string(ready_ms_) + "ms 未退出 → READY" +
                         std::string(in_job ? " [job]" : " [no-job]"));
            } else if (wait_rc == WAIT_OBJECT_0) {
                DWORD exit_code = 0;
                const bool got_code = GetExitCodeProcess(pi.hProcess, &exit_code) != 0;
                err = "存活探测失败: 包 " + req.name +
                      " 在启动后 " + std::to_string(ready_ms_) + "ms 内提前退出" +
                      "（exit_code=" +
                      (got_code ? std::to_string(exit_code) : std::string("未知")) +
                      "，GetLastError=" +
                      std::to_string(got_code ? 0 : GetLastError()) + "）";
                log_info("[run] ready 判定 [失败]: 包 " + req.name +
                         " pid=" + std::to_string(pi.dwProcessId) +
                         " 提前退出 exit_code=" +
                         (got_code ? std::to_string(exit_code) : std::string("未知")));
                // 该子进程已退出，只清句柄；已启动链由 start() 统一 reap
                CloseHandle(pi.hProcess);
                return false;
            } else {
                err = "存活探测等待失败: 包 " + req.name + " wait_rc=" +
                      std::to_string(wait_rc) + "，GetLastError=" +
                      std::to_string(GetLastError());
                log_info("[run] ready 判定 [失败]: " + err);
                TerminateProcess(pi.hProcess, 1);   // 未知状态，显式终止再回报失败
                CloseHandle(pi.hProcess);
                return false;
            }
        } else {
            log_info("[run] ready 判定 [skipped]: 包 " + req.name +
                     " pid=" + std::to_string(pi.dwProcessId) +
                     " ready_ms=0，跳过存活探测（仅 CreateProcess+ResumeThread 判定）" +
                     std::string(in_job ? " [job]" : " [no-job]"));
        }

        children_.push_back(launched_child{req.name, pi.hProcess, in_job});
        launched_names_.push_back(req.name);
        log_info("[run] 已启动包 " + req.name + " (" + req.type + ") pid=" +
                 std::to_string(pi.dwProcessId) + (in_job ? " [job]" : " [no-job]"));
        return true;
    }

    /// python 包：确保 package/.venv/python-<ver> 可用（2 期 T2：先探测后创建）
    ///
    /// 语义（方案 T2 / §4 D6/D8）：
    ///   · venv 目录不存在            → 创建（库 API 优先 + 单引号回退）
    ///   · 目录存在且四段探测全 PASS  → 复用，不重建（<1 s，不重装解释器）
    ///   · 目录存在但任一探测 FAIL    → 判损坏/不匹配 → CORRUPT→RECREATE（清空重建）
    ///   · 创建后仍探测不通           → 整体失败（err 指出哪一段不 PASS）
    /// 四段探测一律发生在任何创建/删除动作之前；① uv 不可用则直接中止，不尝试创建。
    bool ensure_python_env(const package_request& req, fs::path& py_out,
                           std::string& err) {
        const fs::path venv_dir =
            package_root_dir() / ".venv" / ("python-" + req.python);
        const fs::path py = venv_dir / "Scripts" / "python.exe";

        std::error_code ec;
        const bool venv_exists = fs::is_directory(venv_dir, ec);

        log_info("[run] env 探测开始（先探测后创建）: " +
                 u8_to_narrow(venv_dir.u8string()) +
                 "  request.python=" + req.python + "  venv目录=" +
                 (venv_exists ? "存在" : "不存在"));

        // ── 四段只读探测（① uv / ② 解释器可跑 / ③ 版本匹配 / ④ uv 侧 pip）──
        const env_probe probe = probe_python_env(req, venv_dir);
        if (!probe.uv_ok) {
            err = "uv 不可用（env 探测① FAIL，PATH 未发现 uv 且未 python::set_uv_path）；"
                  "不尝试创建 venv";
            return false;
        }

        if (venv_exists && probe.usable()) {
            log_info("[run] env 判定: 四段探测全 PASS → REUSE（复用，不重建）: " +
                     u8_to_narrow(venv_dir.u8string()));
            py_out = py;
            return true;
        }

        if (venv_exists) {
            // 目录在但环境不可用 → 损坏/版本不匹配：清空重建（删前校验路径归属）
            log_info(std::string("[run] env 判定: 目录存在但探测未全 PASS → "
                                 "CORRUPT→RECREATE（") + probe.fail_summary() + "）");
            if (!remove_venv_dir(venv_dir, err)) return false;
        } else {
            log_info("[run] env 判定: venv 目录不存在 → CREATE");
        }

        // ── 创建（沿用 1 期：库 venv_create 优先 + 库 uv 单引号形态回退）──
        if (!create_python_venv(req, venv_dir, err)) return false;

        // ── 创建后再跑一遍四段探测，确认真的可用 ──
        log_info("[run] env 创建完成，复检四段探测:");
        const env_probe after = probe_python_env(req, venv_dir);
        if (!after.usable()) {
            err = "venv 创建后复检失败（" + after.fail_summary() + "）: " +
                  u8_to_narrow(venv_dir.u8string());
            return false;
        }
        log_info("[run] env 复检通过（四段全 PASS）: " +
                 u8_to_narrow(venv_dir.u8string()));
        py_out = py;
        return true;
    }

    // ── 2 期 T2：环境探测与重建辅助 ─────────────────────────────────────────

    /// 四段只读探测的聚合结果（每段 detail 供日志取证）
    struct env_probe {
        bool uv_ok = false;        ///< ① uv 可调用
        bool python_ok = false;    ///< ② venv 内 python.exe 存在且能执行
        bool version_ok = false;   ///< ③ 解释器版本与 request.python 匹配
        bool pip_ok = false;       ///< ④ uv 侧 pip 可用（uv pip list --python 退出码 0）
        std::string uv_detail;
        std::string python_detail;
        std::string version_detail;
        std::string pip_detail;
        std::string venv_version;  ///< ③ 实测到的 major.minor（取不到为空）

        /// 四段全 PASS 才算环境可用（复用与创建后复检同一口径）
        bool usable() const { return uv_ok && python_ok && version_ok && pip_ok; }

        /// 未 PASS 的段名摘要（"未PASS: ② python ③ version"），写进失败日志/err
        std::string fail_summary() const {
            std::string s;
            auto add = [&s](const char* seg, bool ok) {
                if (ok) return;
                s += (s.empty() ? "" : " ") + std::string(seg);
            };
            add("① uv", uv_ok);
            add("② python", python_ok);
            add("③ version", version_ok);
            add("④ pip", pip_ok);
            return s.empty() ? "四段全 PASS" : ("未PASS: " + s);
        }
    };

    /// 打一行探测结论（与既有 [run] 前缀同口径，便于日志取证）
    static void log_probe(int stage, const std::string& what, bool ok,
                          bool skipped, const std::string& detail) {
        const std::string verdict = skipped ? "SKIP" : (ok ? "PASS" : "FAIL");
        log_info("[run] env 探测" + std::to_string(stage) + " " + what + ": " +
                 verdict + (detail.empty() ? "" : " | " + detail));
    }

    /// 四段只读探测：逐段打日志，前置段失败则后续段标 SKIP（不做无意义探测）。
    /// 全部只读（不创建/不删除），可反复调用。
    env_probe probe_python_env(const package_request& req, const fs::path& venv_dir) {
        env_probe p;
        const fs::path py = venv_dir / "Scripts" / "python.exe";

        // ① uv 可调用（沿用 1 期 uv_available：PATH 自动发现 + `uv --version`）
        p.uv_ok = uv_available();
        p.uv_detail = p.uv_ok
            ? ("uv=" + python::get_uv_path().string())
            : "PATH 未发现 uv 且未 python::set_uv_path";
        log_probe(1, "uv 可调用", p.uv_ok, false, p.uv_detail);
        if (!p.uv_ok) {
            log_probe(2, "venv python 可执行", false, true, "① FAIL，跳过");
            log_probe(3, "版本匹配 request.python", false, true, "① FAIL，跳过");
            log_probe(4, "uv 侧 pip 可用", false, true, "① FAIL，跳过");
            return p;
        }

        // ② venv 内 Scripts/python.exe 存在且能执行（库 venv_check 同口径）
        std::error_code ec;
        if (!fs::is_regular_file(py, ec)) {
            p.python_ok = false;
            p.python_detail = "解释器不存在: " + u8_to_narrow(py.u8string());
        } else {
            p.python_ok = python::venv_check(venv_dir);
            p.python_detail = p.python_ok
                ? "python.exe 可执行（-c print('this is python') 命中）"
                : "python.exe 存在但无法执行（venv_check 未命中）";
        }
        log_probe(2, "venv python 可执行", p.python_ok, false, p.python_detail);
        if (!p.python_ok) {
            log_probe(3, "版本匹配 request.python", false, true, "② FAIL，跳过");
            log_probe(4, "uv 侧 pip 可用", false, true, "② FAIL，跳过");
            return p;
        }

        // ③ 版本匹配：跑 venv 解释器取 major.minor，与 request.python 比对
        //    （venv_check 只证明「能执行」，不校验版本 —— 1 期缺口）
        p.venv_version = probe_python_version(py);
        p.version_ok = !p.venv_version.empty() &&
                       version_matches(p.venv_version, req.python);
        if (p.venv_version.empty()) {
            p.version_detail = "取不到版本串（-c 打印 sys.version_info[:2] 无输出）";
        } else if (!p.version_ok) {
            p.version_detail = "venv=" + p.venv_version + " ≠ request.python=" +
                               req.python;
        } else {
            p.version_detail = "venv=" + p.venv_version + " == request.python=" +
                               req.python;
        }
        log_probe(3, "版本匹配 request.python", p.version_ok, false, p.version_detail);
        if (!p.version_ok) {
            log_probe(4, "uv 侧 pip 可用", false, true, "③ FAIL，跳过");
            return p;
        }

        // ④ uv 侧 pip 可用（D6 用户裁定：只探 uv 侧，不查 venv 自带 pip）
        long code = -1;
        try {
            run_uv_with_exit("pip list --python '" + py.string() + "'", code);
        } catch (...) {
            code = -1;
        }
        p.pip_ok = (code == 0);
        p.pip_detail = "uv pip list --python '" + py.string() + "' exit=" +
                       std::to_string(code);
        log_probe(4, "uv 侧 pip 可用", p.pip_ok, false, p.pip_detail);
        return p;
    }

    /// ③ 取 venv 解释器的 "major.minor"（失败返回空串）。
    /// 走与库 venv_check 同款调用（comm::shell_w = cmd.exe + 宽字符），避免
    /// PowerShell 引号嵌套与中文路径问题；`-c` 串内只用单引号，不出现双引号。
    static std::string probe_python_version(const fs::path& py) {
        const std::wstring cmd =
            L"\"" + py.wstring() + L"\" -c "
            L"\"print(str(__import__('sys').version_info[0]) + '.' + "
            L"str(__import__('sys').version_info[1]))\"";
        try {
            return extract_version(comm::shell_w(cmd));
        } catch (...) {
            return "";
        }
    }

    /// 从命令输出里提取第一个 "数字.数字" 片段（"3.12\r\n" → "3.12"）
    static std::string extract_version(const std::string& text) {
        auto is_digit = [](char c) {
            return std::isdigit(static_cast<unsigned char>(c)) != 0;
        };
        for (size_t i = 0; i < text.size();) {
            if (!is_digit(text[i])) { ++i; continue; }
            size_t j = i;
            while (j < text.size() && is_digit(text[j])) ++j;
            if (j < text.size() && text[j] == '.') {
                size_t m = j + 1;
                while (m < text.size() && is_digit(text[m])) ++m;
                if (m > j + 1) return text.substr(i, m - i);
            }
            i = j;
        }
        return "";
    }

    /// 版本比对（按组件边界，容忍 "3.12"/"3.12.7"/"python3.12" 等写法）
    static bool version_matches(const std::string& venv_ver,
                                const std::string& requested) {
        auto norm = [](std::string v) {
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
            while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
            if (v.size() > 6 && v.compare(0, 6, "python") == 0) v.erase(0, 6);
            return v;
        };
        const std::string want = norm(requested);
        if (want.empty() || venv_ver.empty()) return false;
        if (want == venv_ver) return true;
        // 前缀比较必须在组件边界上（"3.1" 不算匹配 "3.12"）
        auto boundary_prefix = [](const std::string& a, const std::string& b) {
            return b.size() > a.size() && b.compare(0, a.size(), a) == 0 &&
                   b[a.size()] == '.';
        };
        return boundary_prefix(venv_ver, want) || boundary_prefix(want, venv_ver);
    }

    /// 删除待重建的 venv（破坏性操作）：删前校验绝对路径确实位于
    /// package/.venv/ 之下（防误删），并打印绝对路径供取证。
    static bool remove_venv_dir(const fs::path& venv_dir, std::string& err) {
        std::error_code ec;
        const fs::path abs_venv = fs::absolute(venv_dir, ec);
        if (ec) {
            err = "无法解析待删除 venv 的绝对路径: " + u8_to_narrow(venv_dir.u8string());
            return false;
        }
        const fs::path abs_base = fs::absolute(package_root_dir() / ".venv", ec);
        const fs::path norm_venv = abs_venv.lexically_normal();
        const fs::path norm_base = abs_base.lexically_normal();
        if (!is_component_prefix(norm_base, norm_venv) || norm_venv == norm_base) {
            err = "拒绝删除：路径不在 package/.venv/ 之下: " +
                  u8_to_narrow(norm_venv.u8string());
            return false;
        }
        log_info("[run] CORRUPT→RECREATE 清空目录: " +
                 u8_to_narrow(norm_venv.u8string()));

        std::error_code rm_ec;
        fs::remove_all(norm_venv, rm_ec);
        if (rm_ec) {
            err = "清空损坏 venv 失败（可能被占用）: " +
                  u8_to_narrow(norm_venv.u8string()) + " | " + rm_ec.message();
            return false;
        }
        log_info("[run] 损坏目录已清空: " + u8_to_narrow(norm_venv.u8string()));
        return true;
    }

    /// a 是否为 b 的目录组件前缀（大小写不敏感，Windows 口径）
    static bool is_component_prefix(const fs::path& a, const fs::path& b) {
        auto ia = a.begin();
        auto ib = b.begin();
        for (; ia != a.end(); ++ia, ++ib) {
            if (ib == b.end()) return false;
            std::wstring x = ia->wstring();
            std::wstring y = ib->wstring();
            if (x.size() != y.size()) return false;
            for (size_t i = 0; i < x.size(); ++i) {
                if (std::towlower(x[i]) != std::towlower(y[i])) return false;
            }
        }
        return true;
    }

    /// 创建 venv：库 python::venv_create 优先；失败按 1 期风险预案改调库
    /// python::uv 的单引号形态（本示例路径含空格），成败仍由库 venv_check 判定。
    bool create_python_venv(const package_request& req, const fs::path& venv_dir,
                            std::string& err) {
        const python::venv_env env = python::venv_create(venv_dir, req.python);
        if (!env.valid()) {
            log_info("[run] 库 venv_create 未成功，改用 python::uv 单引号形态重试");
            long code = -1;
            run_uv_with_exit("venv '" + venv_dir.string() + "' --seed --python " +
                             req.python, code);
            if (!python::venv_check(venv_dir)) {
                err = "venv 创建失败（uv venv --python " + req.python +
                      "，exit=" + std::to_string(code) + "）: " +
                      u8_to_narrow(venv_dir.u8string());
                return false;
            }
        }
        log_info("[run] venv 已创建: " + u8_to_narrow(venv_dir.u8string()));
        return true;
    }

    /// D3：按 request.requirements 每次幂等装依赖（空/仅注释 → uv no-op 成功）
    bool install_requirements(const package_request& req, const fs::path& py,
                              std::string& err) {
        const fs::path req_file = req.dir / req.requirements;
        if (!fs::is_regular_file(req_file)) {
            err = "requirements 文件不存在: " + u8_to_narrow(req_file.u8string());
            return false;
        }
        // uv 的 stderr 不进 comm::shell 的 stdout 管道 → 用 $LASTEXITCODE 回灌
        // 退出码做判定（实测 marker 可靠），成功也回显 exit=0 供取证。
        long code = -1;
        run_uv_with_exit("pip install --python '" + py.string() + "' -r '" +
                         req_file.string() + "'", code);
        if (python::get_uv_path().empty()) {
            err = "uv 不可用（自动发现失败）";
            return false;
        }
        if (code != 0) {
            err = "依赖安装失败（uv pip install -r " +
                  u8_to_narrow(req_file.u8string()) + "，exit=" +
                  std::to_string(code) + "）";
            return false;
        }
        log_info("[run] 依赖安装完成（幂等）: " + req.name + " ← " + req.requirements +
                 " (uv exit=0)");
        return true;
    }

    /// 调库 python::uv 执行一条 uv 参数串，并把 $LASTEXITCODE 用 Write-Output
    /// 回灌到 stdout（comm::shell 只收 stdout、拿不到退出码）→ code 出参。
    /// 找不到 marker 时 code 保持 -1（视为失败）。
    static void run_uv_with_exit(const std::string& args, long& code) {
        code = -1;
        const std::string out = python::uv(
            args + "; Write-Output ('UV_EXIT=' + $LASTEXITCODE)");
        const std::string key = "UV_EXIT=";
        const auto pos = out.rfind(key);
        if (pos != std::string::npos) {
            code = std::strtol(out.c_str() + pos + key.size(), nullptr, 10);
        }
    }

    /// uv 是否可用（首次调用触发库内 PATH 自动发现）
    static bool uv_available() {
        if (!python::get_uv_path().empty()) return true;
        const std::string out = python::uv("--version");
        return !python::get_uv_path().empty() && out.rfind("uv ", 0) == 0;
    }

    /// 读进程环境变量（不存在/读不到 → 空串），供 PYTHONUTF8 临时改动前后还原
    static std::wstring get_env_var(const wchar_t* key) {
        const DWORD need = GetEnvironmentVariableW(key, nullptr, 0);
        if (need == 0) return L"";
        std::wstring v(need, L'\0');
        const DWORD got = GetEnvironmentVariableW(key, v.data(), need);
        if (got == 0 || got >= need) return L"";
        v.resize(got);
        return v;
    }

    /// 回收全部子进程（幂等）：先显式终止不在 job 的，再关 job 收割 job 内的，
    /// 等待全部退出后关句柄。正常退出与失败退出共用（D5）。
    void reap(const char* reason) {
        if (children_.empty() && job_ == nullptr) return;

        for (auto& c : children_) {                 // 兜底：job 失效者显式终止
            if (!c.in_job && c.process != nullptr) TerminateProcess(c.process, 1);
        }
        if (job_ != nullptr) {                      // KILL_ON_JOB_CLOSE 收割 job 内
            CloseHandle(job_);
            job_ = nullptr;
        }
        for (auto& c : children_) {
            if (c.process == nullptr) continue;
            WaitForSingleObject(c.process, 3000);   // 等它真的退出（取证用）
            CloseHandle(c.process);
            c.process = nullptr;
        }
        const size_t n = children_.size();
        children_.clear();
        if (n > 0) {
            log_info(std::string("[run] ") + reason + ": " + std::to_string(n) +
                     " 个子进程");
        }
    }

    HANDLE job_ = nullptr;
    bool job_ok_ = false;
    long ready_ms_ = 1500;   ///< 2 期 T3（D2）：每包启动后存活探测窗口（0=跳过）
    std::vector<launched_child> children_;
    std::vector<std::string> launched_names_;
    root_package_info root_;   ///< 2 期 T4（D3）：根包解析结果（start 成功后有效）
};

#else  // !_WIN32：本示例验收仅 Windows x64/MSVC（方案 §3 不做非 Windows 验收）

/// 非 Windows 平台占位：--run 不可用（不改库、不引入跨平台进程管理）
class package_launcher {
public:
    bool start(const std::string& pkg_name) {
        log_info("[run] --run 仅在 Windows 下可用（当前平台未实现）: " + pkg_name);
        return false;
    }
    void shutdown() {}
    const std::vector<std::string>& launched() const { return launched_names_; }
    void set_ready_timeout(long ready_ms) { (void)ready_ms; }   // 占位同签名
    const root_package_info& root_package() const { return root_; }   // 占位同签名

private:
    std::vector<std::string> launched_names_;
    root_package_info root_;   // 占位（保持与 Windows 版同接口）
};

#endif // _WIN32

} // namespace robot_control
