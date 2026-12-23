# examples / 灵枢 · task —— 后端任务登记表与 /api/task 分册

> 定位：后端进程内任务基础设施（T2）：install 异步投递并立即返回 task_id、同指令去重、GET /api/task 只读实时快照、running_models 现算、llama 与 model 下载统一 download 字段与 llama 编译进度单独 build 字段。
> 模块文件：examples/灵枢/src/task/task_registry.h/.cpp、examples/灵枢/src/roles/role_server.cpp（端点接线）、examples/灵枢/src/v1/v1_runtime.h/.cpp（运行模型现算访问器）
> 职责：任务登记与去重投递；只读快照序列化；完成态滚动保留；取消位与在途收口；进度字段映射；401/405/前缀守卫纯函数。
> 交叉：命令路由 [commands.md](./commands.md)、端点面 [server.md](./server.md)、llama 链路 [llama_repo.md](./llama_repo.md)、v1 运行时 [v1_api.md](./v1_api.md)。

## 目录

- [1 最小开始](#1-最小开始)
- [2 数据结构与 JSON schema](#2-数据结构与-json-schema)
- [3 去重与滚动保留](#3-去重与滚动保留)
- [4 GET /api/task](#4-get-apitask)
- [5 install 异步投递](#5-install-异步投递)
- [6 进度字段映射](#6-进度字段映射)
- [7 测试与易错点](#7-测试与易错点)

## 1 最小开始

先起后端，再投递一次 install，随后轮询 task（Bearer 令牌从 exe 旁 lingshu.ctl 读取）：

```bash
build/bin/Release/灵枢/ling_shu.exe --server
# 另开终端：install 立即返回 task_id，不再同步等待 clone/build
curl -X POST http://127.0.0.1:8765/api/command ^
  -H "Authorization: Bearer <ctl token>" -H "Content-Type: application/json" ^
  -d "{\"cmd\":\"install\",\"args\":[\"llama\"]}"
# {"code":0,"data":{"task_id":"task-..."}}

curl http://127.0.0.1:8765/api/task -H "Authorization: Bearer <ctl token>"
# {"code":0,"data":{"generated_at":"...","running_models":[...],"tasks":[...]}}
```

单测（源文件 examples/灵枢/src/task，tests/ling_shu/ 注册 CTest）：用 cmake 的 --build 子命令编译 test_lingshu_task_api 目标，再用 ctest 以正则 ^test_lingshu_task_api$ 过滤运行；预期 12 个用例全 Passed、退出码 0，GET 多次不改变任务集合。

## 2 数据结构与 JSON schema

| 类型 | 字段 | 说明 |
|------|------|------|
| TaskJob | task_id / kind / target / state / created_at / updated_at / error / download / build / result | shared_ptr + mutex；字段由任务线程写，GET 只读快照 |
| JobState | queued / running / succeeded / failed / canceled | 终态三种：succeeded / failed / canceled |
| DownloadProgress | phase / source / files_total / files_done / bytes_received / bytes_total / percent / current_file / redirects / hash_verified | llama clone/pull 与模型下载共用（C6）；未知总量用 -1 |
| BuildProgress | phase / step / step_total / percent / last_line / gpu_stack / idle_ms | llama cmake/ninja 编译进度单独字段（C6） |
| LiveModelView | model / state / port / pid / run_token / last_access_at / idle_seconds | 由 V1Runtime::loaded_ 现算，不缓存、不合并 ModelCache |

响应 JSON（蛇形字段名，未知总量 -1）：

```json
{
  "code": 0,
  "data": {
    "generated_at": "2026-12-22T12:00:00Z",
    "running_models": [
      {"model":"发布者/模型","state":"running","port":8081,"pid":1234,
       "run_token":"run-...","last_access_at":"2026-12-22T11:59:00Z","idle_seconds":60}
    ],
    "tasks": [
      {"task_id":"task-...","kind":"install","target":"llama","state":"running",
       "created_at":"...","updated_at":"...","error":"",
       "download":{"phase":"clone","source":"...","files_total":-1,"files_done":-1,
                   "bytes_received":-1,"bytes_total":-1,"percent":-1,
                   "current_file":"","redirects":0,"hash_verified":false},
       "build":{"phase":"build","step":12,"step_total":100,"percent":12,
                "last_line":"[12/100] Building CXX object ...","gpu_stack":"cuda","idle_ms":0},
       "result":""}
    ]
  }
}
```

download.phase 覆盖 llama 的 clone / pull 与模型的 resolve / fetch / verify；build.phase 覆盖 configure / build / done。

## 3 去重与滚动保留

| 机制 | 口径 |
|------|------|
| 去重键 | normalize_task_key(cmd, args) = cmd + 逐参数去首尾空白后以 0x1f 拼接；--update 参与键计算 |
| 去重命中 | 命中 queued/running 或保留期内的同任务 → 返回原 task_id，created=false，runner 不重复执行（C4） |
| 读不删 | task_views() 只加锁复制字段，绝不 erase（C3）；running_models 每次从 loaded_ 现算，不缓存 |
| 滚动保留 | 完成态保留 30 分钟或最近 64 个；清理只在 submit 新任务或 shutdown 时做，不在 GET 路径做 |
| 取消收口 | shutdown 置取消位并 join 在途任务线程；完成态再清理一次；runner 可在起点检查取消位 |

## 4 GET /api/task

| 项 | 内容 |
|----|------|
| 方法 | GET（HEAD 同）；method::get 为任意方法通配，handler 内用 task_api_method_allowed 自判，非 GET/HEAD 回 405 + Allow 头 |
| 路径 | 精确 /api/task；task_api_path_allowed 剥离 query/fragment 后判定，前缀命中回 404 |
| 鉴权 | Authorization: Bearer <ctl token>，task_api_authorized 常量时间比对；缺失或不匹配回 401 |
| 响应 | 200 + {"code":0,"data":{generated_at,running_models,tasks}} |

守卫纯函数（task_registry.h/.cpp）可直接单测，不经 HTTP：task_api_method_allowed / task_api_path_allowed / task_api_authorized。

前端一次性查询 `ling_shu --task` 只调本端点一次（Bearer 原样、短读超时 5000ms），解析 `running_models` 为 `live_model_view`、解析 `tasks` 后由 `format_task_snapshot` 展示即退；不轮询、不拉起后端、不重试，后端不可达或协议错退 3（见 [frontend.md](./frontend.md) §3.2）。

## 5 install 异步投递

POST /api/command 的 install 分支改为投递任务并立即返回 {"code":0,"data":{"task_id":"..."}}，其它命令保持同步。任务线程在起点检查取消位，经 route_command(..., progress) 执行 install，把 CommandResult 写成 TaskJob 的终态（成功 → result，失败 → error）。前端仅在响应带 task_id 时进入 10s 轮询（T5 范围）。

## 6 进度字段映射

| 源 | 目标字段 | 路径 |
|----|---------|------|
| cmake/ninja 的 [n/m] 行 | build.phase / step / step_total / percent / last_line / gpu_stack | parse_build_progress_line → run_process 的 ProcessPipe chunk → install_llama 的 on_build → route_command 的 TaskProgressFn → job->set_build |
| llama clone/pull 输出 | download.phase=clone 或 pull | T3 经 T1 的 GitProgressFn 反哺接入 |
| 模型下载 | download.phase=resolve 或 fetch 或 verify、files_done/files_total、bytes_total | T4 挂 http_fetch 下载回调接入 |

进度回调类型：DownloadProgressFn / BuildProgressFn / TaskProgressFn（均定义在 task_registry.h，默认空，既有调用方不变）。

## 7 测试与易错点

- 覆盖钉在 tests/ling_shu/test_lingshu_task_api.cpp：JSON 形状、读后不删、同指令去重、不同 args 新建、键归一化、滚动保留、running_models 现算、build 进度解析、进度字段映射、401/405/前缀守卫；前端 --task 一次性查询的解析与展示钉在 tests/ling_shu/test_lingshu_task_cmd.cpp。
- C10：task_registry.h 不含 parser/json 头，JSON 序列化只在 task_registry.cpp 用 json_value.h 完成。
- 易错点：滚动保留断言要在 shutdown 前做（shutdown 会再裁剪一次）；--update 是 install 的附加 token，参与去重键；未知总量必须写 -1 而不是 0（前端据此显示占位）；GET 路径绝不 erase，清理只发生在投递新任务或 shutdown。
