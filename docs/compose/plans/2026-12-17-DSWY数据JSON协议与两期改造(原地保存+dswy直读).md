# DSWY数据JSON协议与两期改造（原地保存+dswy直读）

> 状态：已定稿，待实施（每任务 = 一子代理 + 质量门）
> 定稿时间：2026-12-17T06:41:05.263Z
> 会话：s-98f7ff4ba8（session-fb77e5e5-0467-428c-bb34-cc93962cd570）
> 路线裁定：T1 → T2 → T3 → T4（路线 1，共享最终质量轮；四任务共享 DSWY 协议结构与配置/手册，串行执行，最后统一最终质量轮）。T1、T2、T3 各自实现→只读质量轮→按需修复/修复审查；T4 收尾后由最终质量轮全量覆盖全部任务。

---

## 0. 目标与范围

在既有《DSWY_data_json 协议设计》全部裁定（R1–R7、字段规范 V1–V12、分期 T2/T3）与两轮只读勘察（§勘察清单已落地：一期 examples/数据集标注 dataset_annotator，二期 AI/neural_network V1 加载链）基础上，纳入本轮用户新增裁定 R8–R11 并进入实现。一期：examples/数据集标注的「打开数据集」改造为修改现有数据集——所有保存（含静默自动保存）原地写回被打开数据集文件本身，结构保真（legacy COCO 写回 legacy 结构、DSWY 写回 DSWY，不强制转换；「原 coco-pose-json 改名为 DSWY」仅指协议/称呼命名，磁盘上仍写回原 instances.json、格式不变，不改文件名/扩展名），新增源路径字段消除「打开A另存B」双轨；新建数据集首次弹窗选路径写 DSWY、之后原地。实现 DSWY 协议核心（复用 parser::json::json_value + file::read_text/write_text）、校验器 V1–V12、标注软件写盘改造、视频支持、转换器、测试与手册。二期：AI/neural_network 加载链以新增 type=dswy 工厂实现 DSWY 直读；保持 ndjson→instances.json 缓存链路、DatasetRegistry type+fallback、coco 工厂、type 默认值零改动（回归锚点 test_overfit_single_image.cpp:87-97、test_dataset.cpp:381-479）；「同名 dswy = ndjson 缓存」按用户确认的平铺布局判定（xxx.ndjson ↔ res/datasets/xxx/ 平铺、stem 即缓存目录名，缓存目录内同 stem 的 DSWY 文件视为缓存，命中后直接直读、跳过转换与下载，优先级低于既有 instances.json）。本方案是后续实现/质量轮的唯一验收依据。

## 1. 硬约束（全程遵守）

