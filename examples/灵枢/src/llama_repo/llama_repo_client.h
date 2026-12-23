/**
 * @file llama_repo_client.h
 * @brief llama.cpp 仓库链路（T6，方案 0.1 #5/#6/#7 的 llama 字面量分支）
 *
 * 职责：
 *   1. --search llama：走 GitHub releases API 查 ggml-org/llama.cpp，
 *      列版本/tag/资产；403 限速转人读原因，不崩（方案 5 风险）。
 *   2. --install llama：按判定表决定动作（纯函数 decide_llama_install）：
 *      带 --update 时仓库存在则 pull 更新后构建，缺失则 clone 后构建；
 *      不带 --update 且 bin/ 已有产物则零 git/cmake 返回已装；
 *      不带 --update 但 bin/ 无产物时用本地源码直接构建（完整仓库跳过 pull，
 *      半截残目录先清理再 clone，仓库缺失则 clone），cmake 配置时探测本机
 *      CUDA/ROCm 加速栈传对应 GGML 开关，构建 Release，产物拷 exe 旁 bin/（C5/C6）。
 *   3. --llama：从 %TEMP%/lingshu/llama.cpp 的 git describe / CMakeLists 推断版本，
 *      结合 bin/ 产物存在性给版本/路径/构建状态；未安装明确报未安装不崩。
 *   4. --show 的 llama_run_config：基于装/未装状态给模型路径 + llama-server 启动参数建议。
 *
 * 约束：clone/构建只在 %TEMP%/lingshu 下进行，不污染仓库（C4/C6）；
 * 沙箱拒绝对 %TEMP%/lingshu 操作时按 AGENTS 提权——但本会话审批通道禁用，
 * 被拒即停止该步、记录证据并上报父会话，不换目录不降完整性。
 * C10：JSON 细节只在实现 TU；本头不包含 parser/json 头。
 * 运行期日志走 MES（常驻后端请求线程），错误一律经 error 出参返回，不抛异常。
 */
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "task/task_registry.h"

