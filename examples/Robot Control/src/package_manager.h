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
// 4 期 T9（方案 2026-12-09 子进程日志可见性，D6）：子进程 stdout/stderr
//   落逐包独立日志文件（UTF-8），规避管道写满挂死风险。
// 2026-12-25 T1 取证加固：默认落盘到包目录/log，--log-dir 可覆盖该目录
//   （相机 depth/rgb 发送段崩溃时有可读日志）。
// 2026-12-26 T1/T2 控制台回归修复：恢复每包 CREATE_NEW_CONSOLE 独立可见
//   控制台窗口，同时保留逐包日志落盘 —— 由 rocore.exe 自启的控制台中继
//   子进程（--child-console-relay，CREATE_NEW_CONSOLE + CREATE_SUSPENDED）
//   拉起真实包 entry，并把 entry 的 stdout/stderr 经常驻排空线程双写到
//   该控制台与新控制台的逐包日志文件；中继与包 entry 均入同一 Job Object，
//   随 rocore 退出一并回收。CREATE_NEW_CONSOLE 与 STARTF_USESTDHANDLES
//   互斥的限制由此绕开（窗口归中继、entry 输出走中继管道）。
// 2026-12-25 T2 依赖判定升级：install_requirements 由名称集合 + uv pip check
//   升级为 venv python 实测导入关键模块（torch/ultralytics/cv2/numpy 等，含
//   发行名→导入名映射与版本约束校验）；任一不满足即跑 uv pip install -r，
//   uv stderr 与真实退出码落盘到 deps_<包名>.log；依赖齐全仍快速跳过安装。
//   python 包默认存活探测窗口 3000ms（exe 仍 200ms），--ready-ms 显式覆盖。
//   对应手册：docs/开发手册/examples/Robot Control/package_manager.md。
//   存活探测失败信息附带子进程日志路径。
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
#include <fstream>
#include <functional>
#include <map>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <thread>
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

// ==============================================================================
// 2026-12-25 T2：依赖判定与 Python 入口取证（纯解析/探测逻辑，跨 Windows 与测试可用）
//
// 判定口径从「requirements 名称集合 + uv pip check」升级为「关键模块实测导入
// + 版本约束校验」：用 venv 的 python.exe 实际 import 每个必需模块（含 cv2/PIL
// 等发行名与导入名映射）并核对 importlib.metadata.version 与 requirements 版本
// 约束；任一不满足即回退 uv pip install -r。安装包名/版本集合仍保留作辅助诊断，
// 但不再作为跳过安装的依据。
// ==============================================================================

/// PEP 503 包名归一化（小写，连续 -/_/. 折叠为单个 -，首尾分隔符丢弃）
inline std::string normalize_pkg_name(std::string name) {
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

/// 发行包名合法形态（PEP 508 子集：字母数字起止，中间允许 -/_/.）
inline bool is_valid_dist_name(const std::string& s) {
    if (s.empty()) return false;
    auto alnum = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0;
    };
    if (!alnum(s.front()) || !alnum(s.back())) return false;
    for (const char c : s) {
        if (!alnum(c) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

/// 版本号列形态（数字开头、含点号，允许 +cu128 等本地版本后缀）
/// 用于把 uv pip list 的「Package Version」两列表与噪音行（Resolved 42 packages、
/// Using CPython 3.12、warning: ...）严格区分。
inline bool is_valid_version_token(const std::string& v) {
    if (v.empty() || !std::isdigit(static_cast<unsigned char>(v.front()))) return false;
    bool has_dot = false;
    for (const char c : v) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (c == '.') has_dot = true;
        else if (!std::isalnum(uc) && c != '+' && c != '-' && c != '_' && c != '!') {
            return false;
        }
    }
    return has_dot;
}

/// 从 uv pip list 表格输出取已安装包名集合（规范化后）：
/// 仅接受「合法发行名 合法版本号」两列行；跳过表头、分隔线、UV_EXIT marker、
/// 选项行、告警/解析进度等任意字母开头噪音行。
inline std::set<std::string> parse_installed_packages(const std::string& output) {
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
        const size_t sep1 = line.find_first_of(" \t", begin);
        if (sep1 == std::string::npos) {
            if (end == output.size()) break;
            continue;
        }
        const std::string dist = line.substr(begin, sep1 - begin);
        size_t vbegin = sep1;
        while (vbegin < line.size() && (line[vbegin] == ' ' || line[vbegin] == '\t')) ++vbegin;
        const size_t sep2 = line.find_first_of(" \t", vbegin);
        const std::string ver = (sep2 == std::string::npos)
            ? line.substr(vbegin) : line.substr(vbegin, sep2 - vbegin);
        // 三列及以上（尾部有说明文字）一律视为噪音行，uv pip list 恒为两列
        if (sep2 != std::string::npos) {
            size_t tail = sep2;
            while (tail < line.size() && (line[tail] == ' ' || line[tail] == '\t')) ++tail;
            if (tail < line.size()) {
                if (end == output.size()) break;
                continue;
            }
        }
        if (is_valid_dist_name(dist) && is_valid_version_token(ver) &&
            normalize_pkg_name(dist) != "package") {
            installed.insert(normalize_pkg_name(dist));
        }
        if (end == output.size()) break;
    }
    return installed;
}

/// 从 requirements 文本取需求包名集合（规范化后；保留原有辅助诊断口径）
inline std::vector<std::string> parse_requirements(const std::string& text) {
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

/// 需求集是否为已安装集的子集（仅辅助诊断，不单独作为跳过安装依据）
inline bool requirements_satisfied(const std::vector<std::string>& needs,
                                   const std::set<std::string>& installed) {
    return std::all_of(needs.begin(), needs.end(),
                       [&installed](const std::string& n) {
                           return installed.find(n) != installed.end();
                       });
}

/// requirements 单条需求（发行包名 + 导入模块名 + 版本约束）
struct ImportRequirement {
    std::string dist_name;    ///< PEP 503 归一化发行包名（importlib.metadata.version 用）
    std::string import_name;  ///< 实际 import 的顶层模块名（如 cv2/PIL/yaml）
    std::string version_spec; ///< 版本约束原文（如 ==2.9.1+cu128；空 = 不校验）
};

/// 发行包名 → Python 导入模块名（导入名与发行名不一致的关键包显式登记）
inline std::string module_name_for_distribution(const std::string& dist_orig) {
    const std::string dist = normalize_pkg_name(dist_orig);
    if (dist.rfind("opencv-", 0) == 0) return "cv2";
    if (dist == "pillow") return "PIL";
    if (dist == "pyyaml") return "yaml";
    if (dist == "scikit-image") return "skimage";
    if (dist == "scikit-learn") return "sklearn";
    if (dist == "beautifulsoup4") return "bs4";
    if (dist == "protobuf") return "google.protobuf";
    if (dist == "python-dateutil") return "dateutil";
    std::string module = dist_orig;
    for (char& c : module) {
        if (c == '-' || c == '.') c = '_';
    }
    return module;
}

/// 解析 requirements 文本为「发行名 + 导入模块名 + 版本约束」清单：
/// 忽略 # 注释、空行、- 开头的 uv/pip 选项行（--find-links/--extra-index-url），
/// 去 extras（[xxx]）与环境标记（; ...），保留完整版本约束串。
inline std::vector<ImportRequirement> parse_requirements_modules(const std::string& text) {
    std::vector<ImportRequirement> needs;
    // CRLF 行尾的 \r 与前后空白一并裁掉，避免污染版本约束与探测脚本字面量
    auto trim_blank = [](std::string& line) {
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t' ||
                                 line.front() == '\r' || line.front() == '\n')) {
            line.erase(line.begin());
        }
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' ||
                                 line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
    };
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const auto comment = line.find('#');
        if (comment != std::string::npos) line.erase(comment);
        trim_blank(line);
        if (line.empty() || line.front() == '-') continue;
        // 环境变量标记之后的约束不属于当前平台，忽略整行；
        // URL/VCS 直接引用无法从路径推断导入名，跳过（本项目 requirements 无此类行）
        if (line.find("://") != std::string::npos) continue;
        const auto marker = line.find(';');
        if (marker != std::string::npos) line.erase(marker);
        trim_blank(line);
        if (line.empty()) continue;
        size_t name_end = 0;
        while (name_end < line.size() &&
               line[name_end] != '=' && line[name_end] != '>' &&
               line[name_end] != '<' && line[name_end] != '!' &&
               line[name_end] != '~' && line[name_end] != '[' &&
               line[name_end] != '@' && line[name_end] != ' ' &&
               line[name_end] != '\t' && line[name_end] != '\r') {
            ++name_end;
        }
        const std::string dist_orig = line.substr(0, name_end);
        if (!is_valid_dist_name(dist_orig)) continue;
        const size_t spec_begin = line.find_first_not_of(" \t\r", name_end);
        const std::string spec = (spec_begin == std::string::npos)
            ? std::string() : line.substr(spec_begin);
        needs.push_back(ImportRequirement{normalize_pkg_name(dist_orig),
                                           module_name_for_distribution(dist_orig),
                                           spec});
        if (end == text.size()) break;
    }
    return needs;
}

