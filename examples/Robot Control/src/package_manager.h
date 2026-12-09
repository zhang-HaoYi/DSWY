// ==============================================================================
// examples/Robot Control/src/package_manager.h
// 包管理（方案 2026-11-29 robot-control-package-launcher）
//   T1：定位 + 解析校验 + 枚举（--list）
//   T2：--run 启动器（链式展开 + 逐包启动 + 子进程生命周期）
//
// 2 期 T3（方案 2026-11-30 phase2，D1/D2）：每包 CREATE_NEW_CONSOLE 独立
//   可见控制台窗口（不落日志文件，子进程 stdout 归其自己的控制台）；启动判定
//   升级为「CreateProcess 成功 + ResumeThread 成功 + ready_ms 存活探测」
//   （默认 200ms，--ready-ms 覆盖，0 = 跳过探测），探测失败即终止已启动链、
//   非零退出、不进 GUI。
//
// 4 期 T8（方案 2026-12-09 启动提速）：两处提速且不改既有判定语义 ——
//   ① 依赖安装跳过：探测④ uv pip list 的输出留用，与 requirements 需求集
//      比对（PEP 503 归一化包名，忽略版本约束），全满足且 uv pip check 通过
//      即跳过 uv pip install；缺包/未覆盖必装，--reinstall-deps 强制重装。
//      不引入包级指纹、不引入代际失效。
//   ② ready 窗口默认值 1500ms → 200ms：统一「进程存活短窗口」口径，对所有包
//      通用；不做端口/日志判定（端口就绪对不监听端口的相机 exe 无效，首行
//      日志判定依赖 T9，留待后续按需扩展）。
//
// 4 期 T9（方案 2026-12-09 子进程日志可见性，D6）：可选 --log-dir 开关 ——
//   开启后子进程 stdout/stderr 以可继承文件句柄重定向到该目录下逐包独立日志
//   文件（UTF-8，无独立控制台窗口），rocore 侧可直接读取 python 节点的
//   [node]/[probe]/[timer] 日志；不开启时维持 CREATE_NEW_CONSOLE 独立窗口，
//   默认行为逐字不回归。用文件句柄而非管道，规避管道写满挂死风险。
//
// 2 期 T4（方案 2026-11-30 phase2，D3）：launcher 暴露根包解析结果
//   root_package_info（根包名 + models 列表 + 包目录）——start() 全部成功后
//   填写，main.cpp 取 models[0] 相对包目录解析主界面模型路径，未声明回退
//   exe 旁 assets/robot.stl。
//
// 3 期 T1（方案 2026-12-01 phase3，T1）：--run 多根与 --cmd 传参 ——
//   start() 收根包名序列，按 CLI 顺序逐根展开并共享同一 done 集（跨根去重、
//   首见启动一次、重复根包记 WARN 后跳过）；launch_one 增 extra_args 形参
//   （根包 --cmd 拆词结果，按包名查表，依赖包恒为空），逐词追加到 entry argv
//   （exe 与 python 同构），并在启动前打一行 [run] 命令行日志留证；
//   root_package 改取首个 CLI 根包（模型跟随首根，方案 R7）。
//
// 4 期（方案 2026-12-08 相机到yolov8-pose组播链路提效与日志治理，T2）：
//   request 链式参数传递增强 —— packages[] 条目支持对象形态
//   {name, args[]}（args 为追加到该依赖包 entry argv 的词序列），
//   纯字符串形态向后兼容（等价 {name, args:[]}，旧 request.json 零回归）；
//   依赖包启动时按声明传参（extra_args_for 同时返回根包 CLI --cmd 与
//   依赖包 request 声明参数，合并语义 = CLI --cmd 优先、request 声明次之，
//   CLI 已给出的词不重复不覆盖）；expand_launch_order 的 DFS / 子先父后 /
//   检环 / 跨根去重语义不变。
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
//       packages    可选数组，条目两种形态（4 期 T2 链式参数增强）：
//                     string              纯字符串 = 无参数（旧形态，零回归）
//                     {name: string,      链式包名（必填非空 string）
//                      args?: string[]}   可选参数词序列，追加到该依赖包
//                                        entry argv（依赖包按声明传参）
//                   类型错/非法条目跳过该项（不因此判无效），与 models 同口径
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
#include <map>
#include <set>
#include <string>
#include <vector>

#include "communication/python/process_capture.hpp"    // python::detail::run_capture（ProcessPipe 单次命令捕获，同库 venv_check 口径）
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

/// 单个链式依赖声明（packages[] 条目，4 期 T2）：name = 依赖包名；
/// args = 声明参数词序列（追加到该依赖包 entry argv）。纯字符串条目
/// 解析为 {name, args 空}，与旧形态等价（向后兼容）。
struct PackageDep {
    std::string name;                       ///< 依赖包名
    std::vector<std::string> args;          ///< 声明参数词序列（可选，默认空）
};

