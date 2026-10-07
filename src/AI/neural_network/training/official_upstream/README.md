# official_upstream — 官方 ultralytics 源码镜像（对照金标）

本目录存放 **ultralytics 官方源码的逐字下载副本**，作为 My_lib 仓内 TAL/分配器
对照的唯一官方金标来源（分支①「TAL 官方对照先行」用户裁决，2026-10-07）。

## 文件与来源

| 文件 | 官方路径 | 来源 URL | 获取日期 | 字节数 |
|------|----------|----------|----------|--------|
| `tal.py` | `ultralytics/utils/tal.py` | `https://cdn.jsdelivr.net/gh/ultralytics/ultralytics@main/ultralytics/utils/tal.py` | 2026-10-07 | 27549 |
| `loss.py` | `ultralytics/utils/loss.py` | `https://cdn.jsdelivr.net/gh/ultralytics/ultralytics@main/ultralytics/utils/loss.py` | 2026-10-07 | 73120 |

（@main 浮动指针，与既往「jsDelivr 在线核实」口径一致；文件头 `Ultralytics 🚀 AGPL-3.0 License` 为原始下载标记。）

## 使用规则（红线）

1. **本目录内容 = 官方逐字镜像，只读**。禁止编辑、格式化、截取后覆盖；
   更新一律整文件重新下载并更新上表日期/字节数。
2. **引用官方口径以本目录文件为准**——`src/AI/neural_network/training/`
   下的 C++ 实现（含 `cqglw_taa_assigner.cpp` 的 task_aligned 路径）是移植版，
   **不得**被当作「纯官方版」引用为金标（历史教训，2026-09-26 起多次踩坑）。
3. 对照报告引用格式：官方侧写 `official_upstream/<file>:<行号>`，仓内侧写真实
   `file:line`，两侧证据缺一不可。
4. 若需其他官方文件（如 assigner/loss 相关更多模块），追加下载到本目录并登记上表，
   不要外链在线 URL 作为唯一依据（在线核实结果曾因镜像浮动产生口径漂移）。

## 关键构造速查（仅为索引，逐项对照以 T8 调研报告为准）

- `tal.py:14` `class TaskAlignedAssigner(nn.Module)`，`topk: int = 13`（`tal.py:33`）、
  `topk2: int | None = None`（`tal.py:39`，二次筛）。
- `loss.py:351` `v8DetectionLoss.__init__(..., tal_topk: int = 10, tal_topk2=None)`，
  `loss.py:374-380` 以 `topk=tal_topk, topk2=tal_topk2` 构造 assigner
  ⇒ **运行时生效 topk=10**（class 缺省 13 不生效）。
- `loss.py:505 / 670` 为其他检测损失变体的同款构造（亦 tal_topk=10）。