/// Python 字符串字面量转义（供生成 -c 探测脚本使用）：
/// 转义反斜杠、引号与 \r/\n/\t 等控制字符，避免 CRLF 文本触发
/// SyntaxError: unterminated string literal。
inline std::string py_literal(const std::string& s) {
    static const char kHex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const unsigned char c : s) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\r': out += "\\r"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    out += "\\x";
                    out.push_back(kHex[c >> 4]);
                    out.push_back(kHex[c & 0x0f]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

/// 生成 venv python -c 的关键模块实测导入脚本：
/// 逐项 import 模块 + importlib.metadata.version 校验版本约束，
/// 输出 [dep-probe] OK/FAIL 行与 [dep-probe] RESULT OK/FAIL；
/// 导入失败（含 DLL 加载错误）把完整 Traceback 打到 stderr。
inline std::string build_import_probe_script(
        const std::vector<ImportRequirement>& reqs) {
    std::string script = R"PY(import importlib
import importlib.metadata
import sys
import traceback

CHECKS = [
)PY";
    for (const auto& r : reqs) {
        script += "    (" + py_literal(r.dist_name) + ", " +
                  py_literal(r.import_name) + ", " +
                  py_literal(r.version_spec) + "),\n";
    }
    script += R"PY(]

def _split_ver(v):
    v = (v or "").strip()
    local = ""
    if "+" in v:
        v, local = v.split("+", 1)
    parts = []
    for seg in v.split("."):
        num = ""
        for ch in seg:
            if ch.isdigit():
                num += ch
            else:
                break
        parts.append(int(num) if num else 0)
    return parts, local

def _eq(a, b):
    pa, la = _split_ver(a)
    pb, lb = _split_ver(b)
    n = max(len(pa), len(pb))
    pa += [0] * (n - len(pa))
    pb += [0] * (n - len(pb))
    if pa != pb:
        return False
    if lb and la != lb:
        return False
    return True

def _ge(a, b):
    pa, la = _split_ver(a)
    pb, lb = _split_ver(b)
    n = max(len(pa), len(pb))
    pa += [0] * (n - len(pa))
    pb += [0] * (n - len(pb))
    if pa != pb:
        return pa > pb
    if lb and la != lb:
        return False
    return True

def _check_spec(ver, spec):
    if not spec:
        return True
    for part in spec.split(","):
        part = part.strip()
        if not part:
            continue
        op = ""
        for cand in ("==", "!=", ">=", "<=", "~=", ">", "<"):
            if part.startswith(cand):
                op = cand
                break
        want = part[len(op):].strip()
        if op == "==":
            ok = _eq(ver, want)
        elif op == "!=":
            ok = not _eq(ver, want)
        elif op == ">=":
            ok = _ge(ver, want)
        elif op == ">":
            ok = _ge(ver, want) and not _eq(ver, want)
        elif op == "<=":
            ok = _ge(want, ver)
        elif op == "<":
            ok = _ge(want, ver) and not _eq(ver, want)
        elif op == "~=":
            ok = _ge(ver, want) and _split_ver(ver)[0][0] == _split_ver(want)[0][0]
        else:
            ok = _eq(ver, want)
        if not ok:
            return False
    return True

failed = []
for dist, module, spec in CHECKS:
    try:
        importlib.import_module(module)
        ver = importlib.metadata.version(dist) if spec else ""
        if not _check_spec(ver, spec):
            reason = "version_mismatch: installed=" + ver + " required=" + spec
            failed.append(dist + "(import " + module + "): " + reason)
            print("[dep-probe] FAIL dist=" + dist + " module=" + module + " reason=" + reason, flush=True)
        else:
            print("[dep-probe] OK dist=" + dist + " module=" + module + " version=" + ver, flush=True)
    except BaseException as exc:
        detail = type(exc).__name__ + ": " + str(exc)
        failed.append(dist + "(import " + module + "): " + detail)
        print("[dep-probe] FAIL dist=" + dist + " module=" + module + " reason=" + detail, flush=True)
        traceback.print_exc(file=sys.stderr)

if failed:
    print("[dep-probe] RESULT FAIL missing=" + "; ".join(failed), flush=True)
    sys.exit(2)
print("[dep-probe] RESULT OK", flush=True)
)PY";
    return script;
}