namespace lingshu {

/// GitHub release 资产（列出版本/tag/资产用）
struct LlamaReleaseAsset {
    std::string name;                ///< 资产文件名
    long long size = 0;              ///< 字节数（GitHub size 字段）
    std::string browser_download_url;///< 浏览器下载 URL
};

/// GitHub release 条目（版本/tag/资产）
struct LlamaRelease {
    std::string tag_name;            ///< tag（如 b12952）
    std::string name;                ///< release 名
    bool draft = false;              ///< 草稿
    bool prerelease = false;         ///< 预发布
    std::string published_at;        ///< 发布时间（ISO 8601）
    std::vector<LlamaReleaseAsset> assets;  ///< 资产列表
};

/// llama.cpp 安装状态（--llama 与 llama_run_config 共用）
struct LlamaInstallInfo {
    bool installed = false;          ///< %TEMP%/lingshu/llama.cpp 是否存在且为 git 工作区
    std::string version;             ///< 推断版本（git describe 或 CMakeLists 版本；失败为空）
    std::string version_source;      ///< 版本来源（git_describe / cmakelists / unknown）
    std::string source_dir;          ///< clone 源目录（UTF-8）
    std::string bin_dir;             ///< 活动后端产物目录（UTF-8，exe/bin/llama_<backend>）
    std::string backend;             ///< 活动后端目录名（cuda|rocm|vk|cpu；legacy 为旧 bin 平铺）
    bool built = false;              ///< bin_dir 下存在 llama-server 产物
    std::string build_note;          ///< 构建状态说明（人读）
};

/// 本机加速栈探测结果（ CUDA / ROCm / 未探测到用默认 CPU 构建）
enum class GpuStack {
    none,                            ///< 未探测到加速栈，走默认 CPU 构建
    cuda,                            ///< 探测到 CUDA 工具链
    rocm                             ///< 探测到 ROCm 工具链
};

/// llama.cpp 构建后端（C9：同一时间仅一个活动后端；多后端产物按子目录并存）
enum class LlamaBuildBackend {
    auto_detect,                     ///< 不指定：按本机加速栈自动探测
    cuda,                            ///< 强制 CUDA（GGML_CUDA=ON）
    rocm,                            ///< 强制 ROCm（GGML_HIP=ON）
    vulkan,                          ///< 强制 Vulkan（GGML_VULKAN=ON）
    cpu,                             ///< 强制 CPU（三个后端开关全 OFF）
};

/// 纯函数：把 config 值或约定 token 解析为构建后端；未知值一律回 auto_detect
LlamaBuildBackend resolve_llama_build_backend(const std::string& value);

/// 纯函数：后端对应的 config 值（auto|cuda|rocm|vk|cpu）
const char* llama_backend_config_value(LlamaBuildBackend backend);

/// 纯函数：后端对应的命令行 token（--cuda|--rocm|--vk|--cpu；auto 返回空串）
const char* llama_backend_token(LlamaBuildBackend backend);

/// 纯函数：后端对应的 bin 子目录名（cuda|rocm|vk|cpu；auto_detect 回退 cpu）
const char* llama_backend_dir_name(LlamaBuildBackend backend);

/// 纯函数：后端对应的独立 build 目录名（build_cuda|build_rocm|build_vk|build_cpu）
std::string llama_build_dir_name(LlamaBuildBackend backend);

/**
 * @brief 纯函数：cmake 后端开关（强制后端显式关闭其它后端，抑制 CMakeCache 旧值）
 * @details auto_detect 按 detected 保持原有口径：cuda 仅 -DGGML_CUDA=ON、rocm 仅
 *          -DGGML_HIP=ON、none 无开关；强制 cuda/rocm/vk/cpu 时显式给三个开关的 ON/OFF，
 *          缺依赖时由 cmake 自己报错，不自动回退。
 */
std::vector<std::string> cmake_args_for_backend(LlamaBuildBackend backend, GpuStack detected);

/// 纯函数：强制后端时有效 exe_exists 折算为 false（避免 bin 已有 CUDA 版时 --vk 误 skip）
bool effective_llama_exe_exists(bool exe_exists, LlamaBuildBackend backend);

/// --install llama 从 args 末尾剥离出的附加 token
struct LlamaInstallTokens {
    bool allow_update = false;                       ///< 命中 --update
    bool backend_explicit = false;                   ///< 命中四个后端开关之一
    LlamaBuildBackend backend = LlamaBuildBackend::auto_detect;  ///< 本次后端（未指定为 auto）
};

/**
 * @brief 纯函数：从 args 末尾循环剥离 --update 与后端 token
 * @details 重复、冲突、未知尾部 token 一律失败并给 error；剥离后 args 只剩位置操作数。
 *          非 llama 操作数带后端 token 由调用方 do_install 拒绝（退 2）。
 */
bool parse_llama_install_tokens(std::vector<std::string>& args,
                                LlamaInstallTokens& out, std::string& error);

/**
 * @brief 纯函数：解析 git 输出行（Receiving objects / Resolving deltas）为下载进度
 * @details 命中时填 bytes_received / files_total / files_done / percent，未知总量保持 -1；
 *          phase 由调用方按 clone|pull 赋值，source 由调用方填仓库 URL。
 */
bool parse_git_download_progress_line(const std::string& line, task::DownloadProgress& out);

/// --install llama 的结果
struct LlamaInstallResult {
    bool cloned = false;             ///< 本轮执行了 clone（已存在则 pull）
    bool pulled = false;             ///< 本轮执行了 pull
    bool built = false;              ///< 本轮 cmake 配置+构建成功
    bool already_installed = false;  ///< 无 --update 且 bin/ 已有产物，本轮零 git/cmake
    GpuStack gpu_stack = GpuStack::none;  ///< 本轮探测到的加速栈
    std::string source_dir;          ///< clone 源目录（UTF-8）
    std::string bin_dir;             ///< exe 旁 bin/ 目录（UTF-8）
    std::string version;             ///< 已装态版本（git describe / CMakeLists 推断）
    std::string version_source;      ///< 版本来源（git_describe / cmakelists / unknown）
    std::vector<std::string> copied_artifacts;  ///< 已拷贝到 bin/ 的产物文件名
    std::string git_log;             ///< clone/pull 摘要（人读）
    std::string build_log;           ///< cmake 构建摘要（人读）
};

/// --install llama 判定表的动作分类（纯函数决策结果）
enum class LlamaInstallAction {
    skip,              ///< 无 --update 且 bin/ 已有产物：零 git/cmake，返回已装
    build_local,       ///< 无 --update、bin/ 无产物、完整本地仓库：直接cmake 构建（不 pull）
    clean_clone_build, ///< 半截残目录（只有 .git 无 CMakeLists）：先清理再 clone 后构建
    clone_build,       ///< 仓库缺失：clone 后 cmake 构建
    pull_build,        ///< 带 --update 且仓库已存在（完整）：pull 更新后 cmake 构建
};

/**
 * @brief --search llama：查询 GitHub releases API
 * @param page_size 每页条数（1..100）
 * @param out releases 列表（按 GitHub 返回顺序）
 * @param rate_remaining 成功时写入 X-RateLimit-Remaining（-1 表示响应未给）
 * @param error 失败时写入人读原因（403 限速有专门措辞）；成功清空
 * @return true 且 HTTP 200 时 out 有效
 */
bool fetch_llama_releases(int page_size, std::vector<LlamaRelease>& out,
                          int& rate_remaining, std::string& error);

/**
 * @brief 解析 GitHub releases API 响应（纯函数，单测用录制样例覆盖）
 * @details 根须为数组；条目内 tag_name/name/assets 等字段缺失按空处理；
 *          HTTP 错误对象（含 message 字段但非数组）一律判失败。
 */
bool parse_llama_releases(const std::string& text, std::vector<LlamaRelease>& out);

/**
 * @brief GitHub API 错误响应的友好原因（403 限速专项措辞）
 * @param status HTTP 状态码
 * @param body 响应体（JSON 对象含 message 字段时取之）
 * @return 人读错误原因
 */
std::string github_error_message(int status, const std::string& body);

/**
 * @brief --install llama 判定表纯函数：给定产物存在性、更新开关与仓库状态定动作
 * @details 带 allow_update 时仓库存在（完整）走 pull+构建，半截残目录或缺失走清理或 clone 后构建；
 *          不带 allow_update 时 bin/ 已有产物直接跳过（零 git/cmake），否则：
 *          完整仓库直接用本地源码构建（不 pull），半截残目录清理重 clone，仓库缺失 clone。
 * @param exe_exists bin/ 下是否已有 llama-server 产物
 * @param allow_update 是否显式给了 --update（用户确认更新）
 * @param has_complete_checkout 源目录是否为完整工作区（.git + CMakeLists.txt）
 * @param source_exists 源目录是否已有 .git（含半截残目录）
 * @return 本轮应采取的动作
 */
LlamaInstallAction decide_llama_install(bool exe_exists, bool allow_update,
                                        bool has_complete_checkout, bool source_exists);

/**
 * @brief --install llama：按判定表执行 T1 GitClient clone/pull + cmake 构建 + 产物拷 bin/
 * @param exe_dir exe 目录（bin/ 落其下；clone/构建只在 %TEMP%/lingshu）
 * @param allow_update 是否显式给了 --update；为 true 时仓库存在则 pull 更新后构建
 * @param out 安装结果（已装态回填 already_installed 与版本信息）
 * @param error 失败时写入人读原因（含沙箱拒绝的提权提示）；成功清空
 * @param on_build 可选编译进度回调（T2：解析 cmake/ninja 的 [n/m] 后上报）；默认空
 * @param backend 本次构建后端（默认 auto_detect 自动探测；强制时显式关其它后端）
 * @param on_download 可选下载进度回调（T1 git 输出经 CloneOptions/PullOptions 上报后解析）；默认空
 * @return true 全部步骤成功
 */
bool install_llama(const std::filesystem::path& exe_dir, bool allow_update,
                   LlamaInstallResult& out, std::string& error,
                   const task::BuildProgressFn& on_build = {},
                   LlamaBuildBackend backend = LlamaBuildBackend::auto_detect,
                   const task::DownloadProgressFn& on_download = {});

/**
 * @brief --llama：推断当前 llama.cpp 安装信息（不访问网络、不改文件系统）
 * @param exe_dir exe 目录（bin/ 落其下）
 * @param out 安装信息；未安装时 installed=false 且 version 为空
 * @param backend_value config 的 llama_backend 值（auto|cuda|rocm|vk|cpu）；auto 时按
 *        旧平铺 bin/ 优先、再按 cuda/rocm/vk/cpu 子目录顺序定位活动后端
 */
void inspect_llama(const std::filesystem::path& exe_dir, LlamaInstallInfo& out,
                   const std::string& backend_value);

/// 两参重载：等价于 backend_value="auto"（既有调用方与测试不变）
void inspect_llama(const std::filesystem::path& exe_dir, LlamaInstallInfo& out);

/**
 * @brief 版本推断纯函数：解析 git describe 输出（纯函数，单测覆盖）
 * @details 支持 "b12952"、"b12952-3-gabc1234"、"v0.0.1-2-gdeadbee"、"b12952-dirty"；
 *          空输入返回空串。
 */
std::string parse_git_describe_version(const std::string& describe_output);

/**
 * @brief --show 的 llama_run_config：基于安装状态生成占位运行配置
 * @param model_dir_utf8 模型目录（UTF-8，来自 --show 的本地解析）
 * @param info 当前 llama.cpp 安装信息
 * @return JSON 文本（llama_run_config 对象，字段 status/version/exe/model/note；
 *         用户裁定：当前阶段不支持模型运行，不再输出启动参数建议）
 */
std::string make_llama_run_config(const std::string& model_dir_utf8,
                                  const LlamaInstallInfo& info);

/// clone 源目录（%TEMP%/lingshu/llama.cpp，UTF-8）；纯函数便于单测钉住 C6 口径
std::string llama_source_dir_utf8();

/**
 * @brief 判定源目录是否为完整工作区（同时有 .git 与 CMakeLists.txt）
 * @details 纯函数，只读文件系统不访问网络；完整工作区可跳过 pull 直接进 cmake 构建。
 *          只有 .git 骨架无 CMakeLists.txt 属半截残目录，调用方应先清理再 clone。
 */
bool has_complete_checkout(const std::filesystem::path& source_dir);

/**
 * @brief 加速栈探测的注入式纯函数：按给定的可执行文件存在性与环境变量判定
 * @param has_nvcc 是否在 PATH 找到 nvcc
 * @param has_nvidia_smi 是否在 PATH 找到 nvidia-smi
 * @param cuda_path CUDA_PATH 环境变量（非空视为设置了 CUDA 目录）
 * @param has_rocminfo 是否在 PATH 找到 rocminfo
 * @param has_hipcc 是否在 PATH 找到 hipcc
 * @return cuda 优先于 rocm；两者都没有返回 none（默认 CPU 构建）
 */
GpuStack gpu_stack_from_signals(bool has_nvcc, bool has_nvidia_smi,
                                const std::string& cuda_path,
                                bool has_rocminfo, bool has_hipcc);

/**
 * @brief 探测本机加速栈（查 PATH 上的 nvcc/nvidia-smi/rocminfo/hipcc 与 CUDA_PATH）
 * @details 不访问网络、不改文件系统；CUDA 优先于 ROCm，均无返回 none。
 */
GpuStack detect_gpu_stack();

/**
 * @brief build/ 下待拷进 bin/ 的产物清单（纯函数：只扫文件系统，不执行进程）
 * @details 依次尝试 VS 多配置口径 `build/bin/Release`、旧口径 `build/Release` 与
 *          `build/bin`、`build` 根，取第一个真正含 llama-server 可执行文件的目录：
 *          - executables：`llama-server*.exe` / `llama-server`（按文件名排序，保证可复现）
 *          - runtime_dlls：同目录下 llama-server 真正依赖的 DLL——`llama*.dll`、
 *            `ggml*.dll`（含 ggml-cpu/ggml-vulkan/ggml-cuda 等变体）、`mtmd*.dll`。
 *            不含 llava* 等与本可执行文件无关的其它工具 DLL。
 *          - output_dir：命中的输出目录（未命中为空）
 *          缺陷修复背景：旧实现只拷 exe，导致 bin/llama-server.exe 因缺
 *          ggml/llama/mtmd DLL 一启动即 0xC0000135（STATUS_DLL_NOT_FOUND）。
 */
struct LlamaBinArtifacts {
    std::vector<std::filesystem::path> executables;   ///< llama-server 可执行文件
    std::vector<std::filesystem::path> runtime_dlls;  ///< 同目录的 llama/ggml/mtmd DLL
    std::filesystem::path output_dir;                 ///< 命中的构建输出目录
};
LlamaBinArtifacts collect_bin_artifacts(const std::filesystem::path& build_dir);

/**
 * @brief 收集 MSVC 运行库 DLL（可选步骤：取不到不算失败）
 * @details 先看 seed_dir 内是否已有 msvcp140 系 / vcruntime140 系 DLL（部分生成器会就地放一份），
 *          再看环境变量 VCToolsRedistDir / VCToolsInstallDir 对应的 redist 目录，最后解析
 *          PATH 环境变量：逐个 PATH 目录只取其直接子项，MSVC 工具链目录
 *          （VC\Tools\MSVC\<ver>\bin\Hostx64\x64 等）命中优先，其它 PATH 目录命中作替补。
 *          redist 环境变量只在 VS 开发者命令行里才存在，普通双击启动的灵枢只能靠 PATH。
 *          绝不去系统目录（System32 及其同级系统目录）拷 DLL——那是系统资产，拷进 bin/
 *          反而污染；该排除由 is_system_dll_dir 在并入结果前强制实施。
 * @param seed_dir 构建输出目录（同目录已有就一并收）
 * @return 找到的运行库 DLL 路径（可能为空）
 */
std::vector<std::filesystem::path> collect_vc_runtime_dlls(
    const std::filesystem::path& seed_dir);

/**
 * @brief 判定某目录是否为 Windows 系统目录（系统资产，禁止从中拷 DLL）
 * @details PATH 上若没有 MSVC 工具链目录，替补桶会把 PATH 里所有命中 VC 运行库名的
 *          目录都收进来；本机侥幸被工具链桶挡在前面，目标机则可能把 System32 那批
 *          系统 DLL 拷进 bin/。故在并入结果前统一做本判定：目录等于 system_root，
 *          或位于 system_root 之下（System32 / SysWOW64 / WinSxS / Wbem /
 *          WindowsPowerShell 等全部覆盖）即判为系统目录。比较前用
 *          weakly_canonical 规范化并转小写（Windows 路径大小写不敏感，且短名、
 *          相对段、尾部分隔符差异都要抹平）。
 * @param dir 待判定目录
 * @param system_root 系统根目录（调用方传 %SystemRoot%；测试可传造假目录）
 * @return 是系统目录返回 true；参数为空或无法规范化返回 false（宁放行不误杀）
 */
bool is_system_dll_dir(const std::filesystem::path& dir,
                       const std::filesystem::path& system_root);

/**
 * @brief bin/ 下缺失的 llama-server 运行必需 DLL 名（用于 build_note 提示）
 * @details 必需集合：ggml-base.dll / ggml.dll / llama-common.dll / llama.dll / mtmd.dll
 *          （大小写不敏感）。未安装（bin/ 无 exe）时返回必需集合本身，调用方按需过滤。
 */
std::vector<std::string> missing_required_runtime_dlls(
    const std::filesystem::path& bin_dir);

} // namespace lingshu