| 约束 | 含义 | 落地检查 |
|------|------|----------|
| **C1 R8 一期仅改「打开已有数据集」路径，不碰从头标注逻辑** |  | 代码审查：open_dataset_file 相关改动不涉及 load_folder 的从头标注数据流；测试钉住从头标注路径行为不变，仅开旧数据集触发原地保存。 |
| **C2 R8 原地保存：保存直接写回被打开数据集自身路径（含静默自动保存），取消打开A另存B双轨** |  | project 有源路径字段；打开后编辑触发的 save_project 写回该路径；测试断言修改后磁盘上被打开文件内容更新、不再写 res/temp 工作文件。 |
| **C3 R8 结构保真：legacy COCO 写回 legacy 结构、DSWY 写回 DSWY；不因保存翻转 v 或强转格式；「改名为 DSWY」仅指协议/称呼命名，落盘仍为原 instances.json、格式不变** |  | 测试：打开 legacy instances.json 编辑保存后仍为 legacy 结构（info.protocol 缺失、v 值未翻转），且写回的是同一个 instances.json（文件名/扩展名不变）；打开 DSWY 编辑保存后 info.protocol 仍在。 |
| **C4 R9 新建数据集首次保存弹窗选路径写 DSWY，之后原地** |  | 测试：无源路径时首次 save 触发路径选择并写出含 info.protocol 的 DSWY；第二次 save 直接写回同一路径不再弹窗。 |
| **C5 R10 同名 dswy 判定：xxx.ndjson 与 res/datasets/xxx/ 平铺同处、stem 相同，缓存目录内 DSWY 视为该 ndjson 缓存；命中直接直读、跳过转换与下载；优先级低于既有 instances.json** |  | 单测：构造 xxx.ndjson + res/datasets/xxx/annotations/dataset.dswy.json，断言直读命中且未调用下载/转换；instances.json 与 dswy 同时存在时走原 instances.json 路径。 |
| **C6 R11 二期旧加载路径零改动** |  | git diff 核对 dataset_registry.cpp 既有 create_ndjson_dataset/create_coco_dataset/create 函数体、ndjson_converter.h load_or_convert、config.h type 默认值无语义变更；回归 test_overfit_single_image.cpp:87-97 与 test_dataset.cpp:381-479 全绿。 |
| **C7 DSWY 读写器复用库内能力（STANDARDS §8），不引第三方 JSON 库** |  | grep 确认无新增第三方 JSON 依赖；读写器基于 parser::json::json_value 与 file::read_text/write_text；项目可编译。 |
| **C8 头源分离/命名/注释/手册/测试符合 STANDARDS** |  | 提交前自查清单逐项过：蛇形命名、include/src 同构、注释无反引号/**/emoji、新测试为 debug::test 并注册 CTest、手册镜像源码树。 |
| **C9 视频帧直读/标注按 §7 复用 image 逻辑** |  | 用例覆盖帧条目上的 bbox/分割/关键点与同结构图片条目行为一致；无解码器时不阻断其它功能（风险缓解）。 |

## 2. 目标与验收基线

| 指标 | 现状 | 目标 |
|------|------|------|
| 一期保存落点 | 打开 A=instances.json；保存 B=res/temp/<hash>/annotations.json（私有格式），每次编辑静默另存 | 打开 A 后所有保存写回 A 自身（结构保真）；新建数据集首次定路径后原地 |
| 一期 project 源路径字段 | 无（annotation.h project 仅 name/image_dir/labels/images/kpt_v_invert） | 有被打开数据集源路径字段，打开/导入时回填，save_project 优先使用 |
| 二期 dswy 直读 | 无 DSWY 概念；只认 ndjson→instances.json 缓存命中 | 新增 type=dswy 工厂直读 DSWY（含 videos/generic_keypoints/v 口径），旧链路零改动 |
| 二期同名缓存推导 | 缓存键仅 stem，固定查 res/datasets/<stem>/annotations/instances.json，无协议校验、不看 dswy | 同 stem 同平铺布局的 dswy 视为缓存并直读，命中优先于转换/下载、低于既有 instances.json |
| 既有测试回归 | test_overfit_single_image.cpp:87-97 缓存命中不重下载；test_dataset.cpp:381-479 注册表 9 例 | 两处全绿，无行为变化 |
| 工作区基线 | 会话开始 git status 有约 30 项预存改动（docs/include/src/tests），本任务未触碰 | 收尾只暂存本任务路径，预存改动不混入提交 |

## 3. 明确不做

- 不定义训练管线/模型格式/预处理策略（协议 §1.3）
- 不做多文件分片：DSWY 恒为单 JSON 文件
- 不改变坐标体系（绝对像素）
- 不定义通识关键点 skeleton 连线表
- 不约束视频编解码格式（解码器选型归实现，库内无逐帧解码 API 时按风险缓解）
- 不定义标注工具 UI 协议
- 不改造一期「从头标注」路径（R8 明确不碰）
- 不改二期既有 ndjson/coco 工厂与 fallback 语义（R11）

## 4. 关键决策