/// 关键模块实测导入的结果（stdout/stderr/退出码/缺失明细）
struct ImportProbeResult {
    bool ok = false;                       ///< exit 0 且 RESULT OK
    long exit_code = -1;                   ///< 探测子进程退出码
    std::vector<std::string> missing;      ///< 缺失模块或版本不符明细
    std::string stdout_text;               ///< 探测 stdout 原文
    std::string stderr_text;               ///< 探测 stderr 原文（含 Traceback）

    /// 缺失明细拼成单行摘要（供错误日志与 err 使用）
    std::string missing_summary() const {
        std::string s;
        for (const auto& m : missing) {
            s += (s.empty() ? "" : "; ") + m;
        }
        return s;
    }
};

/// 用指定解释器执行关键模块实测导入脚本（同步、有界超时、不抛异常）
inline ImportProbeResult probe_key_modules(
        const std::string& python_utf8,
        const std::vector<ImportRequirement>& reqs,
        int timeout_ms = 120000) {
    ImportProbeResult result;
    // -X utf8 保证中文路径/异常信息与 rocore 的 UTF-8 日志流同编码
    const auto cap = python::detail::run_capture_detailed(
        python_utf8, {"-X", "utf8", "-c", build_import_probe_script(reqs)}, timeout_ms);
    result.stdout_text = cap.stdout_text;
    result.stderr_text = cap.stderr_text;
    result.exit_code = cap.exit_code;
    result.ok = (cap.exit_code == 0 &&
                 cap.stdout_text.find("[dep-probe] RESULT OK") != std::string::npos);
    // 逐条提取 [dep-probe] FAIL 行；若输出被截断则回退 RESULT FAIL 行
    size_t pos = 0;
    while (pos <= cap.stdout_text.size()) {
        size_t end = cap.stdout_text.find('\n', pos);
        if (end == std::string::npos) end = cap.stdout_text.size();
        std::string line = cap.stdout_text.substr(pos, end - pos);
        pos = end + 1;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("[dep-probe] FAIL ", 0) == 0) {
            result.missing.push_back(line.substr(std::string("[dep-probe] FAIL ").size()));
        }
        if (end == cap.stdout_text.size()) break;
    }
    if (result.missing.empty() && !result.ok) {
        const auto fail = cap.stdout_text.find("[dep-probe] RESULT FAIL ");
        if (fail != std::string::npos) {
            result.missing.push_back(cap.stdout_text.substr(
                fail + std::string("[dep-probe] RESULT FAIL ").size()));
        } else {
            result.missing.push_back("探测脚本无有效输出（exit=" +
                                     std::to_string(cap.exit_code) + "）");
        }
    }
    return result;
}

/// 从命令输出里提取第一个 "数字.数字" 片段（"3.12\r\n" → "3.12"）
inline std::string extract_version(const std::string& text) {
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
inline bool version_matches(const std::string& venv_ver,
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
    auto boundary_prefix = [](const std::string& a, const std::string& b) {
        return b.size() > a.size() && b.compare(0, a.size(), a) == 0 &&
               b[a.size()] == '.';
    };
    return boundary_prefix(venv_ver, want) || boundary_prefix(want, venv_ver);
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
// ==============================================================================
// 2026-12-26 T1/T2：每包独立可见控制台 + 日志双写中继（Windows 专有）
//
// Windows 下 CREATE_NEW_CONSOLE 与 STARTF_USESTDHANDLES 互斥：若直接把包
// entry 的 stdout/stderr 重定向到文件或管道，系统不会为它分配新控制台窗口。
// 为同时满足 D1/D2 独立可见控制台与 C8 日志落盘，每包启动一个 rocore.exe
// 的控制台中继模式进程：
//   ① rocore 主进程以 CREATE_NEW_CONSOLE | CREATE_SUSPENDED 创建中继进程，
//      先 AssignProcessToJobObject 再 ResumeThread；
//   ② 中继进程拥有该独立控制台窗口，设窗口标题为包名，创建匿名管道并把
//      真实 entry 以 STARTF_USESTDHANDLES + CREATE_SUSPENDED 拉起，收进同一
//      Job Object 后放行；
//   ③ 中继的常驻排空线程在读线程内持续 ReadFile 管道，先写逐包日志文件、
//      再写自己的控制台（双写），entry 退出后等待排空结束再退出；
//   ④ 中继在 ready 窗口探测后经控制管道回报 READY / FAIL / SKIP + entry pid，
//      rocore 据此完成既有存活判定与失败终止链。
// 中继与 entry 均在 Job Object 内，rocore 退出关闭 job 即一并回收、无孤儿
// 进程或窗口；常驻排空线程避免 4 期 T9 曾出现的管道写满挂死。
// ==============================================================================

/// 控制台中继启动参数（经十六进制编码后作为单个命令行参数传入，免引号转义）
struct ConsoleRelayConfig {
    std::string pkg_name;        ///< 包名（UTF-8）
    std::string console_title;   ///< 控制台窗口标题（UTF-8）
    std::wstring app;            ///< 真实 entry 可执行文件路径
    std::wstring cmdline;        ///< 真实 entry 完整命令行
    std::wstring cwd;            ///< 真实 entry 工作目录
    std::wstring log_path;       ///< 逐包日志文件绝对路径
    long ready_ms = 0;           ///< 存活探测窗口（0 = 跳过）
    uintptr_t job_handle = 0;    ///< 继承的 Job Object 句柄值（0 = 不收管）
    uintptr_t ctrl_write = 0;    ///< 继承的控制管道写端句柄值（0 = 不回报）
    bool python_utf8 = false;    ///< 是否为 python 子进程设置 PYTHONUTF8=1
};

/// 字节串 → 十六进制 ASCII（命令行参数纯 ASCII，避免空格/引号/代码页问题）
inline std::string relay_hex_encode(const std::string& bytes) {
    static const char* kDigits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const unsigned char c : bytes) {
        out.push_back(kDigits[c >> 4]);
        out.push_back(kDigits[c & 0x0f]);
    }
    return out;
}

/// 十六进制 ASCII → 字节串；非法字符或奇数长度返回 false
inline bool relay_hex_decode(const std::string& hex, std::string& bytes) {
    if (hex.size() % 2 != 0) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    bytes.clear();
    bytes.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        bytes.push_back(static_cast<char>((hi << 4) | lo));
    }
    return true;
}

