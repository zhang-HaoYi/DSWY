// ==============================================================================
// examples/云杼/模型预览/main.cpp —— 终端段（T8）
//
// 只用 mylib_ui_terminal + mylib_message（+ file 路径工具）；**零 SDL2/GPU 使用**
// （E2/§5.5：SDL2 栈仅 preview_app.cpp 显示段引入）。职责：
//   ① 扫描 exe 旁 res/models（file::get_executable_path() 口径，全链路 u8string 中转 D7）；
//   ② 菜单混排列出文件（obj/gltf/glb/pmx）与含 .pmx 目录组（fbx/dae 不列 D5/E6）；
//   ③ 二段菜单选后端 auto/dx12/gl（默认 auto，映射表写死于 preview_app::map_backend D6）；
//   ④ 正常流程调 preview_app::run(path, format, backend)；失败打印回菜单；退出循环 exit 0。
// 非交互开关（计划外决策 P1，自动化验收）：--list / --smoke，不影响无参启动的终端 UI 流程。
// ==============================================================================

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
  #endif
  #ifndef NOMINMAX
  #define NOMINMAX
  #endif
  #include <windows.h>
  #include <shellapi.h>      // CommandLineToArgvW
#endif

#include "message/print.hpp"
#include "file/path.hpp"                                  // file::get_executable_path（头文件级 inline）
#include "UI/Terminal/control/interactive_menu.h"
#include "engine/asset/model/model_format.h"
#include "preview_app.h"

namespace fs = std::filesystem;

namespace {

// ── u8string ↔ std::string（D7：中文路径全链路 u8string 中转，Q6-OBS-1 教训）──
std::string u8_to_narrow(const std::u8string& u) { return std::string(u.begin(), u.end()); }

// ── 取全 UTF-8 参数表（Windows：经宽命令行 CommandLineToArgvW → UTF-8）────────
// 中文路径经窄 argv（ACP）喂给 std::filesystem::path 会触发 MSVC 无效参数处理器
// （0xC0000409，实测）；改用宽命令行取参再转 UTF-8，与 D7「全链路 u8string 中转」一致。
std::vector<std::string> get_args_u8(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    if (wargv) {
        for (int i = 0; i < wargc; ++i) {
            const int n = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
            std::string s;
            if (n > 1) {
                s.resize(static_cast<size_t>(n - 1));
                WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, &s[0], n, nullptr, nullptr);
            }
            out.push_back(std::move(s));
        }
        LocalFree(wargv);
        return out;
    }
    // CommandLineToArgvW 失败：回退窄 argv（非中文场景仍可用）
#endif
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i] ? argv[i] : "");
    return out;
}

/// 菜单/扫描条目
struct model_entry {
    std::string label;                       // 菜单显示（UTF-8）
    std::string u8_path;                     // acquire 用 UTF-8 路径
    engine::asset::modelFormat format;
    bool is_group = false;
    int  group_count = 0;
    std::string fmt_str;                    // --list 格式列："obj"/"gltf"/"glb"/"pmx"
    std::string type_str;                   // --list 类型列："文件" / "组(N)"
};

/// 扩展名 → 格式（ASCII 大小写不敏感；未识别 → unknown）
engine::asset::modelFormat fmt_from_ext(const fs::path& p) {
    std::string ext = p.extension().string();          // ".obj" 等（ASCII）
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".obj")  return engine::asset::modelFormat::obj;
    if (ext == ".gltf") return engine::asset::modelFormat::gltf;
    if (ext == ".glb")  return engine::asset::modelFormat::glb;
    if (ext == ".pmx")  return engine::asset::modelFormat::pmx;
    return engine::asset::modelFormat::unknown;        // fbx/dae 等不列（E6/D5）
}

/// 扫描 res/models：文件（obj/gltf/glb/pmx）与含 .pmx 目录组混排，
/// 按路径字节序升序（u8string 比较，确定性 D5）；空目录/非模型文件跳过。
std::vector<model_entry> scan_models(const fs::path& models_dir) {
    std::vector<model_entry> out;
    std::error_code ec;
    if (!fs::is_directory(models_dir, ec)) return out;

    for (const auto& ent : fs::directory_iterator(models_dir, ec)) {
        const fs::path& p = ent.path();
        if (ent.is_regular_file(ec)) {
            auto fmt = fmt_from_ext(p);
            if (fmt == engine::asset::modelFormat::unknown) continue;   // fbx/dae 不列
            model_entry e;
            e.fmt_str  = std::string(engine::asset::to_string(fmt));
            e.label    = u8_to_narrow(p.filename().u8string());
            e.u8_path  = u8_to_narrow(p.u8string());
            e.format   = fmt;
            e.is_group = false;
            e.type_str = "文件";
            out.push_back(std::move(e));
        } else if (ent.is_directory(ec)) {
            // 数直接子项 .pmx（ASCII 大小写不敏感）；≥1 才算目录组
            int cnt = 0;
            std::error_code ec2;
            for (const auto& child : fs::directory_iterator(p, ec2)) {
                if (child.is_regular_file(ec2) &&
                    fmt_from_ext(child.path()) == engine::asset::modelFormat::pmx) {
                    ++cnt;
                }
            }
            if (cnt == 0) continue;
            model_entry e;
            e.fmt_str  = "pmx";
            const std::string dir_name = u8_to_narrow(p.filename().u8string());
            e.label    = dir_name + "（目录组·" + std::to_string(cnt) + " 个 .pmx）";
            e.u8_path  = u8_to_narrow(p.u8string());
            e.format   = engine::asset::modelFormat::pmx;
            e.is_group = true;
            e.group_count = cnt;
            e.type_str = "组(" + std::to_string(cnt) + ")";
            out.push_back(std::move(e));
        }
    }

    std::sort(out.begin(), out.end(), [](const model_entry& a, const model_entry& b) {
        return a.u8_path < b.u8_path;      // 路径字节序升序（UTF-8 字节比较）
    });
    return out;
}

