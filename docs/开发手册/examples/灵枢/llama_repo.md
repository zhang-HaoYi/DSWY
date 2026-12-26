# examples / 灵枢 · llama_repo —— llama.cpp 仓库链路分册

> **定位**：`--search llama` / `--install llama` / `--llama` / `--show` 的 llama_run_config 走本链路：GitHub releases 查询、llama.cpp clone/构建、版本与构建状态推断。
> 模块文件：`examples/灵枢/src/llama_repo/llama_repo_client.h/.cpp`
> 职责：releases 查询与解析；安装判定表（纯函数）；clone/pull + cmake 构建 + GPU 开关；版本推断。
> 交叉：反哺库 [comm::git 手册](../../communication/git/git_client.md)、[comm::llama 手册](../../communication/llama/llama_server.md)；命令路由 [commands.md](./commands.md)。

## 目录

- [1 GitHub releases 查询](#1-github-releases-查询)
- [2 安装判定表](#2-安装判定表)
- [3 构建与 GPU 开关](#3-构建与-gpu-开关)
- [4 信息展示与运行配置](#4-信息展示与运行配置)
- [5 测试与易错点](#5-测试与易错点)

## 1 GitHub releases 查询

- 端点：GET `https://api.github.com/repos/ggml-org/llama.cpp/releases?per_page=N`（1..100），匿名可查（X-RateLimit-Limit=60/小时）。
- `fetch_llama_releases(page_size, out, rate_remaining, error)`：403/429 限速转人读原因（含 X-RateLimit 说明、响应 message 字段、稍后重试或配置 token 建议），不崩。
- `parse_llama_releases(text, out)`：纯函数（录制样例单测覆盖）；根须为数组，条目字段缺失按空处理，HTTP 错误对象（含 message 但非数组）判失败。
- `github_error_message(status, body)`：友好错误原因（403 限速专项措辞）。
- **实测坑**：本链路专用取回不发 `Connection: close`——带该头时 GitHub 改走 chunked，且 Windows schannel 报 missing close_notify 提前断开，终止块丢失导致「分帧被截断」；不发时按 Content-Length 定长读或完整 chunked 解码即可。此坑只影响 GitHub 通道，魔搭链路 fetch_body 不动。

## 2 安装判定表

判定入口为纯函数 `decide_llama_install(exe_exists, allow_update, has_complete_checkout, source_exists)`；源目录 `%TEMP%/lingshu/llama.cpp`（C6，T1 GitClient argv 化 clone/pull），产物 exe/bin/llama_<backend>/（C5/C9）。完整工作区判定 `has_complete_checkout`：同时有 `.git` 与 `CMakeLists.txt`；只有 `.git` 属半截残目录。

C9 强制后端时 `effective_llama_exe_exists(exe_exists, backend)` 把有效 exe_exists 折算为 false（避免 bin 已有 CUDA 版时 `--vk` 误 skip），因此不带 `--update` 的强制后端走 `build_local`/`clone_build`（不 pull）；带 `--update` 一律走 `pull_build`/`clone_build`。auto 后端兼容旧平铺 `bin/llama-server.exe` 的 skip 判定。

| 条件 | 动作（LlamaInstallAction） |
|------|---------------------------|
| 带 `--update`，仓库完整 | `pull_build`：pull 更新后 cmake 构建 |
| 带 `--update`，仓库缺失 | `clone_build` |
| 带 `--update`，半截残目录 | `clean_clone_build`：清理后 clone 再构建 |
| 不带 `--update`，bin/ 已有 llama-server | `skip`：零 git/cmake，直接返回已安装状态（含版本） |
| 不带 `--update`，bin/ 无产物，完整仓库 | `build_local`：本地源码直接构建（不 pull） |
| 不带 `--update`，bin/ 无产物，半截残目录 | `clean_clone_build` |
| 不带 `--update`，bin/ 无产物，仓库缺失 | `clone_build` |

## 3 构建与 GPU 开关

- 配置：`cmake -S <源> -B <源>/build -DCMAKE_BUILD_TYPE=Release` + 加速栈开关；构建：`cmake --build --config Release --target llama-server`。
- **后端枚举与解析**：`LlamaBuildBackend{auto_detect,cuda,rocm,vulkan,cpu}`；`resolve_llama_build_backend(value)` 把 config 值 `auto/cuda/rocm/vk/cpu` 映射为枚举（未知值回 auto_detect）；`parse_llama_install_tokens(args, out, error)` 从 args 末尾循环剥离 `--update` 与四个后端 token，重复/冲突/未知尾部 token 返回 false（do_install 映射退 2）。
- **GPU 开关纯函数** `cmake_args_for_backend(backend, detected)`（强制后端显式给三个开关 ON/OFF 抑制 CMakeCache 旧值，缺依赖由 cmake 报错不自动回退）：
  - `auto_detect` + `GpuStack::cuda` → 仅 `-DGGML_CUDA=ON`（回归口径，不加 OFF）；+ `rocm` → 仅 `-DGGML_HIP=ON`；+ `none` → 无开关。
  - `cuda` → `-DGGML_CUDA=ON -DGGML_HIP=OFF -DGGML_VULKAN=OFF`。
  - `rocm` → `-DGGML_HIP=ON -DGGML_CUDA=OFF -DGGML_VULKAN=OFF`。
  - `vulkan` → `-DGGML_VULKAN=ON -DGGML_CUDA=OFF -DGGML_HIP=OFF`（选项名依据 llama.cpp `docs/build.md` 的 `-DGGML_VULKAN=ON` 用法）。
  - `cpu` → 三个全 OFF。
  - `detect_gpu_stack()` 探测本机加速栈（PATH 上 nvcc / nvidia-smi / rocminfo / hipcc 与 `CUDA_PATH`，CUDA 优先；注入式纯函数 `gpu_stack_from_signals` 供单测）只用于 auto 后端。
- **多后端并存（C9）**：同一时间仅一个活动后端；每个后端独立 build 目录 `<源>/build_cuda|build_rocm|build_vk|build_cpu`（纯函数 `llama_build_dir_name`），产物落 `bin/llama_cuda|llama_rocm|llama_vk|llama_cpu/`（纯函数 `llama_backend_dir_name`）；`--run`/`--show` 按 config 的 `llama_backend` 定位活动后端产物，auto 时旧平铺 bin 优先、再按固定顺序找子目录。
- **T1 反哺（clone/pull 进度）**：clone/pull 挂 `CloneOptions::on_progress` / `PullOptions::on_progress`；git 默认仅在 stderr 为 TTY 时输出进度，ProcessPipe 重定向为非 TTY 管道，故 `make_clone_argv` / `make_pull_argv` 在有进度回调时强制追加 `--progress`，进度行经 stderr 回调逐块上报。`parse_git_download_progress_line` 解析 `Receiving objects` / `Resolving deltas` 行填 `task.download`（phase=clone|pull，files/percent/bytes_received，总字节未知 -1），经 do_install 的 TaskProgressFn 上报到 GET /api/task。
- 产物拷贝（`install_llama` 拷贝块）：`collect_bin_artifacts(source_dir / "build_<backend>")` 按 `build/bin/Release` → `build/Release` → `build/bin` → build 根顺序取首个含 llama-server 可执行文件的目录，随后待拷清单 = 该目录的 exe（`is_server_executable_name`）+ 同目录运行时 DLL（`llama*`/`ggml*`/`mtmd*`，含 `llama-server-impl.dll`）+ `collect_vc_runtime_dlls(output_dir)` 的可选 VC 运行库（来源三档：构建输出目录就地的那份 → `VCToolsRedistDir`/`VCToolsInstallDir` 的 redist 树 → 解析 PATH 各目录的直接子项，其中 `VC\Tools\MSVC\<ver>\bin\Hostx64\x64` 一类工具链目录命中优先、其它 PATH 目录命中作替补；**绝不取 System32**）；按小写目标文件名去重（同名只拷一次，保留先出现的：exe > 构建树 DLL > VC 运行库），逐个 `cmake -E copy_if_different` 到 exe 旁 `bin/`，成功项记入 `copied_artifacts`。PATH 这一档是必需的兜底：`VCToolsRedistDir`/`VCToolsInstallDir` 只在 VS 开发者命令行里存在，普通双击启动灵枢时两者皆空，实测会一项 VC 运行库都拷不到。
- 缺 DLL 的两级处理：构建树未产出运行时 DLL 时只在 `build_log` 追加告警（提示 `--update` 重编）；拷完 `bin/` 仍缺必需运行库（`missing_required_runtime_dlls` 的 ggml-base/ggml/llama-common/llama/mtmd 五项）时同样只告警不判失败（可装 VC++ 运行库后重试）。`inspect_llama` 的缺失运行库提示仅在 exe 已存在时给出（`out.built` 为真才查），避免把未安装误报成缺 DLL。
- 沙箱拒绝 %TEMP%/lingshu 操作：按 AGENTS 提权；实现报明确错误停步上报，不换目录不降完整性。

## 4 信息展示与运行配置

- `inspect_llama(exe_dir, out, backend_value = "auto")`（两参重载等价 auto）：按 config 的 `llama_backend` 定位活动后端产物目录，`LlamaInstallInfo.backend` 记活动后端目录名；不访问网络不改文件系统；未安装 installed=false；已装从 `git describe --tags --always` 推断版本（`parse_git_describe_version` 支持 `b12952`、`b12952-3-gabc1234`、`v0.0.1-2-gdeadbee`、`b12952-dirty`；回退 CMakeLists VERSION），bin/ 产物存在性判 built。
- `make_llama_run_config(model_dir_utf8, info)`：`llama_run_config` JSON——
  - not_installed：note 提示先执行 --install llama；
  - source_only：note 为「当前阶段不支持模型运行，运行配置接口占位；llama-server 尚未构建，exe 路径为空，可先执行 --install llama 产出 bin/llama-server」；
  - built：version / exe（bin/ 下 llama-server 路径）/ model / note 为「当前阶段不支持模型运行，运行配置接口占位；exe 路径供后续阶段参考」。
  - 用户裁定：当前阶段不支持模型运行，不输出启动参数建议（suggested_args 已删，字段口径为 status/version/exe/model/note）。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_llama_repo.cpp`：GitHub releases 响应解析（录制样例）/ 403 友好报错 / 版本推断 / 装/未装状态判定 / llama_run_config 生成 / 判定表全分支 / 后端枚举与映射 / cmake 开关（auto 回归 + 四强制后端 OFF 抑制）/ token 剥离互斥 / 强制后端不 skip / git 进度解析 / ggml-vulkan.dll 被 ggml* 收录。
- 构建目标名 `llama-server`（llama.cpp 侧 target），不是本示例的 `ling_shu`。
- `--update` 不新增启动模式（附加限定参数，见 [cli.md](./cli.md)）；带 `--update` 时半截残目录同样走清理后 clone。
- 版本推断失败为空串、version_source=unknown；`--llama` 未安装是明确报错不是崩溃（顶层 catch 兜底退 3 的防线不依赖本模块）。