/// UTF-8 窄串 → UTF-16 宽串（失败按逐字节宽化兜底，不抛异常）
inline std::wstring relay_utf8_to_wide(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int need = MultiByteToWideChar(CP_UTF8, 0, s.c_str(),
                                         static_cast<int>(s.size()), nullptr, 0);
    if (need <= 0) return std::wstring(s.begin(), s.end());
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()),
                        out.data(), need);
    return out;
}

/// UTF-16 宽串 → UTF-8 窄串（失败返回空串）
inline std::string relay_wide_to_utf8(const std::wstring& s) {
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

/// 序列化为 10 段十六进制串（段间用单个冒号分隔）
inline std::string encode_console_relay_config(const ConsoleRelayConfig& cfg) {
    const std::vector<std::string> fields = {
        relay_hex_encode(cfg.pkg_name),
        relay_hex_encode(cfg.console_title),
        relay_hex_encode(relay_wide_to_utf8(cfg.app)),
        relay_hex_encode(relay_wide_to_utf8(cfg.cmdline)),
        relay_hex_encode(relay_wide_to_utf8(cfg.cwd)),
        relay_hex_encode(relay_wide_to_utf8(cfg.log_path)),
        relay_hex_encode(std::to_string(cfg.ready_ms)),
        relay_hex_encode(std::to_string(cfg.job_handle)),
        relay_hex_encode(std::to_string(cfg.ctrl_write)),
        relay_hex_encode(cfg.python_utf8 ? "1" : "0"),
    };
    std::string out;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) out.push_back(':');
        out += fields[i];
    }
    return out;
}

/// 反序列化；字段数、十六进制或数值非法时返回 false
inline bool decode_console_relay_config(const std::string& encoded,
                                        ConsoleRelayConfig& cfg) {
    std::vector<std::string> hexes;
    size_t pos = 0;
    for (;;) {
        const size_t sep = encoded.find(':', pos);
        hexes.push_back(encoded.substr(
            pos, sep == std::string::npos ? std::string::npos : sep - pos));
        if (sep == std::string::npos) break;
        pos = sep + 1;
    }
    if (hexes.size() != 10) return false;
    std::vector<std::string> raw;
    raw.reserve(hexes.size());
    for (const auto& h : hexes) {
        std::string s;
        if (!relay_hex_decode(h, s)) return false;
        raw.push_back(std::move(s));
    }
    auto parse_long = [](const std::string& s, long& out) -> bool {
        if (s.empty()) return false;
        try {
            size_t used = 0;
            const long v = std::stol(s, &used);
            if (used != s.size()) return false;
            out = v;
            return true;
        } catch (...) {
            return false;
        }
    };
    auto parse_u64 = [](const std::string& s, uintptr_t& out) -> bool {
        if (s.empty()) return false;
        unsigned long long v = 0;
        for (const char c : s) {
            if (c < '0' || c > '9') return false;
            v = v * 10 + static_cast<unsigned long long>(c - '0');
        }
        out = static_cast<uintptr_t>(v);
        return true;
    };
    cfg = ConsoleRelayConfig{};
    cfg.pkg_name = raw[0];
    cfg.console_title = raw[1];
    cfg.app = relay_utf8_to_wide(raw[2]);
    cfg.cmdline = relay_utf8_to_wide(raw[3]);
    cfg.cwd = relay_utf8_to_wide(raw[4]);
    cfg.log_path = relay_utf8_to_wide(raw[5]);
    if (!parse_long(raw[6], cfg.ready_ms) || cfg.ready_ms < 0) return false;
    if (!parse_u64(raw[7], cfg.job_handle) || !parse_u64(raw[8], cfg.ctrl_write)) {
        return false;
    }
    if (raw[9] != "0" && raw[9] != "1") return false;
    cfg.python_utf8 = (raw[9] == "1");
    return true;
}

/// 中继进程的创建标志：CREATE_NEW_CONSOLE 独立可见窗口 + CREATE_SUSPENDED
/// （先收进 Job Object 再 ResumeThread，堵住启动即逃逸的窗口）
inline DWORD console_relay_creation_flags() {
    return CREATE_SUSPENDED | CREATE_NEW_CONSOLE;
}

/// 向句柄写满全部字节（短写循环）
inline bool relay_write_all(HANDLE h, const char* data, DWORD len) {
    DWORD done = 0;
    while (done < len) {
        DWORD wrote = 0;
        if (!WriteFile(h, data + done, len - done, &wrote, nullptr) || wrote == 0) {
            return false;
        }
        done += wrote;
    }
    return true;
}

/// 从控制管道非阻塞读取一行（带超时），供 rocore 等中继回报 ready 结论
inline bool relay_read_ctrl_line(HANDLE h, std::string& out, DWORD timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    std::string acc;
    for (;;) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) {
            log_info("[run] 控制管道 PeekNamedPipe 失败，GetLastError=" +
                     std::to_string(GetLastError()));
            return false;
        }
        if (avail > 0) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!ReadFile(h, chunk.data(), avail, &got, nullptr)) {
                log_info("[run] 控制管道 ReadFile 失败，GetLastError=" +
                         std::to_string(GetLastError()));
                return false;
            }
            acc.append(chunk.data(), got);
            if (acc.find('\n') != std::string::npos) {
                out = acc;
                return true;
            }
        } else {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            Sleep(10);
        }
    }
}