/// 单个包的 request 声明（D2 schema 解析结果）
struct package_request {
    std::string name;                       ///< 包名（缺省 = 文件夹名）
    std::string type;                       ///< "exe" | "python"
    std::string entry;                      ///< 入口（相对包目录）
    std::string python;                     ///< type=python 的解释器版本，如 "3.12"
    std::string requirements;               ///< type=python 的依赖文件（相对包目录）
    std::vector<std::string> models;        ///< 模型文件（相对包目录，可选）
    std::vector<PackageDep> packages;      ///< 链式依赖声明（4 期 T2，纯字符串=无参数）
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

/// 包名（UTF-8 窄串）拼到包根下 —— 显式按 CP_UTF8 转宽字符再拼，避免
/// std::filesystem 的窄串按 ANSI 代码页解释（中文包名会转换失败并触发
/// C 运行库错误处理：abort 弹框、进程挂住）。转换失败时回退窄串原样拼接。
inline fs::path package_dir_of(const fs::path& root, const std::string& name_utf8) {
#if defined(_WIN32)
    const int need = MultiByteToWideChar(CP_UTF8, 0, name_utf8.c_str(),
                                         static_cast<int>(name_utf8.size()),
                                         nullptr, 0);
    if (need <= 0) return root / name_utf8;
    std::wstring w(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, name_utf8.c_str(),
                        static_cast<int>(name_utf8.size()), w.data(), need);
    return root / fs::path(w);
#else
    return root / name_utf8;
#endif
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

    // ⑧ 可选数组字段：类型错/含非法项则跳过该项（不因此判无效）。
    //    packages 条目两种形态（4 期 T2）：string = 无参数依赖（旧形态）；
    //    object = {name 必填非空 string, args 可选 string[]}。其余形态跳过。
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
    std::vector<PackageDep> packages;
    read_str_array("models", models);
    const auto& pkgs_v = r["packages"];
    if (pkgs_v.is_array()) {
        for (const auto& item : pkgs_v.as_array()) {
            if (item.is_string()) {
                if (!item.as_string().empty()) {
                    packages.push_back(PackageDep{item.as_string(), {}});
                }
                continue;
            }
            if (item.is_object()) {
                const auto& dep_name = item["name"];
                if (!dep_name.is_string() || dep_name.as_string().empty()) continue;
                PackageDep dep{dep_name.as_string(), {}};
                const auto& dep_args = item["args"];
                if (dep_args.is_array()) {
                    for (const auto& w : dep_args.as_array()) {
                        if (w.is_string() && !w.as_string().empty()) {
                            dep.args.push_back(w.as_string());
                        }
                    }
                }
                packages.push_back(std::move(dep));
            }
        }
    }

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
/// 成功时把该根的展开结果追加到 order 末尾（子包在前、父包在后）；失败时 err 带原因。
/// 3 期 T1：done 由调用方持有并跨根共享 —— 多根按 CLI 顺序逐个展开时，
/// 共享依赖只入 order 一次（首见启动）；in_stack 仍为本次展开私有（环检测口径不变）。
/// 4 期 T2：packages[] 条目为 PackageDep（纯字符串=无参数），展开语义不变，
/// 依赖声明的 args 由 extra_args_for 在启动期消费（声明随 req 一起入 order）。
inline bool expand_launch_order(const std::string& root_name,
                                std::vector<package_request>& order,
                                std::set<std::string>& done,
                                std::string& err) {
    err.clear();
    if (!is_valid_pkg_name(root_name)) {
        err = "包名非法（非空、不含路径分隔符 / 与 \\、不含 ..）: " + root_name;
        return false;
    }

    const fs::path root = package_root_dir();
    std::set<std::string> in_stack;   // 当前 DFS 栈 → 环检测（本次展开私有）
                                      // done：已展开集，调用方跨根共享 → 同包只启动一次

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
        const fs::path dir = package_dir_of(root, name);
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
        for (const auto& dep : req.packages) {     // 声明序；子包先于父包入 order
            if (!visit(dep.name)) return false;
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
    /// 3 期 T1：根包名可为多个（--run 多包），按 CLI 顺序逐根展开、共享 done 集
    /// 跨根去重（首见启动一次，重复根包记 WARN 后跳过）。
    bool start(const std::vector<std::string>& pkg_names) {
        launched_names_.clear();
        root_ = root_package_info{};   // 2 期 T4：每次 start 重置根包信息（失败=空）
        log_info("[run] 包根: " + u8_to_narrow(package_root_dir().u8string()));
        log_info(std::string("[run] Job Object: ") +
                 (job_ok_ ? "已创建(KILL_ON_JOB_CLOSE)" : "不可用，退出路径显式终止兜底"));
        // 2 期 T3：启动判定口径 = CreateProcess 成功 + ResumeThread 成功
        // + ready_ms_ 毫秒存活探测（0 = 跳过探测），每次 --run 打一行留证；
        // T8 裁定：默认窗口 200ms（替代原 1500ms），对所有包通用
        log_info("[run] 存活探测窗口: " + std::to_string(ready_ms_) + "ms" +
                 std::string(ready_ms_ > 0 ? "" : "（0 = 跳过存活探测）"));

        // ①② 定位 + D2 校验 + 链式展开（D4）：按 CLI 顺序逐根，共享 done 集
        std::vector<package_request> order;
        std::set<std::string> done;        // 跨根共享：同包只启动一次（首见）
        std::set<std::string> roots_seen;  // 根包名去重（重复根 → WARN 后跳过）
        size_t first_root_pos = 0;         // 首个 CLI 根包在 order 中的下标
        bool have_first_root = false;
        for (const auto& root_name : pkg_names) {
            if (!roots_seen.insert(root_name).second) {
                log_info("[run] WARN 重复根包，首见生效（跳过重复项）: " + root_name);
                continue;
            }
            std::string err;
            if (!expand_launch_order(root_name, order, done, err)) {
                log_info("[run] 定位/校验/展开失败，中止: " + err);
                return false;
            }
            if (!have_first_root) {
                first_root_pos = order.size() - 1;   // 本次展开的末位即该根包
                have_first_root = true;
            }
        }
        std::string seq;
        for (const auto& p : order) seq += (seq.empty() ? "" : " -> ") + p.name;
        log_info("[run] 启动顺序（子先父后）: " + seq);

        // ③ models 存在性（D8：仅告警）
        for (const auto& w : collect_models_warnings(order)) {
            log_info("[run] WARN " + w);
        }

        // ④ 逐包启动（D6）；任一步失败 → 回收已启动者 + 返回 false（D4）。
        //    4 期 T2：附加参数 = CLI --cmd（仅根包入表）与依赖包 request 声明
        //    args 的合并（CLI 优先、声明次之，extra_args_for 见下）。
        for (const auto& p : order) {
            std::string e;
            if (!launch_one(p, extra_args_for(order, p.name), e)) {
                log_info("[run] 启动失败 [" + p.name + "]: " + e);
                reap("失败中止，已终止已启动的子进程");
                return false;
            }
        }
        log_info("[run] " + std::to_string(order.size()) +
                 " 个包全部启动成功，继续进入 GUI");

        // 2 期 T4（D3）：全部启动成功后填写根包解析结果 —— 取首个 CLI 根包
        // （3 期 T1 多根口径：模型跟随首根 models[0]，方案 R7）；models 相对
        // 包目录由 main.cpp 解析。
        root_ = root_package_info{};
        root_.name = order[first_root_pos].name;
        root_.models = order[first_root_pos].models;
        root_.dir = order[first_root_pos].dir;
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
    /// 须在 start() 之前调用；默认 200ms（T8 裁定：统一短存活窗口，对所有包通用，
    /// 端口/日志判定留待 T9 后按需扩展）。
    void set_ready_timeout(long ready_ms) { ready_ms_ = ready_ms < 0 ? 0 : ready_ms; }

    /// 4 期 T8：强制重装依赖（跳过探测④的安装跳过优化）。默认 false，不回归。
    /// 须在 start() 之前调用。
    void set_reinstall_deps(bool v) { reinstall_deps_ = v; }

    /// 4 期 T9：子进程日志目录。默认空 = 关闭，保持 CREATE_NEW_CONSOLE 独立
    /// 控制台窗口，行为与 T9 之前逐字等价；非空 = 子进程 stdout/stderr 以
    /// 可继承文件句柄落该目录下逐包独立日志文件（UTF-8，无独立控制台窗口）。
    /// 须在 start() 之前调用。
    void set_child_log_dir(const fs::path& d) { child_log_dir_ = d; }

    /// 3 期 T1：设置根包 --cmd 参数表（包名 → 追加到 entry argv 的词序列）。
    /// 解析期由 main.cpp 按包名建表，只收显式根包；依赖包查不到表项 → 无 CLI 参数。
    void set_root_args(const std::map<std::string, std::vector<std::string>>& args) {
        root_args_ = args;
    }

private:
    // ── 2 期 T2：环境探测与重建辅助 ─────────────────────────────────────────
    // T8：env_probe 定义提前到 launch_one 之前 —— launch_one 需按值持有探测结果
    // 供 install_requirements 复用探测④输出。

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
        /// 4 期 T8：探测④ uv pip list 的 stdout 原文（含 UV_EXIT marker 行），
        /// 供 install_requirements 比对需求集；复用已跑的那次，不重跑命令。
        std::string pip_list_output;
        std::string venv_version;  ///< ③ 实测到的 major.minor（取不到为空）
        /// ③ 失败分类（用户裁定 m00540：取不到输出 ≠ 损坏，不得删 venv）：
        ///   true  = 版本串取到了但与 request.python 不匹配 → 允许 CORRUPT→RECREATE
        ///   false = 版本串捕获失败（取不到输出）或 ③ 非 FAIL → 禁止破坏性重建
        bool version_mismatch = false;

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

    /// 启动单个包（entry 预检 → exe 直启 / python venv+依赖+启 entry）
    /// 3 期 T1：extra_args = 该包根 --cmd 拆词结果（依赖包恒为空），原样追加 argv
    /// 4 期 T2：extra_args 扩展为 CLI --cmd 与依赖包 request 声明 args 的合并
    /// 结果（CLI 优先、声明次之、重复词去重，见 extra_args_for）
    bool launch_one(const package_request& req,
                    const std::vector<std::string>& extra_args,
                    std::string& err) {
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
            env_probe probe;   // 4 期 T8：留用 ensure_python_env 的最终探测结果
            if (!ensure_python_env(req, py, err, &probe)) return false;
            if (!install_requirements(req, py, probe, err)) return false;
            app = py;
            // -u：子进程 stdout 不缓冲 → 日志与 rocore 控制台实时混排（D6 继承
            // stdout 的取证需要；不改三 py、不改解释器与 entry 本身）
            cmdline = L"\"" + app.wstring() + L"\" -u \"" + entry_abs.wstring() + L"\"";
        }

        // 3 期 T1 / 4 期 T2：附加参数逐词追加（exe 与 python 同构；含空白/引号的
        // 词整体加引号）。词序列来自 CLI --cmd 与依赖包 request 声明 args 的合并。
        // 追加后打一行最终完整命令行 —— argv 构造的直接证据。
        for (const auto& word : extra_args) {
            cmdline += L" " + quote_cmd_word(word);
        }
        log_info("[run] 命令行 [" + req.name + "]: " + wide_to_utf8(cmdline));

        std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
        buf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        // D6：不接管管道（stdout 继承或落文件句柄，规避管道写满挂死）；cwd=包目录。
        // CREATE_SUSPENDED：先收进 job 再放行，堵住启动即逃逸的窗口。
        // 2 期 T3（D1）：默认追加 CREATE_NEW_CONSOLE —— 每包一个独立可见控制台
        // 窗口，子进程 stdout 归其自己的控制台（用户裁定不落日志文件）；两个
        // 标志并存语义 = 新控制台 + 主线程先挂起，仍可先 AssignProcessToJobObject
        // 再 ResumeThread。
        // 4 期 T9（D6）：--log-dir 开启时改走文件重定向 —— 创建可继承文件句柄
        // （bInheritHandle=TRUE），STARTF_USESTDHANDLES 把 stdout/stderr 指向
        // 该文件，creation_flags 去掉 CREATE_NEW_CONSOLE（与 USESTDHANDLES 互斥），
        // 保留 CREATE_SUSPENDED；两种模式互斥但都可用，默认分支逐字不回归。
        // python 子进程：临时置 PYTHONUTF8=1 —— 子进程 stdout 与 rocore（UTF-8
        // 控制台/日志文件）落在同一字节流，否则 Python 按本地 GBK 写出、混排即乱码。
        // 先读原值、跑完原样还原（含"原本不存在"），不污染 rocore 自身环境。
        const bool log_mode = !child_log_dir_.empty();
        HANDLE h_child_log = nullptr;
        std::wstring child_log_path;
        if (log_mode) {
            std::error_code dir_ec;
            fs::create_directories(child_log_dir_, dir_ec);
            if (dir_ec) {
                err = "子进程日志目录创建失败: " +
                      u8_to_narrow(child_log_dir_.u8string()) + " | " +
                      dir_ec.message();
                return false;
            }
            const std::wstring log_name = safe_log_name(req.name) + L"_" +
                                          std::to_wstring(++child_log_seq_) + L".log";
            child_log_path = (child_log_dir_ / log_name).wstring();
            SECURITY_ATTRIBUTES sa{};
            sa.nLength = sizeof(sa);
            sa.bInheritHandle = TRUE;                 // 子进程必须继承到该文件句柄
            h_child_log = CreateFileW(child_log_path.c_str(),
                                      GENERIC_WRITE, FILE_SHARE_READ, &sa,
                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (h_child_log == INVALID_HANDLE_VALUE) {
                err = "子进程日志文件创建失败: " +
                      wide_to_utf8(child_log_path) + " | GetLastError=" +
                      std::to_string(GetLastError());
                h_child_log = nullptr;
                return false;
            }
            si.dwFlags |= STARTF_USESTDHANDLES;
            si.hStdOutput = h_child_log;
            si.hStdError = h_child_log;
            si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);   // 继承父侧输入句柄
            if (si.hStdInput == INVALID_HANDLE_VALUE) si.hStdInput = nullptr;
            log_info("[run] 子进程日志重定向: " + req.name + " → " +
                     wide_to_utf8(child_log_path));
        }

        const bool py_child = (req.type == "python");
        const std::wstring py_prev =
            py_child ? get_env_var(L"PYTHONUTF8") : std::wstring();
        const bool py_set = py_child && py_prev != L"1";
        if (py_set) SetEnvironmentVariableW(L"PYTHONUTF8", L"1");
        const DWORD creation_flags = CREATE_SUSPENDED |
                                     (log_mode ? 0u : CREATE_NEW_CONSOLE);
        const BOOL created = CreateProcessW(app.wstring().c_str(), buf.data(), nullptr,
                                            nullptr, TRUE, creation_flags, nullptr,
                                            req.dir.wstring().c_str(), &si, &pi);
        if (py_set) {
            SetEnvironmentVariableW(L"PYTHONUTF8",
                                    py_prev.empty() ? nullptr : py_prev.c_str());
        }
        if (h_child_log != nullptr) CloseHandle(h_child_log);   // 子进程已继承，父侧即可关闭
        if (!created) {
            err = "CreateProcessW 失败，GetLastError=" + std::to_string(GetLastError());
            return false;
        }
        if (log_mode) {
            log_info("[run] 已重定向子进程输出到日志文件: " + req.name +
                     " pid=" + std::to_string(pi.dwProcessId));
        } else {
            // 2 期 T3：CREATE_NEW_CONSOLE 已由系统为子进程分配独立控制台窗口
            // （窗口标题默认 = 镜像路径，取证用窗口清单核对）
            log_info("[run] 已分配独立控制台窗口 (CREATE_NEW_CONSOLE): " + req.name +
                     " pid=" + std::to_string(pi.dwProcessId));
        }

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

    // ── 3 期 T1 / 4 期 T2：附加参数（argv 构造与日志取证辅助）─────────────────

    /// 4 期 T2：附加参数合并 —— 该包最终追加到 entry argv 的词序列。
    /// 来源与优先级（用户裁定语义：CLI --cmd 优先、request 声明次之）：
    ///   ① root_args_ 表项（CLI --cmd 拆词，仅显式根包入表）—— 全部追加；
    ///   ② order 中其他包（通常是父包）packages[] 对它声明的 args 词序列 ——
    ///     其中 ① 已给出的词不重复、不覆盖（首次出现生效，声明侧重复词跳过）；
    ///     多个父包声明同一依赖时按启动顺序（order 序）首见生效，不叠加。
    /// 纯字符串依赖声明 args 为空 → 仅 ① 生效，旧口径零回归。
    std::vector<std::string> extra_args_for(
            const std::vector<package_request>& order,
            const std::string& pkg_name) const {
        std::vector<std::string> out;
        std::set<std::string> seen;
        const auto it = root_args_.find(pkg_name);
        if (it != root_args_.end()) {
            for (const auto& w : it->second) {
                seen.insert(w);
                out.push_back(w);
            }
        }
        for (const auto& p : order) {
            for (const auto& dep : p.packages) {
                if (dep.name != pkg_name || dep.args.empty()) continue;
                for (const auto& w : dep.args) {
                    if (seen.insert(w).second) out.push_back(w);
                }
            }
        }
        return out;
    }

    /// UTF-8 窄串 → 宽字符（CreateProcessW 用；失败按逐字节宽化兜底，不抛异常）
    static std::wstring utf8_to_wide(const std::string& s) {
        if (s.empty()) return std::wstring();
        const int need =
            MultiByteToWideChar(CP_UTF8, 0, s.c_str(),
                                static_cast<int>(s.size()), nullptr, 0);
        if (need <= 0) return std::wstring(s.begin(), s.end());
        std::wstring out(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                            out.data(), need);
        return out;
    }

    /// 宽字符 → UTF-8 窄串（[run] 命令行日志统一 UTF-8，与既有日志同口径）
    static std::string wide_to_utf8(const std::wstring& s) {
        if (s.empty()) return std::string();
        const int need = WideCharToMultiByte(CP_UTF8, 0, s.c_str(),
                                             static_cast<int>(s.size()),
                                             nullptr, 0, nullptr, nullptr);
        if (need <= 0) return std::string();
        std::string out(static_cast<size_t>(need), '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                            out.data(), need, nullptr, nullptr);
        return out;
    }

    /// 4 期 T9：包名 → 安全日志文件名片段（只保留 ASCII 字母数字、点、下划线、
    /// 连字符，其余字符改为下划线）；非 ASCII 包名不会生成异常路径，加递增
    /// 序号后保证每包每次启动的日志文件唯一。
    static std::wstring safe_log_name(const std::string& name) {
        const std::wstring w = utf8_to_wide(name);
        std::wstring out;
        out.reserve(w.size());
        for (const wchar_t c : w) {
            const bool ok = (c >= L'a' && c <= L'z') ||
                            (c >= L'A' && c <= L'Z') ||
                            (c >= L'0' && c <= L'9') ||
                            c == L'.' || c == L'_' || c == L'-';
            out.push_back(ok ? c : L'_');
        }
        return out.empty() ? std::wstring(L"child") : out;
    }

    /// 单个附加参数词 → 命令行片段：无空白与引号原样返回；
    /// 否则整体加双引号并把内部双引号转义为 \"
    static std::wstring quote_cmd_word(const std::string& word) {
        const std::wstring w = utf8_to_wide(word);
        const bool need_quote =
            w.empty() || w.find(L' ') != std::wstring::npos ||
            w.find(L'\t') != std::wstring::npos ||
            w.find(L'"') != std::wstring::npos;
        if (!need_quote) return w;
        std::wstring out = L"\"";
        for (const wchar_t c : w) {
            if (c == L'"') out += L"\\\"";
            else out += c;
        }
        out += L'"';
        return out;
    }

    /// python 包：确保 package/.venv/python-<ver> 可用（2 期 T2：先探测后创建）
    ///
    /// 语义（方案 T2 / §4 D6/D8）：
    ///   · venv 目录不存在            → 创建（库 API 优先 + 单引号回退）
    ///   · 目录存在且四段探测全 PASS  → 复用，不重建（<1 s，不重装解释器）
    ///   · 目录存在但②解释器跑不起来或③版本真不匹配 → CORRUPT→RECREATE（清空重建）
    ///   · 目录存在但③仅版本串捕获失败 → 不删 venv（取不到输出 ≠ 损坏，用户裁定），
    ///     明确报错返回 false；①④失败的处理逻辑不变（①中止不建，④按 FAIL 走）
    ///   · 创建后仍探测不通           → 整体失败（err 指出哪一段不 PASS）
    /// 四段探测一律发生在任何创建/删除动作之前；① uv 不可用则直接中止，不尝试创建。
    /// 4 期 T8：probe_out 非空时回填最终一次四段探测的结果（复用/复检两路径），
    /// 供 install_requirements 复用探测④的 uv pip list 输出判依赖满足。
    bool ensure_python_env(const package_request& req, fs::path& py_out,
                           std::string& err, env_probe* probe_out = nullptr) {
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
        if (probe_out) *probe_out = probe;   // 4 期 T8：留用探测④输出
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
            // RECREATE 决策（用户裁定：取不到输出 ≠ 损坏，没必要清空 venv）：
            // 仅「③ 版本真不匹配（取到了但不符）」或「② 解释器真跑不起来」允许
            // 破坏性重建；③ 版本串捕获失败时不删 venv，明确报错让用户排查重试。
            const bool py_dead = !probe.python_ok;
            if (!py_dead && !probe.version_mismatch) {
                err = "版本串捕获失败（探测③取不到输出，非版本不匹配），"
                      "拒绝破坏性重建，保留原有 venv，请检查环境后重试: " +
                      u8_to_narrow(venv_dir.u8string()) +
                      "  (" + probe.fail_summary() + ")";
                log_info("[run] env 判定: 探测③捕获失败 → 拒绝 CORRUPT→RECREATE"
                         "（取不到输出不删 venv）: " +
                         u8_to_narrow(venv_dir.u8string()));
                return false;
            }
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
        if (probe_out) *probe_out = after;   // 4 期 T8：复检路径同样留用探测④输出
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
        // 失败分类（RECREATE 决策依据）：只有「取到了但确实不匹配」才允许
        // 走破坏性重建；捕获失败（空串）按用户裁定不删环境。
        p.version_mismatch = !p.version_ok && !p.venv_version.empty();
        if (p.venv_version.empty()) {
            p.version_detail = "取不到版本串（ProcessPipe 捕获 -c 打印 "
                               "sys.version_info[:2] 无输出，非版本不匹配）";
        } else if (!p.version_ok) {
            p.version_detail = "venv=" + p.venv_version + " ≠ request.python=" +
                               req.python;
        } else {
            p.version_detail = "venv=" + p.venv_version + " == request.python=" +
                               req.python;
        }
        log_probe(3, "版本匹配 request.python", p.version_ok, false, p.version_detail);
        if (!p.version_ok) {
            log_probe(4, "uv 侧 pip 可用", false, true,
                      p.venv_version.empty() ? "③ 版本串捕获失败，跳过"
                                             : "③ FAIL，跳过");
            return p;
        }

        // ④ uv 侧 pip 可用（D6 用户裁定：只探 uv 侧，不查 venv 自带 pip）
        // 4 期 T8：保留这次 uv pip list 的 stdout，供依赖跳过判定复用（不重跑）。
        long code = -1;
        try {
            run_uv_with_exit("pip list --python '" + py.string() + "'", code,
                             &p.pip_list_output);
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
    /// 走 python::detail::run_capture（ProcessPipe 宽字符 CreateProcessW 启动），
    /// 与库 venv_check 同一套捕获时序，绕开 CRT popen/fgetws 在 ACP=936 +
    /// UTF-8 中文路径下间歇捕获为空的缺陷；args 逐参数交给 ProcessPipe 加引号
    /// 转义，-c 的代码串作为单个参数传入，不手拼双引号命令行。
    static std::string probe_python_version(const fs::path& py) {
        const std::string version_code =
            "print(str(__import__('sys').version_info[0]) + '.' + "
            "str(__import__('sys').version_info[1]))";
        try {
            return extract_version(
                python::detail::run_capture(py.string(), {"-c", version_code}));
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

    // ── 4 期 T8：依赖安装跳过辅助（复用探测④，零指纹、零代际）────────────────

    /// 包名规范化（PEP 503）：小写，并把连续的连字符/下划线/句点折叠为单个
    /// 连字符，首尾分隔符丢弃。numpy / Numpy / numpy_core / numpy.core 归一。
    static std::string normalize_pkg_name(std::string name) {
        std::string out;
        out.reserve(name.size());
        bool pending_sep = false;
        for (const unsigned char c : name) {
            const char ch = static_cast<char>(c);
            if (ch == '-' || ch == '_' || ch == '.') {
                if (!out.empty()) pending_sep = true;
                continue;
            }
            if (pending_sep) {
                out.push_back('-');
                pending_sep = false;
            }
            out.push_back(static_cast<char>(std::tolower(c)));
        }
        return out;
    }

    /// 从 requirements 文本取需求包名集合（规范化后）：
    /// 去掉 # 注释、空行、uv/pip 选项行（- 开头）、环境变量标记（; 之后）、
    /// extras（[xxx]）、版本约束（=/>/</!~/@ 起）与行内空白。
    static std::vector<std::string> parse_requirements(const std::string& text) {
        std::vector<std::string> needs;
        size_t pos = 0;
        while (pos <= text.size()) {
            size_t end = text.find('\n', pos);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(pos, end - pos);
            pos = end + 1;
            const auto comment = line.find('#');
            if (comment != std::string::npos) line.erase(comment);
            while (!line.empty() && (line.front() == ' ' || line.front() == '\t' ||
                                     line.front() == '\r')) line.erase(line.begin());
            if (line.empty() || line.front() == '-') continue;   // 空行 / 选项行
            size_t cut = line.size();
            for (size_t i = 0; i < line.size(); ++i) {
                const char c = line[i];
                if (c == '=' || c == '>' || c == '<' || c == '!' || c == '~' ||
                    c == '[' || c == ';' || c == '@' || c == ' ' || c == '\t' ||
                    c == '\r') {
                    cut = i;
                    break;
                }
            }
            const std::string name = normalize_pkg_name(line.substr(0, cut));
            if (!name.empty()) needs.push_back(name);
            if (end == text.size()) break;
        }
        return needs;
    }

    /// 从 uv pip list 表格输出取已安装包名集合（规范化后）：
    /// 跳过表头 Package/-----、空行、UV_EXIT marker 与非包名起始行。
    static std::set<std::string> parse_installed_packages(const std::string& output) {
        std::set<std::string> installed;
        size_t pos = 0;
        while (pos <= output.size()) {
            size_t end = output.find('\n', pos);
            if (end == std::string::npos) end = output.size();
            std::string line = output.substr(pos, end - pos);
            pos = end + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' ||
                                     line.back() == '\t')) line.pop_back();
            size_t begin = 0;
            while (begin < line.size() && (line[begin] == ' ' || line[begin] == '\t')) ++begin;
            if (begin >= line.size()) {
                if (end == output.size()) break;
                continue;
            }
            const size_t next_sep = line.find_first_of(" \t", begin);
            const std::string first =
                (next_sep == std::string::npos) ? line.substr(begin)
                                                : line.substr(begin, next_sep - begin);
            if (first.empty() || first.rfind("UV_EXIT=", 0) == 0) {
                if (end == output.size()) break;
                continue;
            }
            const unsigned char h = static_cast<unsigned char>(first.front());
            const bool all_dash = std::all_of(first.begin(), first.end(),
                                              [](char c) { return c == '-'; });
            if (!std::isalnum(h) || all_dash ||
                normalize_pkg_name(first) == "package") {
                if (end == output.size()) break;
                continue;
            }
            installed.insert(normalize_pkg_name(first));
            if (end == output.size()) break;
        }
        return installed;
    }

    /// 需求集是否为已安装集的子集（按规范化包名，不比对版本约束 —— 版本链
    /// 一致性交给 uv pip check，避免引入包级指纹/代际失效）。
    static bool requirements_satisfied(const std::vector<std::string>& needs,
                                       const std::set<std::string>& installed) {
        return std::all_of(needs.begin(), needs.end(),
                           [&installed](const std::string& n) {
                               return installed.find(n) != installed.end();
                           });
    }

    /// 4 期 T8：uv pip check --python <py>，exit 0 才算依赖链一致。
    static bool deps_check_ok(const fs::path& py) {
        long code = -1;
        try {
            run_uv_with_exit("pip check --python '" + py.string() + "'", code);
        } catch (...) {
            return false;
        }
        return code == 0;
    }

    /// D3：按 request.requirements 每次幂等装依赖（空/仅注释 → uv no-op 成功）
    bool install_requirements(const package_request& req, const fs::path& py,
                              const env_probe& probe,
                              std::string& err) {
        const fs::path req_file = req.dir / req.requirements;
        if (!fs::is_regular_file(req_file)) {
            err = "requirements 文件不存在: " + u8_to_narrow(req_file.u8string());
            return false;
        }
        bool skip_install = false;
        if (reinstall_deps_) {
            log_info("[run] --reinstall-deps：强制重装: " + req.name);
        } else if (probe.pip_ok && !probe.pip_list_output.empty()) {
            const auto text = file::read_text(req_file);
            if (!text) {
                err = "requirements 文件读取失败: " + u8_to_narrow(req_file.u8string());
                return false;
            }
            const std::vector<std::string> needs = parse_requirements(text.value());
            const std::set<std::string> installed =
                parse_installed_packages(probe.pip_list_output);
            if (requirements_satisfied(needs, installed)) {
                if (deps_check_ok(py)) {
                    log_info("[run] 依赖已满足，跳过安装: " + req.name +
                             "（复用探测④ uv pip list + uv pip check 通过）");
                    skip_install = true;
                } else {
                    log_info("[run] uv pip check 未通过，回退真装: " + req.name);
                }
            } else {
                std::string missing;
                for (const auto& n : needs) {
                    if (installed.find(n) == installed.end()) {
                        missing += (missing.empty() ? "" : ", ") + n;
                    }
                }
                log_info("[run] 依赖未全覆盖，回退真装: " + req.name + " 缺: " + missing);
            }
        } else {
            log_info("[run] 探测④无 uv pip list 输出，保守真装: " + req.name);
        }
        if (skip_install) return true;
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
    /// 4 期 T8：out 非空时回填整段 stdout（含 UV_EXIT marker 行），供探测④
    /// 留用 uv pip list 输出；默认 nullptr 保持旧调用点兼容。
    static void run_uv_with_exit(const std::string& args, long& code,
                                 std::string* out = nullptr) {
        code = -1;
        const std::string text = python::uv(
            args + "; Write-Output ('UV_EXIT=' + $LASTEXITCODE)");
        if (out) *out = text;
        const std::string key = "UV_EXIT=";
        const auto pos = text.rfind(key);
        if (pos != std::string::npos) {
            code = std::strtol(text.c_str() + pos + key.size(), nullptr, 10);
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
    /// 2 期 T3（D2）：每包启动后存活探测窗口（0=跳过）。
    /// T8 裁定：默认 200ms，统一短存活窗口口径，对所有包通用；端口/日志判定
    /// 不做（相机 exe 不监听端口，首行日志判定依赖 T9，留待后续按需扩展）。
    long ready_ms_ = 200;
    bool reinstall_deps_ = false;   ///< 4 期 T8：强制重装依赖，默认 false 不回归
    /// 4 期 T9（D6）：子进程日志目录，空 = 关闭（保持 CREATE_NEW_CONSOLE 独立
    /// 控制台窗口，默认不回归）；非空 = 子进程 stdout/stderr 落此目录。
    fs::path child_log_dir_;
    unsigned long child_log_seq_ = 0;   ///< 4 期 T9：日志文件递增序号（避免重名）
    std::vector<launched_child> children_;
    std::vector<std::string> launched_names_;
    root_package_info root_;   ///< 2 期 T4（D3）：根包解析结果（start 成功后有效）
    /// 3 期 T1：根包 --cmd 参数表（包名 → 词序列；依赖包不入表）。
    /// 4 期 T2：依赖包的 request 声明 args 不走此表，由 extra_args_for
    /// 从展开结果 order 中按声明读取合并（CLI 优先、声明次之）。
    std::map<std::string, std::vector<std::string>> root_args_;
};

#else  // !_WIN32：本示例验收仅 Windows x64/MSVC（方案 §3 不做非 Windows 验收）

/// 非 Windows 平台占位：--run 不可用（不改库、不引入跨平台进程管理）
class package_launcher {
public:
    bool start(const std::vector<std::string>& pkg_names) {
        log_info("[run] --run 仅在 Windows 下可用（当前平台未实现）: " +
                 (pkg_names.empty() ? std::string("(无根包)")
                                    : pkg_names.front()));
        return false;
    }
    void shutdown() {}
    const std::vector<std::string>& launched() const { return launched_names_; }
    void set_ready_timeout(long ready_ms) { (void)ready_ms; }   // 占位同签名
    void set_reinstall_deps(bool v) { (void)v; }                 // T8 占位同签名
    void set_child_log_dir(const fs::path& d) { (void)d; }        // T9 占位同签名
    void set_root_args(const std::map<std::string, std::vector<std::string>>& args) {
        (void)args;                                              // 占位同签名
    }
    const root_package_info& root_package() const { return root_; }   // 占位同签名

private:
    std::vector<std::string> launched_names_;
    root_package_info root_;   // 占位（保持与 Windows 版同接口）
};

#endif // _WIN32

} // namespace robot_control