constexpr int k_smoke_frames = 30;         // --smoke 渲染帧数（P1）

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // 控制台 UTF-8（--list / 菜单中文原样显示，验收「无乱码」）
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif

    // exe 旁 res/models（fixture 单一来源，构建时 POST_BUILD 复制）
    const fs::path exe        = file::get_executable_path();
    const fs::path models_dir = exe.parent_path() / "res" / "models";

    // 全 UTF-8 参数表（Windows 走宽命令行，中文路径安全；D7）
    const std::vector<std::string> args = get_args_u8(argc, argv);
    const auto arg = [&args](size_t i) -> const std::string& {
        static const std::string k_empty;
        return i < args.size() ? args[i] : k_empty;
    };

    // ── --list：打印扫描结果（格式|类型|路径）后 exit 0 ──────────────────────
    if (args.size() >= 2 && arg(1) == "--list") {
        auto entries = scan_models(models_dir);
        if (entries.empty()) {
            std::cout << "未在 " << u8_to_narrow(models_dir.u8string())
                      << " 找到可预览模型\n";
            return 1;
        }
        for (const auto& e : entries) {
            std::cout << e.fmt_str << "|" << e.type_str << "|" << e.u8_path << "\n";
        }
        return 0;
    }

    // ── --smoke <模型路径或目录> <auto|dx12|gl>：跳过菜单直通渲染 N 帧（P1）──
    if (args.size() >= 4 && arg(1) == "--smoke") {
        const std::string& path_u8 = arg(2);          // UTF-8（宽命令行转换而来）
        const fs::path p = fs::u8path(path_u8);       // UTF-8 → 宽路径（中文安全）
        const std::string backend = arg(3);
        rhi::backend_type bt;
        if (!model_preview::map_backend(backend, bt)) {
            std::cout << "未知后端: " << backend << "（应为 auto/dx12/gl）\n";
            return 2;
        }
        std::error_code ec;
        engine::asset::modelFormat fmt;
        if (fs::is_directory(p, ec)) {
            fmt = engine::asset::modelFormat::pmx;      // 目录 → pmx 组（D14）
        } else {
            fmt = fmt_from_ext(p);
        }
        if (fmt == engine::asset::modelFormat::unknown) {
            std::cout << "无法识别模型格式: " << path_u8 << "\n";
            return 2;
        }
        return model_preview::run(path_u8, fmt, backend, k_smoke_frames);
    }

    // ── 交互流程（无参启动）──────────────────────────────────────────────────
    auto entries = scan_models(models_dir);
    if (entries.empty()) {
        std::cout << "未在 " << u8_to_narrow(models_dir.u8string()) << " 找到可预览模型。\n"
                  << "请将 obj / gltf / glb / pmx 模型（或含 .pmx 的目录组）放入该目录后重试。\n";
        return 1;      // 扫描空 → 提示非零退出（D5/验收）
    }

    constexpr int ID_QUIT = -1;
    const std::vector<std::string> backends = {"auto", "dx12", "gl"};

    while (true) {
        // 菜单一：模型（混排）
        ui::interactive_menu model_menu;
        model_menu.set_title("云杼·模型预览 — 选择模型");
        model_menu.set_subtitle("↑/↓ 选择，Enter 确认，Esc 退出");
        for (int i = 0; i < static_cast<int>(entries.size()); ++i) {
            model_menu.add_item({i, entries[i].label});
        }
        model_menu.add_item({ID_QUIT, "退出"});
        auto mr = model_menu.run();
        if (mr.action == ui::menu_action::cancelled || mr.selected_id == ID_QUIT) break;
        if (mr.selected_id < 0 || mr.selected_id >= static_cast<int>(entries.size())) continue;
        const model_entry& ent = entries[mr.selected_id];

        // 菜单二：后端（默认 auto）
        ui::interactive_menu be_menu;
        be_menu.set_title("选择渲染后端");
        be_menu.set_subtitle("auto = 平台优先（Win: dx12→gl 回退）；gl 深度遮挡完整");
        for (int i = 0; i < static_cast<int>(backends.size()); ++i) {
            be_menu.add_item({i, backends[i]});
        }
        be_menu.set_selected_index(0);
        auto br = be_menu.run();
        if (br.action == ui::menu_action::cancelled) continue;          // 回模型菜单
        if (br.selected_id < 0 || br.selected_id >= static_cast<int>(backends.size())) continue;
        const std::string backend = backends[br.selected_id];

        // 显示段
        int rc = model_preview::run(ent.u8_path, ent.format, backend);
        if (rc != 0) {
            print(MES::_war, "<模型预览> 渲染失败（退出码 " + std::to_string(rc) + "），回菜单重选");
            std::cout << "\n渲染失败（退出码 " << rc << "），按 Enter 返回菜单...";
            std::cin.get();
        }
    }

    return 0;      // 退出循环 exit 0（D8）
}