/// 中继进程入口：拉起真实 entry，常驻排空管道双写到控制台与逐包日志，
/// 返回真实 entry 的退出码。入口失败返回 90..95 范围内的诊断码。
inline int run_console_relay(const std::string& encoded) {
    ConsoleRelayConfig cfg;
    if (!decode_console_relay_config(encoded, cfg)) return 90;
    if (!cfg.console_title.empty()) {
        SetConsoleTitleW(relay_utf8_to_wide(cfg.console_title).c_str());
    }

    SECURITY_ATTRIBUTES pipe_sa{};
    pipe_sa.nLength = sizeof(pipe_sa);
    pipe_sa.bInheritHandle = TRUE;
    HANDLE h_read = nullptr;
    HANDLE h_write = nullptr;
    if (!CreatePipe(&h_read, &h_write, &pipe_sa, 0)) return 91;
    SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE h_log = CreateFileW(cfg.log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                               nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h_log == INVALID_HANDLE_VALUE) {
        CloseHandle(h_read);
        CloseHandle(h_write);
        return 92;
    }

    if (cfg.python_utf8) SetEnvironmentVariableW(L"PYTHONUTF8", L"1");

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = h_write;
    si.hStdError = h_write;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cfg.cmdline.begin(), cfg.cmdline.end());
    buf.push_back(L'\0');
    // 仅让 entry 继承管道写端；job 句柄与控制管道写端在拉起 entry 前关闭
    // 继承标志，避免 entry 长期持有 job 句柄导致 KILL_ON_JOB_CLOSE 失效。
    HANDLE h_job = cfg.job_handle ? reinterpret_cast<HANDLE>(cfg.job_handle) : nullptr;
    if (h_job != nullptr) SetHandleInformation(h_job, HANDLE_FLAG_INHERIT, 0);
    HANDLE h_ctrl = cfg.ctrl_write ? reinterpret_cast<HANDLE>(cfg.ctrl_write) : nullptr;
    if (h_ctrl != nullptr) SetHandleInformation(h_ctrl, HANDLE_FLAG_INHERIT, 0);
    const BOOL created = CreateProcessW(cfg.app.c_str(), buf.data(), nullptr, nullptr,
                                        TRUE, CREATE_SUSPENDED, nullptr,
                                        cfg.cwd.c_str(), &si, &pi);
    CloseHandle(h_write);   // 子进程已继承写端，父侧立即关闭
    h_write = nullptr;
    if (!created) {
        log_info("[run] 控制台中继 entry CreateProcessW 失败，GetLastError=" +
                 std::to_string(GetLastError()) + " | app=" +
                 relay_wide_to_utf8(cfg.app) + " | cmdline=" +
                 relay_wide_to_utf8(cfg.cmdline));
        CloseHandle(h_read);
        CloseHandle(h_log);
        return 93;
    }
    if (h_job != nullptr) {
        if (!AssignProcessToJobObject(h_job, pi.hProcess)) {
            log_info("[run] 控制台中继 entry AssignProcessToJobObject 失败，GetLastError=" +
                     std::to_string(GetLastError()));
        }
        CloseHandle(h_job);   // 仅 rocore 主句柄保留，保证退出即收割
    }
    HANDLE h_console = GetStdHandle(STD_OUTPUT_HANDLE);

    // 常驻排空线程：ResumeThread 之前启动，先落盘再写控制台，保证任何时刻
    // 管道都有读者，不会因管道缓冲区写满导致子进程挂死；日志先写保证控制台
    // 被暂挂（QuickEdit）时崩溃取证仍完整。
    std::atomic<bool> pump_done{false};
    std::thread pump([&] {
        char chunk[4096];
        for (;;) {
            DWORD got = 0;
            if (!ReadFile(h_read, chunk, sizeof(chunk), &got, nullptr) || got == 0) break;
            relay_write_all(h_log, chunk, got);
            if (h_console != nullptr && h_console != INVALID_HANDLE_VALUE) {
                relay_write_all(h_console, chunk, got);
            }
        }
        FlushFileBuffers(h_log);
        pump_done.store(true);
    });

    if (ResumeThread(pi.hThread) == static_cast<DWORD>(-1)) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        pump.join();
        CloseHandle(h_read);
        CloseHandle(h_log);
        return 94;
    }
    CloseHandle(pi.hThread);

    std::string verdict = "SKIP " + std::to_string(pi.dwProcessId);
    if (cfg.ready_ms > 0) {
        const DWORD rc = WaitForSingleObject(pi.hProcess,
                                             static_cast<DWORD>(cfg.ready_ms));
        if (rc == WAIT_TIMEOUT) {
            verdict = "READY " + std::to_string(pi.dwProcessId);
        } else if (rc == WAIT_OBJECT_0) {
            DWORD code = 0;
            GetExitCodeProcess(pi.hProcess, &code);
            verdict = "FAIL " + std::to_string(code);
        } else {
            verdict = "WAITFAIL " + std::to_string(GetLastError());
        }
    }
    if (h_ctrl != nullptr) {
        const std::string line = "[" + verdict + "]\n";
        relay_write_all(h_ctrl, line.data(), static_cast<DWORD>(line.size()));
        CloseHandle(h_ctrl);
    }
    if (verdict.rfind("FAIL ", 0) == 0 || verdict.rfind("WAITFAIL ", 0) == 0) {
        TerminateProcess(pi.hProcess, 1);
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);

    // 有界等待排空：entry 已退出，若子孙仍握管道写端，最多等 2s 后取消同步 IO
    HANDLE pump_handle = pump.native_handle();
    if (!pump_done.load() &&
        WaitForSingleObject(pump_handle, 2000) == WAIT_TIMEOUT) {
        CancelSynchronousIo(pump_handle);
        CloseHandle(h_read);
        h_read = nullptr;
        WaitForSingleObject(pump_handle, 1000);
    }
    pump.join();
    if (h_read != nullptr) CloseHandle(h_read);
    CloseHandle(h_log);
    return static_cast<int>(exit_code);
}

