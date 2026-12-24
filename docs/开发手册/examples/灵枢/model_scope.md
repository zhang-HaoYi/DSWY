# examples / 灵枢 · model_scope —— 魔搭搜索与下载分册

> **定位**：魔搭（ModelScope）免鉴权公开 API 的纯 C++ 客户端，与下载完整性三层策略（方案 0.4）。
> 模块文件：`examples/灵枢/src/model_scope/model_scope_client.h/.cpp`、`http_fetch.h/.cpp`、`chunked_decode.h`、`sha256.h/.cpp`、`model_variants.h`（T10C 量化变体纯逻辑）
> 职责：搜索 / 详情 / 文件清单 / 下载；chunked 应用侧解码；SHA-256 完整性复核。
> 交叉：命令路由 [commands.md](./commands.md)；人读排版 [roles.md](./roles.md)。

## 目录

- [1 实测端点与样例](#1-实测端点与样例)
- [2 下载完整性三层策略（方案 0.4）](#2-下载完整性三层策略方案-04)
- [3 下载进度上报（T4）](#3-下载进度上报t4)
- [4 安装落盘口径](#4-安装落盘口径)
- [5 测试与易错点](#5-测试与易错点)

## 1 实测端点与样例

（2026-12-03 实测，全程免鉴权，无 python 运行时依赖）

| 用途 | 方法与路径 | 响应特征 |
|------|-----------|----------|
| 搜索 | PUT /api/v1/dolphin/models | 200，chunked，正文约 20KB；命中在 Data.Model.Models[]，总数在 Data.Model.TotalCount；存储大小取条目 StorageSize 字段（缺失时 --search 走详情接口补齐） |
| 详情 | GET /api/v1/models/{namespace}/{name} | 200，chunked；字段在 Data（Path/Name/ChineseName/License/Downloads/StorageSize/Description） |
| 文件清单 | GET /api/v1/models/{ns}/{name}/repo/files?Revision=master&Root= | 200，chunked；条目在 Data.Files[]（Path/Size/Sha256/Type），Type=blob 为文件、tree 为目录 |
| 小文件下载 | GET /models/{ns}/{name}/resolve/master/{path} | 200 直出，带 Content-Length |
| LFS 文件下载 | 同上 | 302 到 cdn-lfs-cn-*.modelscope.cn 签名 URL，匿名可用；应用侧追重定向后落盘 |

搜索请求体样例：`{"PageSize":2,"PageNumber":1,"SortBy":"Default","Target":"","SingleCriterion":[],"Name":"Qwen2.5-0.5B-Instruct"}`。

核心 API（model_scope_client.h）：

| API | 说明 |
|-----|------|
| `list_repo_files(repo_id, out, error)` | 文件清单；repo_id 形态 `命名空间/名称` |
| `fetch_detail(repo_id, out, error)` | 远端详情 |
| `model_dir_name(repo_id)`（static） | 仓库 id → 安装目录相对路径（T9 两层口径：`org/name` 保持一层发布者一层模型，与 LM Studio 落盘同构；推翻旧单层下划线口径） |
| `resolve_install_dir(models_dir_utf8, repo_id, …)`（static） | 在 models_dir 下拼两层 发布者/模型 目录并校验合法性 |
| `is_full_repo_id(repo_id)`（static） | 不含斜杠视为裸名，需搜索取首条补全命名空间 |
| `download_to_file(url, save_path, expected_sha256_hex, stats, error, on_progress)`（static） | 透传 `http_fetch.h` 的三层策略下载与字节进度回调；`on_progress` 默认空，既有调用不变 |

## 2 下载完整性三层策略（方案 0.4）

矛盾点背景：库 `http_client` 只按 Content-Length 读、只读首个 4096 缓冲，chunked 响应根本下不完整——**库缺陷本体不修**，规避全部落在灵枢应用层：

1. **首选流式下载**：库 `http_client::download(url, path, progress)`（数据集图像批量下载先例）；3xx 由应用侧追重定向（库不跟随）。
2. **chunked 应用侧解码**：响应头含 `Transfer-Encoding: chunked`（或无 Content-Length）时，按 `chunked_decode.h` 增量状态机解码后落盘——不改库、不改网关。
3. **完整性断言**：带 Content-Length 时落盘字节数须精确相等；chunked 路径断言解码累计自洽且 >0；魔搭给 Sha256 字段时用 `sha256.cpp` 逐文件哈希复核。任一步失败删残文件并报错，绝不静默交付截断文件。

## 3 下载进度上报（T4）

`--install <model>` 的进度经 `http_fetch.h` 的 `DownloadBytesFn` 透传，在 `command_router.cpp` 模型安装循环中由 `make_model_download_progress` 汇总为 `task::DownloadProgress`，经 `TaskProgressFn` 写入 `GET /api/task` 的 `download` 字段；与 `--install llama` 的 clone/pull 同构（C6）。

| 阶段 | 触发点 | 字段口径 |
|------|--------|----------|
| resolve | 仓库清单与变体合法性校验通过后、进入下载循环前 | `phase=resolve`，`source=repo_id`；清单未知时 `files_total`/`files_done`/`bytes_received`/`bytes_total`/`percent` 均为 -1；非法或不存在变体不写进度 |
| fetch | 每文件起下载与库字节回调 | `files_total`=清单文件数，`files_done`=已完成文件数，`current_file`=仓库相对路径，`bytes_total`=RepoFile.size 汇总（全为 0 记 -1），`bytes_received`=已完成字节+当前已收字节，`percent`=按 0..100 钳制（总量未知 -1），`redirects`=累计重定向次数 |
| verify | 单文件落盘/哈希复核与安装收尾 | `files_done` 递增；所有带期望哈希的文件均复核通过时 `hash_verified=true` |

底层 `DownloadBytesFn(received, total, redirects)` 口径：

| 响应情形 | bytes_received | bytes_total |
|----------|----------------|-------------|
| 重定向多跳 | 跨跳累加（单跳内取库回调最大值，3xx 跳通常为 0） | 取最后一跳的 Content-Length，缺则 -1 |
| chunked / 无 Content-Length | 前置回调报原始分帧字节；chunked 解码后就位净荷再回调一次，使最终值与 `stats.written_bytes` 一致 | -1；汇总层仍可用 `RepoFile.size` 推导总量 |

未知总量一律写 -1（不写 0）；前端据此显示占位。

## 4 安装落盘口径

- 落盘：`models_dir/<发布者>/<模型名>/<仓库相对路径>`（两层，与 LM Studio 同构）。
- 安装清单过滤（`filter_install_files`，质量轮挂账修复）：仅装 `.gguf` 文件（大小写不敏感，全部量化变体）与仓库根级 1MB 内元数据小文件（config.json/README.md/LICENSE/tokenizer 配置等）；其余（深层重复 LICENSE、无关 md、杂项、超阈值根级文件）跳过，result 的 skipped/skipped_count 回传清单，人读排版显示「已跳过 N 个非模型文件」。
- 量化变体口径（T10C，`model_variants.h`）：同一发布者/同一仓库的所有 `.gguf` 视为同一模型的量化变体（Q4_K_M / Q4_0 / Q8_0 / F16 / 全量等），`ModelVariant` 保留魔搭原始 `path`/`size`，`quant_tag_from_path` 长标签优先解析展示标签（未标精度归「全量」，F16/FP16/BF16/F32/FP32 展示为「全量 <精度>」）；`variants_from_files` 仅收 `.gguf` 且按体积升序、未知体积排末尾，拒绝路径穿越。
- 按变体下载（T10C）：`install <repo_id> <variant_path>` 在 `filter_install_files` 之后经 `narrow_install_variant` 收窄到该 `.gguf` + 根级 1MB 内元数据小文件，其余 `.gguf` 追加进 skipped；非法或仓库中不存在明确报错且不进入下载/进度流程（resolve 进度在校验通过后才发出）；不传第二参数保持下载全部变体。
- 变体清单缓存（C6）：`variants` 命令按 `%TEMP%/lingshu/variants/<search_cache_key(repo_id)>.json` 复用 `search_cache_read/write` 落盘，命中 0 网络，缓存损坏按 miss 重取；搜索页状态按 repo_id 再缓存一层。
- 回滚：install 失败时回滚本轮已写文件与空目录。
- `--install` 裸名先搜索取首条补全命名空间再落盘。

## 5 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_model_scope.cpp`：chunked 解码正确性与截断断言删残（0.4）/ SHA-256 已知向量 / 搜索清单详情响应解析（录制样例 fixture）/ install 路径解析 / 下载进度回调（本地回环录播重定向累加、chunked 后置净荷、缺 Content-Length、多文件汇总与越界容错）；量化变体与下载集合收窄另钉在 `tests/ling_shu/test_lingshu_variants.cpp`（CTest `test_lingshu_variants`）。
- 易错点：GitHub 通道与魔搭通道的取回策略不同——GitHub 专用取回**不发 Connection: close**（发则 GitHub 改 chunked 且 schannel 报 missing close_notify 截断）；魔搭链路 fetch_body 不动该口径。
- 网络库依赖：本模块链 `mylib_network`（http_client）；`mylib_network` 目标未定义时 `test_lingshu_model_scope` 整体跳过构建（告警不判失败）。
