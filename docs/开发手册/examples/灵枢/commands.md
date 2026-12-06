# examples / 灵枢 · commands —— 后端命令路由与模型清单分册

> **定位**：/api/command 的后端六命令路由（#3-#8 本地部分），加模型目录两层扫描与快照增量缓存（T9）。
> 模块文件：`examples/灵枢/src/commands/command_router.h/.cpp`、`search_cache.h/.cpp`、`model_inventory.h/.cpp`、`model_cache.h/.cpp`
> 职责：命令分发与 data JSON 组装；--search 结果缓存；模型目录扫描；常驻侧缓存与定期增量扫描。
> 交叉：魔搭链路 [model_scope.md](./model_scope.md)、llama 链路 [llama_repo.md](./llama_repo.md)、常驻侧 [server.md](./server.md)。

## 目录

- [1 command_router](#1-command_router)
- [2 model_inventory（两层扫描）](#2-model_inventory两层扫描)
- [3 model_cache（快照增量扫描）](#3-model_cache快照增量扫描)
- [4 测试与易错点](#4-测试与易错点)

## 1 command_router

`route_command(cmd, args, exe_dir, cache = nullptr)` → `CommandResult{code, data, error}`（code==0 时 data 为 JSON 文本，code>=1 业务失败透传退出码）：

| cmd | 行为 | data 关键字段 |
|-----|------|--------------|
| `list` | 列已安装模型；常驻后端（cache 非空）读缓存，直连场景现扫现答；目录不存在 = 空列表不算错 | models[] / kinds[]（one_level/two_level）/ models_dir / from_cache（仅缓存路径为 true） |
| `set` | k=v 对写 config（键白名单见 [config.md](./config.md)；models 别名在展示层同样归一） | written[] / config |
| `llama` | llama.cpp 安装信息（版本/路径/构建状态，[llama_repo.md](./llama_repo.md)） | installed / version / built / … |
| `search` | 模型名走魔搭；字面量 llama 走 GitHub releases（[model_scope.md](./model_scope.md) / [llama_repo.md](./llama_repo.md)）。结果按关键字缓存到 `%TEMP%/lingshu/search/<关键字>/result.json`，命中直接返回不联网；带 `--force` 绕过缓存强刷（T3） | 分支各自字段；魔搭 `models[].size`、`releases[].assets[].size`（人读排版另见大小列） |
| `install` | 模型下载（0.4 三层策略 + 两层落盘，失败回滚）；llama 按判定表 clone/构建 | copied / path / … |
| `show` | 本地详情 + llama_run_config；定位口径：先按安装落盘口径拼两层或裸名单层路径，裸名再回退扫两层找模型段命中 | files / detail / llama_run_config |

## 2 model_inventory（两层扫描）

扫描口径（T9，LM Studio / 魔搭落盘全口径兼容）：

| 形态 | 识别规则 | 展示名 |
|------|---------|--------|
| 一层目录 | 根下目录内含 `.gguf` 等模型文件即一个模型（灵枢旧单层安装落盘） | 目录名 |
| 两层目录 | 根下目录全是子目录时下探一层，各子目录内含 `.gguf` 即一个模型 | `发布者/模型` 复合名 |

- 模型文件判定：扩展名 `.gguf`（大小写不敏感）；含模型文件的目录即模型终态。
- 层数防呆：最多下探两层，不递归更深，防循环扫描。
- 快照条目 `DirSnapshotEntry`：路径（UTF-8）+ mtime（epoch 秒，取不到为 0）+ 直接子项数。
- API：`is_model_file_name`（.gguf 判定）、`scan_installed_models`（产出按展示名排序的清单）、`take_dir_snapshot`（根 + 一层 + 二层快照，各记 mtime + child_count；level2 下探修复 level2 内部文件增删跨周期不可见的增量盲区）、`snapshots_equal`（顺序不敏感比对纯函数）。

## 3 model_cache（快照增量扫描）

`ModelCache`（后端常驻侧，互斥锁保护）：

| API | 行为 |
|-----|------|
| `start(models_dir_utf8)` | 设定扫描根并立即首扫（调用时 HTTP 未在跑） |
| `refresh()` | 一次增量扫描步：快照比对，无变动跳过重扫，有变动重建清单；返回是否有变动 |
| `list()` | 读缓存清单（未初始化退化为现扫现答，T9 兜底） |
| `shutdown()` | 干净收线（本类无自有线程，线程属 role_server 侧，退出 join 不拦优雅停机） |

扫描周期：常量 30s（`examples/灵枢/src/roles/role_server.cpp` 的 `k_model_scan_interval`）；扫描线程每 100ms 检查一次退出位，避免 30s 粒度拖慢停机。

## 4 测试与易错点

- 覆盖钉在 `tests/ling_shu/test_lingshu_inventory.cpp`（一层/两层形态、层数防呆、.gguf 判定、快照比对、增量 refresh、并发最小验证）与 `tests/ling_shu/test_lingshu_model_scope.cpp`（install 路径解析）。
- C10：model_inventory 头不包含 parser/json 头，JSON 组装在 command_router 侧完成。
- 易错点：`from_cache` 字段只在常驻后端缓存路径的 data 里出现；两层扫描以「目录内是否含 .gguf」定终态，不是看目录深度数字。