/// 组装中继进程命令行：rocore.exe --child-console-relay <hex编码参数>
inline std::wstring build_console_relay_cmdline(const fs::path& rocore_exe,
                                                const ConsoleRelayConfig& cfg) {
    std::wstring out = L"\"" + rocore_exe.wstring() + L"\" --child-console-relay ";
    out += relay_utf8_to_wide(encode_console_relay_config(cfg));
    return out;
}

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
        // 2026-12-26 T1/T2：句柄设为可继承，使控制台中继进程能把真实包 entry
        // 收进同一个 Job Object（rocore 退出后中继与 entry 一并回收）。
        SECURITY_ATTRIBUTES job_sa{};
        job_sa.nLength = sizeof(job_sa);
        job_sa.bInheritHandle = TRUE;
        job_ = CreateJobObjectW(&job_sa, nullptr);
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
        log_info("[run] 存活探测窗口: " +
                 std::to_string(ready_ms_explicit_ ? ready_ms_ : ready_ms_) + "ms" +
                 (ready_ms_explicit_ ? "（--ready-ms 显式覆盖，所有包通用）"
                                    : "（exe 默认 200ms / python 默认 3000ms）"));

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
    /// 须在 start() 之前调用；未显式指定时 exe 默认 200ms、python 默认
    /// python_ready_ms_（3000ms，给冷启动与导入失败取证留足窗口）；
    /// 显式指定（含 0）对全部包通用，保持 --ready-ms 既有语义。
    void set_ready_timeout(long ready_ms) {
        ready_ms_ = ready_ms < 0 ? 0 : ready_ms;
        ready_ms_explicit_ = true;
    }

    /// 4 期 T8：强制重装依赖（跳过探测④的安装跳过优化）。默认 false，不回归。
    /// 须在 start() 之前调用。
    void set_reinstall_deps(bool v) { reinstall_deps_ = v; }

    /// 子进程日志目录覆盖值。默认空 = 落各包目录/log；非空 = 落此目录（--log-dir）。
    /// 子进程 stdout/stderr 总是双写到独立控制台与逐包独立日志文件。须在 start() 之前调用。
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
        /// 4 期 T8：探测④ uv pip list 的 stdout 原文，供依赖辅助诊断复用；
        /// 2026-12-25 T2：同时留用 stderr 与退出码，探测失败时输出原因。
        std::string pip_list_output;
        std::string pip_stderr;
        long pip_exit_code = -1;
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

        // 2026-12-26 T1/T2：CREATE_NEW_CONSOLE 独立可见控制台 + 逐包日志落盘
        // 双写 —— 由 rocore.exe 自启控制台中继进程承担（见文件头说明）。
        // 中继进程带 CREATE_NEW_CONSOLE | CREATE_SUSPENDED，先入 Job Object 再放行；
        // python 的 PYTHONUTF8=1 在中继进程内设置，不污染 rocore 自身环境。
        const fs::path log_dir = child_log_dir_.empty() ? (req.dir / "log")
                                                        : child_log_dir_;
        std::error_code dir_ec;
        fs::create_directories(log_dir, dir_ec);
        if (dir_ec) {
            err = "子进程日志目录创建失败: " +
                  u8_to_narrow(log_dir.u8string()) + " | " +
                  dir_ec.message();
            return false;
        }
        const std::wstring log_name = safe_log_name(req.name) + L"_" +
                                      std::to_wstring(++child_log_seq_) + L".log";
        const std::wstring child_log_path = (log_dir / log_name).wstring();

        // 控制管道：中继回报存活探测结论与 entry pid，读端仅父侧持有
        SECURITY_ATTRIBUTES ctrl_sa{};
        ctrl_sa.nLength = sizeof(ctrl_sa);
        ctrl_sa.bInheritHandle = TRUE;
        HANDLE h_ctrl_read = nullptr;
        HANDLE h_ctrl_write = nullptr;
        if (!CreatePipe(&h_ctrl_read, &h_ctrl_write, &ctrl_sa, 0)) {
            err = "控制台中继控制管道创建失败，GetLastError=" +
                  std::to_string(GetLastError());
            return false;
        }
        SetHandleInformation(h_ctrl_read, HANDLE_FLAG_INHERIT, 0);

        const long effective_ready_ms = ready_ms_explicit_
            ? ready_ms_
            : (req.type == "python" ? python_ready_ms_ : ready_ms_);
        ConsoleRelayConfig relay_cfg;
        relay_cfg.pkg_name = req.name;
        relay_cfg.console_title = "rocore - " + req.name;
        relay_cfg.app = app.wstring();
        relay_cfg.cmdline = std::wstring(buf.begin(), buf.end() - 1);
        relay_cfg.cwd = req.dir.wstring();
        relay_cfg.log_path = child_log_path;
        relay_cfg.ready_ms = effective_ready_ms;
        relay_cfg.job_handle = reinterpret_cast<uintptr_t>(job_);
        relay_cfg.ctrl_write = reinterpret_cast<uintptr_t>(h_ctrl_write);
        relay_cfg.python_utf8 = (req.type == "python");
        const std::wstring relay_cmdline =
            build_console_relay_cmdline(file::get_executable_path(), relay_cfg);
        std::vector<wchar_t> relay_buf(relay_cmdline.begin(), relay_cmdline.end());
        relay_buf.push_back(L'\0');

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        const BOOL created = CreateProcessW(file::get_executable_path().c_str(),
                                            relay_buf.data(), nullptr, nullptr,
                                            TRUE, console_relay_creation_flags(),
                                            nullptr, req.dir.wstring().c_str(),
                                            &si, &pi);
        CloseHandle(h_ctrl_write);   // 中继已继承，父侧关闭写端以便读到 EOF
        if (!created) {
            CloseHandle(h_ctrl_read);
            err = "控制台中继 CreateProcessW 失败，GetLastError=" +
                  std::to_string(GetLastError());
            return false;
        }
        log_info("[run] 已分配独立控制台窗口 (CREATE_NEW_CONSOLE): " + req.name +
                 " pid=" + std::to_string(pi.dwProcessId) +
                 " log=" + wide_to_utf8(child_log_path));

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
            CloseHandle(h_ctrl_read);
            return false;
        }
        CloseHandle(pi.hThread);

        // ── 2 期 T3（D2）：N 毫秒存活探测（由中继进程对真实 entry 执行）──
        // 启动判定仍为三段：① CreateProcessW 成功 ② ResumeThread 成功
        // ③ 有效存活窗口探测。中继在控制管道回报 [READY <entry_pid>] /
        // [FAIL <exit_code>] / [SKIP <entry_pid>] / [WAITFAIL <err>]，
        // 与既有无端口/无日志首行判定、失败终止链与日志路径附带口径一致。
        const DWORD ctrl_timeout =
            static_cast<DWORD>(effective_ready_ms + 10000);
        std::string ctrl_line;
        const bool got_verdict =
            relay_read_ctrl_line(h_ctrl_read, ctrl_line, ctrl_timeout);
        CloseHandle(h_ctrl_read);
        std::string verdict = got_verdict ? ctrl_line : "";
        if (!verdict.empty() && verdict.back() == '\n') verdict.pop_back();
        if (!verdict.empty() && verdict.back() == '\r') verdict.pop_back();
        if (verdict.size() < 2 || verdict.front() != '[' || verdict.back() != ']') {
            err = "控制台中继未回报存活判定: 包 " + req.name +
                  "（日志: " + wide_to_utf8(child_log_path) + "）";
            log_info("[run] ready 判定 [失败]: " + err);
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            return false;
        }
        const std::string body = verdict.substr(1, verdict.size() - 2);
        const size_t sp = body.find(' ');
        const std::string tag = sp == std::string::npos ? body : body.substr(0, sp);
        const std::string detail = sp == std::string::npos ? "" : body.substr(sp + 1);
        if (tag == "FAIL" || tag == "WAITFAIL") {
            err = "存活探测失败: 包 " + req.name +
                  " 在启动后 " + std::to_string(effective_ready_ms) +
                  "ms 内提前退出（" + tag + "=" + detail +
                  "，日志: " + wide_to_utf8(child_log_path) + "）";
            log_info("[run] ready 判定 [失败]: 包 " + req.name +
                     " entry " + tag + "=" + detail +
                     " 日志=" + wide_to_utf8(child_log_path));
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            return false;
        }
        if (tag != "READY" && tag != "SKIP") {
            err = "存活探测回报异常: 包 " + req.name + " verdict=" + verdict +
                  "（日志: " + wide_to_utf8(child_log_path) + "）";
            log_info("[run] ready 判定 [失败]: " + err);
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hProcess);
            return false;
        }
        if (tag == "READY") {
            log_info("[run] ready 判定 [存活]: 包 " + req.name +
                     " pid=" + std::to_string(pi.dwProcessId) +
                     " entry_pid=" + detail +
                     " 等待 " + std::to_string(effective_ready_ms) + "ms 未退出 → READY" +
                     std::string(in_job ? " [job]" : " [no-job]"));
        } else {
            log_info("[run] ready 判定 [skipped]: 包 " + req.name +
                     " pid=" + std::to_string(pi.dwProcessId) +
                     " entry_pid=" + detail +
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
        // 4 期 T8：保留这次 uv pip list 的 stdout，供依赖辅助诊断复用（不重跑）。
        // 2026-12-25 T2：同时捕获 stderr 与真实退出码，探测失败时输出明确原因。
        long code = -1;
        try {
            run_uv_with_exit("pip list --python '" + py.string() + "'", code,
                             &p.pip_list_output, &p.pip_stderr);
        } catch (...) {
            code = -1;
        }
        p.pip_exit_code = code;
        p.pip_ok = (code == 0);
        p.pip_detail = "uv pip list --python '" + py.string() + "' exit=" +
                       std::to_string(code) +
                       (p.pip_stderr.empty() ? "" : (" | stderr: " + tail_text(p.pip_stderr, 800)));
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
            std::string uv_stderr;
            run_uv_with_exit("venv '" + venv_dir.string() + "' --seed --python " +
                             req.python, code, nullptr, &uv_stderr);
            if (!python::venv_check(venv_dir)) {
                err = "venv 创建失败（uv venv --python " + req.python +
                      "，exit=" + std::to_string(code) + "）: " +
                      u8_to_narrow(venv_dir.u8string()) +
                      (uv_stderr.empty() ? "" : (" | uv stderr: " + tail_text(uv_stderr)));
                write_diag_log(req, "[run] " + err + "\nstderr:\n" + uv_stderr);
                return false;
            }
        }
        log_info("[run] venv 已创建: " + u8_to_narrow(venv_dir.u8string()));
        return true;
    }

    // ── 2026-12-25 T2：依赖判定升级（关键模块实测导入 + uv stderr 落盘）────────
    // 4 期 T8 的名称集合/uv pip check 口径降级为辅助诊断，实际跳过安装以
    // probe_key_modules 的实测 import + 版本约束为准。

    /// 兼容既有调用点的静态转发（纯函数实现位于 namespace robot_control）
    static std::string normalize_pkg_name(std::string name) {
        return robot_control::normalize_pkg_name(std::move(name));
    }
    static std::vector<std::string> parse_requirements(const std::string& text) {
        return robot_control::parse_requirements(text);
    }
    static std::set<std::string> parse_installed_packages(const std::string& output) {
        return robot_control::parse_installed_packages(output);
    }
    static bool requirements_satisfied(const std::vector<std::string>& needs,
                                       const std::set<std::string>& installed) {
        return robot_control::requirements_satisfied(needs, installed);
    }
    static std::string extract_version(const std::string& text) {
        return robot_control::extract_version(text);
    }
    static bool version_matches(const std::string& venv_ver,
                                const std::string& requested) {
        return robot_control::version_matches(venv_ver, requested);
    }

    /// 依赖诊断日志落盘路径：与子进程日志同目录（默认 <包目录>/log，--log-dir 可覆盖）
    fs::path diagnostic_log_path(const package_request& req) const {
        const fs::path log_dir = child_log_dir_.empty() ? (req.dir / "log")
                                                        : child_log_dir_;
        return log_dir / (L"deps_" + safe_log_name(req.name) + L".log");
    }

    /// 把 uv stderr / 退出码 / 探测失败明细追加落盘到包日志目录（UTF-8 原文）
    void write_diag_log(const package_request& req, const std::string& text) {
        if (text.empty()) return;
        const fs::path log_path = diagnostic_log_path(req);
        std::error_code ec;
        fs::create_directories(log_path.parent_path(), ec);
        if (ec) {
            log_info("[run] WARN 依赖诊断日志目录创建失败: " +
                     u8_to_narrow(log_path.parent_path().u8string()));
            return;
        }
        std::ofstream ofs(log_path, std::ios::app);
        if (!ofs.is_open()) {
            log_info("[run] WARN 依赖诊断日志写入失败: " +
                     u8_to_narrow(log_path.u8string()));
            return;
        }
        ofs << text;
        if (text.back() != '\n') ofs << '\n';
        ofs.flush();
        log_info("[run] 依赖诊断日志已落盘: " + u8_to_narrow(log_path.u8string()));
    }

    /// 取文本尾部（错误摘要用，完整原文已落盘）
    static std::string tail_text(const std::string& text, size_t cap = 2000) {
        return text.size() <= cap ? text : text.substr(text.size() - cap);
    }

    /// 4 期 T8：uv pip check --python <py>，仅作元数据辅助诊断（exit 0 为一致）
    /// 同时输出 uv stderr 与退出码，避免静默失败。
    static bool deps_check_ok(const fs::path& py, std::string* diag_out = nullptr) {
        long code = -1;
        std::string stderr_text;
        try {
            run_uv_with_exit("pip check --python '" + py.string() + "'", code,
                             nullptr, &stderr_text);
        } catch (...) {
            return false;
        }
        if (diag_out) {
            *diag_out = "uv pip check exit=" + std::to_string(code) +
                        (stderr_text.empty() ? "" : (" | stderr: " + tail_text(stderr_text, 800)));
        }
        return code == 0;
    }

    /// D3 / 2026-12-25 T2：按 request.requirements 幂等确保依赖可用
    ///
    /// 快速跳过口径：非 --reinstall-deps 且探测④ uv pip list 有效时，用 venv
    /// 解释器实测导入 requirements 中所有必需模块并核对版本约束；全部通过才跳过
    /// uv pip install（名称集合与 uv pip check 仅作辅助日志）。任一不满足（缺模块、
    /// DLL 加载失败、版本不符、探测脚本异常）即执行 uv pip install -r，并对 uv
    /// stdout/stderr/exit_code 与安装后实测导入做完整取证落盘。
    bool install_requirements(const package_request& req, const fs::path& py,
                              const env_probe& probe,
                              std::string& err) {
        const fs::path req_file = req.dir / req.requirements;
        if (!fs::is_regular_file(req_file)) {
            err = "requirements 文件不存在: " + u8_to_narrow(req_file.u8string());
            return false;
        }
        const auto text = file::read_text(req_file);
        if (!text) {
            err = "requirements 文件读取失败: " + u8_to_narrow(req_file.u8string());
            return false;
        }
        const std::vector<ImportRequirement> needs =
            parse_requirements_modules(text.value());
        const std::vector<std::string> dist_names = parse_requirements(text.value());
        const std::set<std::string> installed =
            parse_installed_packages(probe.pip_list_output);
        std::string missing_names;
        for (const auto& n : dist_names) {
            if (installed.find(n) == installed.end()) {
                missing_names += (missing_names.empty() ? "" : ", ") + n;
            }
        }

        bool skip_install = false;
        if (reinstall_deps_) {
            log_info("[run] --reinstall-deps：强制重装: " + req.name +
                     "（需求模块 " + std::to_string(needs.size()) + " 项）");
        } else if (!probe.pip_ok || probe.pip_list_output.empty()) {
            log_info("[run] 探测④无有效 uv pip list 输出"
                     "（exit=" + std::to_string(probe.pip_exit_code) +
                     (probe.pip_stderr.empty() ? "" : ("，stderr: " + tail_text(probe.pip_stderr, 800))) +
                     "），保守真装: " + req.name);
            write_diag_log(req, "[run] env 探测④失败: " + probe.pip_detail +
                                "\nstderr:\n" + probe.pip_stderr);
        } else {
            // 关键判定：venv python 实测导入 + 版本约束校验
            const ImportProbeResult pre = probe_key_modules(py.string(), needs);
            log_info("[run] 关键依赖实测导入（" + std::to_string(needs.size()) + " 项）: " +
                     (pre.ok ? "PASS" : "FAIL") +
                     (pre.missing_summary().empty() ? "" : (" | " + pre.missing_summary())));
            if (!pre.ok) {
                write_diag_log(req, "[run] 关键依赖实测导入 FAIL（安装前）: " +
                                    pre.missing_summary() + "\nstdout:\n" +
                                    pre.stdout_text + "\nstderr:\n" + pre.stderr_text);
            }
            if (pre.ok) {
                std::string check_diag;
                const bool check_ok = deps_check_ok(py, &check_diag);
                log_info("[run] 依赖已满足，跳过安装: " + req.name +
                         "（关键模块实测导入通过；uv pip check " +
                         (check_ok ? "PASS" : "WARN") + "）");
                if (!check_ok) log_info("[run] uv pip check 辅助诊断: " + check_diag);
                skip_install = true;
            } else {
                log_info("[run] 关键依赖实测导入未通过，回退真装: " + req.name +
                         " | " + pre.missing_summary() +
                         (missing_names.empty() ? "" : (" | pip list 未覆盖: " + missing_names)));
            }
        }
        if (skip_install) return true;

        // 捕获 uv stdout + stderr + 真实退出码（由 python::uv_run 的 exit $LASTEXITCODE 提供）
        long code = -1;
        std::string uv_out;
        std::string uv_err;
        run_uv_with_exit("pip install --python '" + py.string() + "' -r '" +
                         req_file.string() + "'", code, &uv_out, &uv_err);
        if (python::get_uv_path().empty()) {
            err = "uv 不可用（自动发现失败）";
            write_diag_log(req, "[run] " + err + "\nstderr:\n" + uv_err);
            return false;
        }
        const std::string uv_diag =
            "[run] uv pip install -r " + u8_to_narrow(req_file.u8string()) +
            " | exit=" + std::to_string(code) +
            "\nstdout:\n" + uv_out + "\nstderr:\n" + uv_err;
        write_diag_log(req, uv_diag);
        if (code != 0) {
            err = "依赖安装失败（uv pip install -r " +
                  u8_to_narrow(req_file.u8string()) + "，exit=" +
                  std::to_string(code) + "）" +
                  (missing_names.empty() ? "" : ("，pip list 未覆盖: " + missing_names)) +
                  (uv_err.empty() ? "" : (" | uv stderr: " + tail_text(uv_err)));
            log_info("[run] " + err);
            return false;
        }
        log_info("[run] 依赖安装完成（幂等）: " + req.name + " ← " + req.requirements +
                 " (uv exit=0)" +
                 (uv_err.empty() ? "" : (" | uv stderr: " + tail_text(uv_err, 800))));

        // 安装后再次实测导入：确认缺失模块/DLL 真被修复，否则给出可读失败原因
        const ImportProbeResult post = probe_key_modules(py.string(), needs);
        if (!post.ok) {
            log_info("[run] 依赖安装后关键模块实测导入仍 FAIL: " + post.missing_summary());
            write_diag_log(req, "[run] 关键依赖实测导入 FAIL（安装后）: " +
                                post.missing_summary() + "\nstdout:\n" +
                                post.stdout_text + "\nstderr:\n" + post.stderr_text);
            err = "依赖安装后关键模块实测导入仍失败: " + post.missing_summary() +
                  (post.stderr_text.empty() ? "" : (" | stderr: " + tail_text(post.stderr_text)));
            return false;
        }
        log_info("[run] 依赖安装后实测导入全部 PASS: " + req.name);
        return true;
    }

    /// 调库 python::uv_run 执行一条 uv 参数串，回填 stdout、stderr 与真实退出码。
    /// out / err_out 为可选出参，保持旧调用点兼容；启动失败时 code 为 -1。
    static void run_uv_with_exit(const std::string& args, long& code,
                                 std::string* out = nullptr,
                                 std::string* err_out = nullptr) {
        const python::UvCommandResult r = python::uv_run(args);
        code = r.exit_code;
        if (out) *out = r.stdout_text;
        if (err_out) *err_out = r.stderr_text;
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
    /// 2026-12-25 T2：未显式 --ready-ms 时 python 包专属存活窗口（ms），
    /// 给 torch/ultralytics/cv2 冷启动与导入崩溃取证留足时间。
    long python_ready_ms_ = 3000;
    bool ready_ms_explicit_ = false;   ///< 是否由 --ready-ms 显式覆盖
    bool reinstall_deps_ = false;   ///< 4 期 T8：强制重装依赖，默认 false 不回归
    /// 子进程日志目录覆盖值；空 = 默认落各包目录/log，非空 = --log-dir 指定目录。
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