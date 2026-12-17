# DSWY系列图片路径basename回退修复

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-17T10:41:23.443Z
> 会话：s-98f7ff4ba8（session-fb77e5e5-0467-428c-bb34-cc93962cd570）
> 路线裁定：单一修复任务 T7，路线 2 独立闭环：实现轮 → 全量质量轮（编译+测试+基线对比）→（未通过时）修复轮+修复审查轮。通过后停问用户收尾。

---

## 0. 目标与范围

Bug 返工修复：puss-anime 数据集（build/bin/Release/model/res/datasets/puss-anime）加载时图片报「找不到→占位图」，用户判定「dswy 直读无效」。三路只读勘察+读码核实根因：(1) 读端 detect_dataset.cpp:389 图片路径拼接 images_dir_/img_info.file_name 逐字拼接，file_name 带 "train/" 前缀（ndjson 转换历史遗留）而磁盘 images/ 平铺（无 train 子目录）→ exists 失败 → :412 generate_placeholder 占位图——这是「找不到图片」的直接根因；(2) 写端 examples/数据集标注 dataset_io.cpp:99 硬编码 "train/"+im.file、:102 split 写死 "train"，标注工具每次保存把坏前缀写回磁盘，是前缀 bug 的源头（用户裁定一并修）；(3) type=dswy 的 auto_detect 对无 protocol 文件按 legacy 读是符合协议 A2 的正确行为，「直读无效」症状即占位图所致，不另改直读判定。用户裁定（逐字）：「DSWY系列不读train/img (220).jpg，类似的目录仅读取img (220).jpg，图片平铺在image下，按照json字段区分类型」「可能是设计问题，这是之前ndjson转义的bug」「写端一并修」「model侧直接获取的，没有这个链条（默认是ndjson）」。model 侧核查证实：model 训练链 = 硬编码 type=ndjson → DatasetRegistry::create → load_or_convert 缓存命中（has_coco_dataset）→ DetectDataset(coco_path, images_dir)，无独立拼接/占位逻辑，M1 一处读端修复即覆盖 model 侧与 dswy 直读两条链（DswyDataset 继承 DetectDataset 复用同一 load_and_letterbox）。旧分支 src/ai_network 的两处「建议同步」经用户指出为误报（子代理找错位置），已从范围剔除。修复面：M1 读端拼接 basename 回退 + M3 写端去硬编码前缀/split 不写死 + M4 测试钉住。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 读端 basename 回退（用户裁定：DSWY 系列不读 train/xxx，仅读 basename，图片平铺）** |  | detect_dataset.cpp:389 改为先按 file_name 原样拼，exists 失败回退 images_dir_/basename(file_name)；回退也失败才走 :412 占位；测试：file_name 带 train/ 前缀+images/ 平铺（改前 404 占位，改后命中真图）。 |
| **C2 写端去硬编码前缀与 split（用户裁定一并修；协议 §5.4 file_name 必须可定位）** |  | dataset_io.cpp:99 不再拼 "train/"，写回可定位的文件名（平铺口径 basename）；:102 split 写真实值不写死 train；测试钉住写回 file_name 与磁盘平铺文件一致。 |
| **C3 修复面收敛：不改 dswy 直读判定（auto_detect 对无 protocol 文件按 legacy 读是 A2 正确行为）、不动旧分支 src/ai_network、不动 ndjson 转换器（另案）、不改着色/split 逻辑读端行为** |  | git diff 核对仅 detect_dataset.cpp:389 附近、dataset_io.cpp:99/102 附近、测试；dswy_validator/dswy_codec/ndjson_converter 零改动。 |
| **C4 兼容不回归：合法嵌套布局（images/train/xxx 真实存在）仍可加载（先原样后 basename 回退式，非纯 basename 直取）** |  | 测试双场景：平铺+前缀 file_name 命中；真实嵌套 images/train/xxx 存在时仍按原路径命中。 |
| **C5 model 侧链路自动获益，无新增修复文件** |  | model 侧无独立拼接逻辑（勘察已证），M1 后 ndjson 缓存命中链与 dswy 直读链都走同一 load_and_letterbox；不新增 model 侧改动。 |
| **C6 空格/括号文件名兼容** |  | 测试用例文件名含空格与括号（img (220).jpg 风格）验证拼接/回退均命中。 |
| **C7 不碰并行会话与基线文件** |  | git status 核对只改本轮路径；并行 debug/AI-v3 改动、受保护文件、根文档收尾后处理。 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 读端拼接 | detect_dataset.cpp:389 逐字拼接，train/ 前缀 404 → 占位图 | 原样→失败回退 basename，平铺命中；嵌套布局不回归 |
| 写端 file_name | dataset_io.cpp:99 硬编码 "train/"+im.file，每次保存写坏前缀 | 写回可定位文件名（平铺口径），不再注入前缀 |
| 写端 split | dataset_io.cpp:102 写死 "train" | 写真实 split 值 |
| puss-anime 数据集 | 261 张平铺图片，file_name 全带 train/ 前缀，加载占位图 | 修复后全部命中真图（可用 ctest 夹具等价验证，不读真实图片） |

## 3. 明确不做

- 不改 dswy 直读判定与 auto_detect（无 protocol 按 legacy 读是 A2 正确行为）
- 不动旧分支 src/ai_network（用户指出误报）
- 不动 ndjson 转换器写端（parse_ndjson/build_coco_json，另案）
- 不改读端 split/indices_by_split 逻辑（已按 JSON 字段，正确）
- 不读任何真实图片（用户明确图片违规）