- R1 统一 v 口径 0=不存在,1=遮挡,2=准确（官方 COCO 一致）；文件2 转换机械翻转 1↔2
- R2 每点可带类型 id + 实例 id
- R3 通识关键点两级挂载（annotation 可选 + image 级）
- R4 保护框类别级默认 + 框级覆盖
- R5 分割 polygon 与 RLE 都收
- R6 视频：videos[] + 帧即图片 + 多视频
- R7 任务分期：一期 examples 标注软件，二期 AI/neural_network 加载；本轮仅方案+勘察
- R8 一期打开数据集=修改现有数据集，原地保存，结构保真（legacy 写 legacy、DSWY 写 DSWY，v 不翻转）；不碰从头标注。用户澄清原话（逐字）：「「原 coco-pose-json 改名为 DSWY」只是指的命名字，落盘还是 instances.json，格式不变。」即改名仅为协议/称呼命名，磁盘仍写回原 instances.json、格式不变，不改文件名/扩展名（推翻「写 xxx.dswy.json 新文件」的解读）
- R9 一期新建数据集首次弹窗选路径写 DSWY，之后原地
- R10 二期同名 dswy=ndjson 缓存：xxx.ndjson ↔ res/datasets/xxx/ 平铺、stem 相同；缓存目录内 DSWY 视为缓存，命中直读跳过转换/下载，优先级低于既有 instances.json
- R11 二期旧加载路径零改动；DSWY 走新增 type=dswy（注册表工厂层），不改既有工厂体

## 5. 风险

- 库内无视频逐帧解码 API（ffmpeg 仅 CLI 封装 + ffprobe 探测）；视频帧直读/标注按 §7 字段落地，真实解码依赖外部媒体层，不作为阻断项
- face-dataset2 是 detect 任务、类别无 supercategory/keypoints，现状 coco_pose_importer::can_import() 嗅探失败，一期需兼容处理以保证 A2 legacy 可读
- 同名 dswy 若与 instances.json 内容不一致，优先级规则（instances.json 优先）须明确写入测试，避免歧义
- 会话开始前工作区已有约 30 项预存改动（含本次方案文件本身），收尾提交须严格按基线之外的本任务路径暂存，勿混入他任务改动

---

## 6. 分阶段任务（每任务 = 一子代理 + 质量门）

### T1 · DSWY协议核心与校验器

**路线：** 路线 1
**改动意图：** 新增 DSWY 数据结构、JSON 读写器（复用 parser::json::json_value + file::read_text/write_text，legacy 分支 + 未知字段透传）、校验器 V1–V12、flag 翻转 1↔2 工具；落点按 STANDARDS §1/§2，镜像开发手册。仅实现库能力，不接标注软件/加载器。
**涉及范围：** include/parser/json 或新 dswy 子模块、src 对应 TU、tests、开发手册镜像目录

**质量门：**

- [ ] 读写器可读写 §10 最小完整示例
- [ ] legacy 文件读入语义与源一致（A2，flag 不翻转）
- [ ] V1–V12 强制规则正/反用例均有测试（A6）
- [ ] flag 翻转双向无损 A4
- [ ] 无第三方 JSON 依赖

### T2 · 一期标注软件原地保存与DSWY写盘

**路线：** 路线 1
**改动意图：** 改造 examples/数据集标注 dataset_annotator 的「打开数据集」路径：project 增源路径字段；open_dataset_file/import_from 回填；save_project（含静默保存）写回被打开数据集自身路径（结构保真：legacy 写 legacy、DSWY 写 DSWY，不翻转 v）；新建数据集首次弹窗选路径写 DSWY 之后原地。写盘复用 coco_pose_exporter 序列化 + DSWY 协议标识；face-dataset2 嗅探兼容；视频支持 videos[]/帧即图片（解码按风险缓解）；README 同步。
**涉及范围：** examples/数据集标注/src/{annotation.h,annotation.cpp,app.h,app.cpp,import.cpp,export.cpp,canvas_view.*}, README.md

