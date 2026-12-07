#include "AI/tool/venv.hpp"

#include <map>

namespace AI::tool{

    // 模块内全局状态
    static struct {
        std::map<std::string, python::venv_env> venvs; // python版本 → 环境句柄
        bool have_system_python = false;
        bool initialized = false;
    } g_venv;

    void init_venv_list(){
        if (g_venv.initialized) return;
        g_venv.initialized = true;

        print(MES::_inf, "<AI_Tool_Venv> 开始初始化虚拟环境列表");

        // uv 路径策略：exe 旁 bin/UV/uv.exe 最优先，其次软件自带 res/tools/uv，
        // 均未命中时 uv.cpp 的 auto_discover 兜底（bin/UV → Get-Command）
        // set_uv_path 内部跑 uv help 校验特征串，失败会自行清空路径落到下一候选
        {
            std::filesystem::path exe_dir = file::get_executable_path().parent_path();
            std::filesystem::path sidecar_uv = exe_dir / "bin" / "UV" / "uv.exe";
            if (std::filesystem::exists(sidecar_uv)) {
                python::set_uv_path(sidecar_uv);
                if (!python::get_uv_path().empty()) {
                    print(MES::_inf, "<AI_Tool_Venv> 使用 exe 旁 uv: " + sidecar_uv.string());
                }
            }
            if (python::get_uv_path().empty()) {
                std::filesystem::path local_uv = exe_dir / "res" / "tools" / "uv";
                if (std::filesystem::exists(local_uv)) {
                    python::set_uv_path(local_uv);
                    if (!python::get_uv_path().empty()) {
                        print(MES::_inf, "<AI_Tool_Venv> 使用本地 uv: " + local_uv.string());
                    }
                }
            }
            // 若均未命中，uv.cpp 的 auto_discover 会在首次调用时尝试 exe 旁与系统 PATH
        }

        // 检测系统 python
        {
            auto str = comm::shell("python -c \"print('this system have python')\"");
            g_venv.have_system_python = !str.empty() &&
                str.find("this system have python") != std::string::npos;
        }

        // 扫描已有虚拟环境
        std::filesystem::path venv_root = file::get_executable_path().parent_path() / "res" / "tools" / "venv";
        if (std::filesystem::exists(venv_root)) {
            for (const auto& entry : file::dir(venv_root, false)) {
                if (!entry.is_directory) continue;
                if (python::venv_check(entry.path)) {
                    python::venv_env env;
                    env.path = entry.path;
                    env.python_path = entry.path;
#if defined(_WIN32) || defined(_WIN64)
                    env.python_path /= std::filesystem::path("Scripts") / "python.exe";
#else
                    env.python_path /= std::filesystem::path("bin") / "python";
#endif
                    g_venv.venvs[entry.name] = env;
                    print(MES::_log, "<AI_Tool_Venv> 发现虚拟环境 " + entry.name);
                }
            }
        }

        print(MES::_inf, "<AI_Tool_Venv> 共检测到 " + std::to_string(g_venv.venvs.size()) + " 个虚拟环境");
    }

    python::venv_env ensure_venv(
        const std::string& python_version,
        const std::filesystem::path& venv_root)
    {
        // 已缓存
        auto it = g_venv.venvs.find(python_version);
        if (it != g_venv.venvs.end() && it->second.valid()) {
            return it->second;
        }

        // 创建
        auto env = python::venv_create(venv_root / python_version, python_version);
        if (env.valid()) {
            g_venv.venvs[python_version] = env;
        }
        return env;
    }

    std::string run_python_in_venv(
        const std::filesystem::path& python_path,
        const std::filesystem::path& script_path,
        const std::vector<std::string>& args)
    {
        std::string cmd = "\"" + python_path.string() + "\" \"" + script_path.string() + "\"";
        for (const auto& arg : args) {
            cmd += " \"" + arg + "\"";
        }
        try {
            return comm::shell(cmd);
        } catch (const std::exception& e) {
            print(MES::_err, "<AI_Tool_Venv> 执行异常: " + std::string(e.what()));
            return "";
        }
    }

}