## 4. 关键决策

- 用户裁定：DSWY 系列不读 train/img (220).jpg，类似目录仅读取 img (220).jpg，图片平铺在 image 下，按照 json 字段区分类型
- 用户裁定：train/ 前缀是之前 ndjson 转义的设计 bug
- 用户裁定：写端 dataset_io.cpp 一并修
- 用户澄清：model 侧直接获取数据集（默认 type=ndjson 缓存命中链）
- 用户指出：旧分支 src/ai_network 的『建议同步』是子代理找错位置，剔除出范围
- 读端用回退式（先原样后 basename）而非纯 basename 直取，兼容合法嵌套布局不回归

## 5. 风险

- 回退式拼接对 file_name 本身就是纯 basename 的场景两次 exists 开销可忽略，无行为变化
- 写端 split 改真值后，既有测试若钉死 split==train 需同步修测试断言（属测试跟随实现，非行为回归）
- puss-anime 真实数据集不读图片，验收以等价夹具+ctest 完成判定

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T7 · 读端 basename 回退 + 写端去硬编码前缀 + 测试钉住

**路线：** 路线 2
**改动意图：** M1 读端 detect_dataset.cpp:389 拼接改为回退式（先原样、失败回退 basename 到平铺 images/）；M3 写端 dataset_io.cpp:99 去掉硬编码 train/ 前缀、:102 split 写真实值；M4 测试：前缀+平铺命中、真实嵌套不回归、空格括号文件名、写端写回口径；同步手册（detect_dataset/ndjson_converter/dataset_io 相应描述）。
**涉及范围：** src/AI/neural_network/data/detect_dataset.cpp（:389 附近）、examples/数据集标注/src/dataset_io.cpp（:99/:102 附近）、tests/ai/neural_network/test_dataset.cpp 或 test_dswy_dataset.cpp（新用例）、tests/dataset_annotator/（写端用例）、docs/开发手册对应页

**质量门：**

- [ ] M1 读端：file_name 带子目录前缀+磁盘平铺时命中真图（测试钉住）
- [ ] M4 双场景：真实嵌套 images/train/xxx 仍按原路径命中，不回归
- [ ] M3 写端：写回 file_name 不再注入 train/ 前缀、split 写真实值（测试钉住）
- [ ] 空格/括号文件名兼容（测试钉住）
- [ ] dswy 直读链与 model 侧 ndjson 缓存链均自动获益（DswyDataset 继承同一 load_and_letterbox）
- [ ] 全量质量轮：编译+ctest 相关目标全绿+git diff 范围核对

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-12-17T08:27:03.299Z] 用户已授权收尾。git 暂存/提交、CHANGELOG 引用更正、过程副本清理属于 longtask-workflow §四「收尾」明确规定的父会话职责（更新根文档→删临时文档→提交 git→finalize），不是子代理实现轮工作；子代理无权做收尾提交。故父会话必须直接执行这些写操作。
- [2026-12-17T08:27:41.792Z] 提交后 git 后台自动打包报 bad tree object，父会话需做只读验证确认 HEAD 提交树完整、本任务改动已全部入库（git show/cat-file/ls-tree/status），这属于 §四收尾的提交后核验，仍非子代理实现工作。
- [2026-12-17T09:22:09.864Z] 用户已授权本轮收尾。git 精确暂存/提交、根文档同步属 longtask-workflow §四明定的父会话收尾职责（子代理无权提交），需直接执行；此前已因同类收尾操作记录 2 条偏差，这是新一轮收尾的第 1 条。
- [2026-12-17T09:22:29.448Z] 本轮收尾提交后 auto-gc 再报 bad tree object，父会话需只读核验 HEAD 提交树完整、本轮 17 路径已入库、无剩余改动，属 §四收尾的提交后核验，非子代理实现工作。
- [2026-12-17T12:20:00.000Z] 范围登记（M5 追加裁定，用户原话第 3 条「实际上，ndjson 的缓存也属于 DSWY 系列，同样做一个不读 train/img (220).jpg，类似的目录仅读取 img (220).jpg」）：include/AI/neural_network/data/ndjson_converter.h 纳入 T7 修复面（parse_image 解析期恒 basename + download_images_to_dir 落盘平铺 + 三件套 public 访问供测试直调），C3 的「ndjson_converter 零改动」仅指 ndjson_converter.cpp（维持零改动），dswy_validator/dswy_codec/src/ai_network 仍零改动。方案 §3「不动 ndjson 转换器写端」中的 ndjson_converter 写端（parse_ndjson 落盘 JSON、build_coco_json 体）仍不改。
- [2026-12-17T12:20:00.000Z] T7 质量轮（只读）未通过：M5 下载用例 ndjson_download_target_stays_flat 为空转假通过（url 空，改前改后均 ok_count=0）；ndjson_converter.h:413 public: 后无 private:，convert_bbox/write_file 连带公开，与注释及实现轮自述不符。开修复轮只做这两项最小修复。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
- [s-98f7ff4ba8] 固化全部任务 → E:\文档\work_space\C++\My_lib\docs\compose\checkpoints\s-98f7ff4ba8（本次 1 个文件，载体共 1 个）