**质量门：**

- [ ] 打开 A 编辑后磁盘 A 内容更新、不再写 res/temp 工作文件（C2）
- [ ] legacy 保存后仍为 legacy 结构、DSWY 保存后仍有 protocol（C3）
- [ ] 从头标注路径行为不变（C1）
- [ ] 新建数据集首次弹窗、之后原地（C4）
- [ ] face-dataset2 detect 集可被打开（R8 兼容）
- [ ] 视频 videos[]/帧即图片写盘字段落地；examples 聚合构建通过

### T3 · 二期dswy直读与同名缓存推导

**路线：** 路线 1
**改动意图：** AI/neural_network 加载链新增 type=dswy 工厂（create_dswy_dataset，复用 DetectDataset [N,5] 输出 + V3 parse_coco_pose 扩展消费 keypoints/generic_keypoints/videos），实现 DSWY 直读与 §9.3 v 口径分流（DSWY 1遮挡2准确，legacy 按既有魔改口径，内部归一）；新增同名 dswy 缓存候选判定（xxx.ndjson ↔ res/datasets/xxx/ 平铺、stem 相同，缓存目录内 DSWY 视为缓存），命中直读跳过转换/下载、优先级低于既有 instances.json；既有 ndjson/coco 工厂、fallback、type 默认值零改动。
**涉及范围：** src/AI/neural_network/registry/dataset_registry.cpp、include/AI/neural_network/core/config.h、src/AI/neural_network/data/detect_dataset.cpp、tests/ai/neural_network 对应测试、手册

**质量门：**

- [ ] type=dswy 可直读 DSWY 并产出 [N,5] 与 keypoints（C9）
- [ ] 同名 dswy 命中后未调用下载/转换；instances.json 与 dswy 共存时走 instances.json（C5）
- [ ] 旧 ndjson→instances.json 缓存链路、coco 工厂、type 默认 ndjson 零改动（C6）
- [ ] test_overfit_single_image.cpp:87-97 与 test_dataset.cpp:381-479 全绿
- [ ] v 口径两侧不串（§9.3）

### T4 · 文档同步与聚合回归

**路线：** 路线 1
**改动意图：** 按 STANDARDS §6/§9 更新开发手册（镜像源码树）、README/CHANGELOG/CONTEXT（版本指针三处一致、职责不越界），执行聚合回归构建 test_ai、examples 及 V1–V12 全量测试；提交前自查清单逐项过。
**涉及范围：** docs/开发手册/**、README.md、CHANGELOG.md、CONTEXT.md

**质量门：**

- [ ] 手册与代码同轮同步、README 开发规范节仅指向 STANDARDS
- [ ] 聚合构建 test_ai + examples 通过
- [ ] 提交前自查清单全勾
- [ ] 收尾只暂存基线外本任务路径

路线定义与串行规则见 `~/.dsh/skills/longtask-workflow/references/routes.md`。

---

## 7. 偏差台账

（父会话直接改、跳过派发或偏离 skill 的地方逐条记录：`longrun {action:"note"}` 追加到这里）
- [2026-12-17T08:27:03.299Z] 用户已授权收尾。git 暂存/提交、CHANGELOG 引用更正、过程副本清理属于 longtask-workflow §四「收尾」明确规定的父会话职责（更新根文档→删临时文档→提交 git→finalize），不是子代理实现轮工作；子代理无权做收尾提交。故父会话必须直接执行这些写操作。
- [2026-12-17T08:27:41.792Z] 提交后 git 后台自动打包报 bad tree object，父会话需做只读验证确认 HEAD 提交树完整、本任务改动已全部入库（git show/cat-file/ls-tree/status），这属于 §四收尾的提交后核验，仍非子代理实现工作。

## 8. 检查点索引

（`longrun {action:"checkpoint"}` 追加：`<任务>-<轮次> → 路径`）
