# T-P0-rhi-batch 证据耐久目录（uirhi）

本目录是 T-P0-rhi-batch（ui_rhi 独立反哺）像素证据的**耐久路径**（白名单
`examples/Robot Control/**` 内）。原取证目录 `%TEMP%\uirhi_batch\` 已于
2026-11-29 09:46 被临时目录清理清空，凡原图专属的精确值（134638/48 px、
BEFORE 4.4:1）按 `docs/开发手册/ui/Window/backend/rhi/rhi_ui_renderer.md §6.0`
标注读取，**不得当原值引用**。

- `--shot` 一律先写 `%TEMP%` ASCII 路径中转，再移入本目录（`stbi_write_png`
  不支持中文路径）。
- 所有定量结论均为 **Pillow 脚本计算 + Get-FileHash**，禁目视。
- Python：`C:\Users\QQ302\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\python\python.exe`
  （Pillow 12.3.0）。统计输出用 `PYTHONIOENCODING=utf-8` 落盘。

## 文件清单（SHA256 + 来源）

| 文件 | SHA256 | 来源 / 生成命令 |
|---|---|---|
| `after_view.png` | `48011714A2337BBCA94A20C31618FEB9DFC32B030FC6BDEBE7970794801E97C4` | 实现轮 AFTER（底衬仍在的构建），质量轮 2026-11-29 10:30 重出：`rocore.exe --smoke --mock --shot %TEMP%\uirhi_quality\after_view.png --shot-frame 390`，自 %TEMP%\uirhi_quality 复制入本目录 |
| `after_fix_view.png` | `A67F9135771B4155E624026F6FCE913E3C254C1B82D1B3197457C249A3A76291` | 修复轮 P2-a 移除 dropdown 行底衬后：`rocore.exe --smoke --mock --shot %TEMP%\uirhi_fix\after_fix.png --shot-frame 390`（2026-11-29 11:18，exit 0），移入本目录 |
| `before_proxy_t4fix2_view.png` | `2A1DABF09F7A24B0F5DEB804CDBCE9A8ACC811FB9A67030390045F0B1319BE75` | 代理 BEFORE（T4 绕过态），原存 `examples/Robot Control/logs/t4fix2_view.png`（T4 修复轮 2 取证），复制入本目录 |
| `before_t4_pre_fix_view.png` | `451BA0BF45AD2D43929D0A6398B8A89F72C47C568A6639C2F969336CD6889C4B` | T4 修复前（SDF 缺墨形态），原存 `examples/Robot Control/logs/t4_view.png`，复制入本目录 |
| `analyze.py` | `584228FE969F3FA5AEBE365EB5229B8E30A66314BCEFDBD89C30A0838C0361FA` | 质量轮独立复算脚本（自 %TEMP%\uirhi_quality 复制），用法 `python analyze.py <path>::<label>...` |
| `old_geom.py` | `90C9760E5B407C533991B3901B3BD09BD97E7F7DA96BB156CE7736EE18462DB1` | 质量轮旧几何 Python 忠实复刻（99.95% 覆盖率证伪「角扇留缝」的依据），自 %TEMP%\uirhi_quality 复制 |
| `dropdown_ab.py` | `EBC09314349C08CA295B402AA1AB5B585556A80A85B8ADD4A56AA4F1032F3F44` | 修复轮 P2-a A/B 脚本（新增）：三色占比 + #25313D 连通分量 + 逐像素 diff 定位，用法 `python dropdown_ab.py <before.png> <after.png>` |
| `fix_p2a_ab_stats.txt` | `0C63EEC084DA783C62917BCC1A1A403309F9FA357BE1FC3EAA7F5F73F06F25BD` | `python dropdown_ab.py after_view.png after_fix_view.png` 输出（2026-11-29 修复轮） |
| `fix_p2a_analyze_stats.txt` | `6E144929B07133C14B463CA6B83FACA151D06F89751FF00B964C2CE3AA7C9758` | `python analyze.py after_view.png::BEFORE_implround_underlay after_fix_view.png::AFTER_fix_no_underlay` 输出（含 WCAG 复算：禁用态 4.68:1，手册旧值 4.59 系计算误差） |

## 关键结论（详见 T-P0-rhi-batch-修复轮 检查点与手册 §6 ④）

- P2-a A/B：移除 dropdown 行 `draw_rect` 底衬前后，清屏/面板/按钮指标**完全不变**，
  唯一差异 = 7 个 dropdown 单元最外两圈共 4760 px 的描边（实线 → SDF 1px 抗锯齿描边）；
  单元填充 `#25313D`、文字对比度 11.62:1 零回退。
- P2-b 替代定量（原 134638/48 px、4.4:1 已不可复算）：代理 BEFORE ↔ AFTER 清屏差
  18.13 pp、面板增量 ≈ +136.9k px。
