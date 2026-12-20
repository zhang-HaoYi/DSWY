# 数据集标注工具

基于 My_lib WindowUI（SDL2 后端）构建的图像标注软件。支持矩形框的绘制、选中、移动、
缩放，在普通框上打关键点（附属 / 普通两类归属，各自分准确 / 遮挡），标签管理，
打开现有数据集即修改（所有保存含静默自动保存原地写回被打开数据集自身、结构保真），
从头标注首次保存直接产出完整 DSWY 目录（annotations/instances.json + images/，无需人工拼目录），
视频 videos[] 登记与帧即图片标注（按 video_id +
frame_index 经 cv::VideoCapture 解码真实帧、逐帧导航，解码失败不阻断），以及
YOLO / VOC XML / CSV / COCO-Pose JSON / DSWY 完整目录
五种内置格式导出。导入与导出层都留了扩展口，可接入自定义数据集格式。

## 功能

- **图片集导入**：打开文件夹批量扫描（jpg / png / bmp / webp / tiff），或选择多个图片文件；
  打开数据集或导入标注后按 image_dir 增量补扫磁盘新增项：目录内未登记的图片与视频补入左侧
  图像列表，显示浅灰（未标注），已在标注文件登记的图片保留原标注、不重复添加
- **标注绘制**：画布内拖拽绘制矩形框；点击选中、拖拽移动、8 个控制点缩放
- **框类型**：普通框可打点，保护框（保护作物）用虚线边框标识、禁止打点；右键菜单可互相转换
- **关键点**：点工具下点击普通框内任意位置打点。点的类型是两维正交的：归属分附属点、
  普通点，每种都分准确点、遮挡点。附属关键点跟随所属框的类别槽位（如杂草1对应生长点1），
  每框至多一个，再点即移动，coco-pose-json 导出只用这种点；普通关键点每框不限数量，
  每次点击新增一个，面向 YOLO 语义，导出规则待定。画布上圆点是附属点、方点是普通点，
  实心是准确点、空心加叉是遮挡点。右键点本身弹出点菜单（切换精度、切换归属、删除该点），
  右键框弹出框菜单，只含框级操作
- **画布视图**：滚轮以光标为锚缩放，中键/右键拖拽平移，F 复位视图
- **标签管理**：创建 / 重命名 / 删除标签，从 txt 标签表批量加载，标签颜色自动分配；
  切换标签经统一入口同步显示与绘制状态，导入顺序为 a、b 时从 b 切回 a，画布绘制用 a
- **数据集划分编辑**：右侧「划分」按钮显示当前图/帧的 train/val/test，点击展开菜单切换；
  切换后立即写入 image_record::split 并静默写回 DSWY 的 images[].split；普通图片与视频帧条目
  共用同一入口（帧即 image_record）；状态栏同步显示当前划分
- **数据持久化（打开即修改）**：打开外部数据集后，所有保存（含每次编辑触发的静默自动保存）
  直接写回被打开数据集自身路径，不再写 res/temp 工作文件、不再「打开A另存B」；
  结构保真：legacy coco-pose-json 写回 legacy 结构（info 无 protocol、v 不翻转），
  DSWY 写回 DSWY（含 info.protocol/protocol_version）；从头标注（无源路径）时首次
  Ctrl+S/保存弹窗选目录，产出完整 DSWY 目录（annotations/instances.json + images/），
  之后所有编辑写回目录内同一 instances.json 不再弹窗
- **外部数据集**：打开 COCO-Pose JSON 数据集（annotations/instances.json + images/），
  含 detect 任务集（如 face-dataset2）也能打开；保存仍写回原 instances.json，
  文件名/扩展名/格式都不变（改名仅指协议/称呼命名，不新建 .dswy.json 文件，
  由 dataset_io 的 external_name_for 恒等规则实现并测试钉住）；已有图片时
  「导入标注」按文件名合并标注框
- **视频支持**：videos[] 登记视频元数据，images[] 帧条目带 video_id + frame_index，
  帧看作图片复用标注逻辑，支持多视频混合；画布按 video_id → videos[].file_name 定位视频，
  经 cv::VideoCapture 的 CAP_PROP_POS_FRAMES=frame_index 解码真实帧，转成 RGBA 内存纹理
  直接显示（不落临时图片文件）；q / e 逐帧导航（上一帧 / 下一帧），列表与状态栏显示
  "视频xxx 第N帧" 可辨识信息；视频缺失/解码失败时状态栏明确提示、不作阻断，画布显示空。
  帧定位以 video_id + frame_index 为准，帧条目的 file 仅为所属视频名、不参与定位。
  目录补扫发现的视频以空标注的普通条目进入图像列表，不写 videos[]、不设 video_id/frame_index，
  与既有帧条目共存
- **标注导出**：YOLO（images/{split}/ + labels/{split}/ + classes.txt，按 train/val/test 分目录）、
  VOC XML（Annotations/*.xml）、CSV 单文件（末列 split）、
  COCO-Pose JSON（annotations/instances.json + images/）、
  DSWY 完整目录（带 info.protocol 的 annotations/instances.json + images/，model/CLI 可直接传目录训练）
- **撤销/重做**：Ctrl+Z / Ctrl+Y（跨图像生效）

## 关键点与 COCO-Pose 导出

附属关键点跟随框：点落在哪个框，就写入该框类别对应的槽位（杂草1→生长点1），槽位映射见
instances.json 的 `info.keypoint_slot_by_category`。保护框不参与关键点学习，导出时按
9 个 0 占位；没有附属点的框同样导出全 0。v==0 时坐标恒为 0。普通关键点不写入
coco-pose-json，导出时在状态栏提示跳过的数量。

附属点、普通点都分准确点、遮挡点两种。coco-pose-json 的 v 值默认按当前框架约定输出
（准确点=1、遮挡点=2）；导出对话框的「v 映射反转」勾选后输出准确点=2、遮挡点=1。
实际映射写在 `info.keypoint_v_mapping` 里，反转开关随项目保存。

## 外部数据集导入（COCO-Pose JSON）

开始页、操作菜单的「打开数据集」选中 annotations/instances.json 即可载入整个数据集，
命令行直接传该文件路径也行。反解规则：

- `categories[].supercategory` 为 `crop` 的类别生成保护框，其余生成普通框；
  标签按 categories 顺序生成，顺序即槽位序
- 关键点按 `info.keypoint_slot_by_category` 定位类别槽位，槽位上 v 非 0 才建点，
  建出来的点都是附属点，v 值按 `info.keypoint_v_mapping` 映射回准确/遮挡
（缺省为准确1/遮挡2），反转状态随项目保存，回导时 v 值与原文件一致
- `images[].file_name`（如 `train/xxx.jpg`）取 basename 在 images/ 下定位图片；
  点 id 导入时重新编号；源 `split` 字段真实保留（缺失按 train 口径）
- 保护框不建点（维持禁止打点与 9 零占位的不变量），全零槽位不建点

当前项目已有图片时，「导入标注」会把外部数据集按文件名合并进现有图片；
合并时点 id 重新编号避免冲突。

## 打开即修改与结构保真（一期改造）

打开数据集后，project 记录源路径（`source_path`）、结构口径（`source_is_legacy`）与
源 v 口径（`source_v_accurate`）；每次编辑经画布回调触发静默自动保存，全部走
`dataset_io::save_in_place` 原地写回该路径。写盘复用 `coco_pose_exporter` 的实例表
序列化，再交给 T1 的 `parser::dswy::to_string` 落地协议标识，不另写一套 JSON 序列化。

| 源数据集 | 写回结构 | 落盘文件（文件名/扩展名不变） | v 处理 |
| --- | --- | --- | --- |
| legacy coco-pose-json | legacy（info 无 protocol、无 videos） | 被打开的原 `instances.json` 本身 | 按 `source_v_accurate` 原样写回，不翻转 |
| DSWY（含 info.protocol） | DSWY（含 info.protocol/protocol_version、videos[]） | 被打开的 DSWY 文件本身 | 按源 v 口径写回，不强制翻转 |
| 从头标注（无源路径） | DSWY 完整目录（info.protocol/protocol_version、videos[]） | 首次 Ctrl+S 弹窗选定的目录，产出 `annotations/instances.json` + `images/`（后续原地写回该 instances.json） | 准确=2/遮挡=1（官方 COCO 口径） |

从源数据集打开（导入期 file 已按 basename 定位、split 已保留）后保存/导出：
`images[].file_name` 写平铺 basename 本身（不注入 train/ 等子目录前缀，历史前缀是
ndjson 转义遗留 bug），`images[].split` 写真实值（源无 split 时按 train 缺省口径）；
帧条目 file_name 语义不变（= 所属视频 file_name）。口径由
`tests/dataset_annotator/test_dataset_annotator_io.cpp` 钉住。

裁定 A：「原 coco-pose-json 改名为 DSWY」仅指协议/称呼命名，落盘还是原
`instances.json`、格式不变。对外名由 `dataset_io::external_name_for` 恒等返回源路径，
不追加 `.dswy.json` 后缀、不新建文件；仅「从头标注」首次保存按用户增补裁定产出完整目录
（`annotations/instances.json` + `images/`，定路径后原地写回该 instances.json）。
该规则与写回行为均由 `tests/dataset_annotator/test_dataset_annotator_io.cpp` 钉住。

## 数据集划分（train/val/test）

CSV / YOLO / DSWY 三种格式共用 image_record::split 同一个字段，约定为 train/val/test
自由字符串，缺省按 train 处理。UI 右侧「划分」按钮显示当前图/帧的 split 真值，
点击展开 train/val/test 菜单切换；切换经 project::set_image_split 写入 image_record::split，
并触发静默自动保存，把真值写回 DSWY 的 images[].split。视频帧条目（video_id+frame_index）
与普通图片共用该入口，不改协议字段、不新造枚举。

| 格式 | split 落点 | 约定 |
| --- | --- | --- |
| DSWY | images[].split | 写 image_record::split 真值，空值回退 train；结构保真不变 |
| CSV | 末列 split | 表头 filename,label,xmin,ymin,xmax,ymax,width,height,split；逐图写真值，空值回退 train |
| YOLO | images/{train,val,test}/ 与 labels/{train,val,test}/ | 图片复制到对应 split 子目录，框 txt 落对应 labels 子目录；classes.txt 仍在根目录；只创建实际有图落入的 split 子目录，空 split 不预建 |

相应测试见 tests/dataset_annotator/test_dataset_annotator_split.cpp
（目标 test_dataset_annotator_split，注册 CTest）。

## 快捷键

| 按键 | 功能 |
| --- | --- |
| 鼠标左键拖拽 | 框工具：绘制 / 移动 / 缩放标注框；点工具：单击打点 |
| 鼠标中键或右键拖拽 | 平移画布 |
| 右键单击关键点 / 标注框 | 弹出点菜单 / 框菜单 |
| 滚轮 | 以光标为锚缩放 |
| Delete / Backspace | 框工具下删除选中标注框；点工具下删除选中框的全部关键点 |
| Ctrl+Z / Ctrl+Y | 撤销 / 重做 |
| Ctrl+S | 保存标注 |
| ← / →、A / D、PgUp / PgDn | 上一张 / 下一张图片 |
| Q / E | 同视频上一帧 / 下一帧（按 video_id + frame_index 导航） |
| W | 框工具（沿用上次选择：普通框 / 保护框） |
| P | 点工具（沿用上次选择：附属 / 普通 × 准确 / 遮挡） |
| F | 视图复位（适应窗口） |
| 点击右侧「划分」按钮 | 展开 train/val/test 菜单，切换当前图/帧的数据集划分 |
| Esc | 取消当前绘制 / 取消选中 / 关闭对话框 |

## 数据格式

外部数据集写回采用 COCO 骨架（info/categories/images/annotations，DSWY 另含
videos[]/keypoint_types/generic_keypoints），字段详见 DSWY 协议方案
`docs/compose/plans/2026-12-16-dswy-data-json-protocol.md`。

DSWY 完整目录（从头标注首次保存、DSWY 导出器、打开已有数据集的原地保存均按此结构）：

```
<数据集目录>/
  annotations/
    instances.json    info.protocol=DSWY_data_json、protocol_version、
                      categories/images/annotations/videos[]；文件名固定 instances.json
  images/             从项目 image_dir 复制的图片（file_name 取 basename）
```

model/CLI 训练入口可直接传该目录或 `annotations/instances.json`：`--train <模型> <数据集目录> <次数>`
（或配置文件 `train.dataset` 写目录路径），训练侧按 DSWY 语义直读，保留关键点/v 口径/视频帧。

从头标注的历史私有工作格式 `annotations.json`（图片目录下，早期版本自动保存，
仅供旧数据回读兼容，新保存不再产生）：

```json
{
  "format": "dataset-annotator/1",
  "project_name": "未命名数据集",
  "labels": [{ "id": 0, "name": "猫", "color": "#00C2B2" }],
  "images": [{
    "file": "001.jpg", "width": 1920, "height": 1080,
    "boxes": [{
      "label": 0, "x": 100, "y": 80, "w": 220, "h": 160, "kind": 0,
      "points": [{ "id": 1, "x": 180, "y": 200, "kind": 0, "role": 0 }]
    }]
  }],
  "kpt_v_invert": false
}
```

框的 `kind`：0=普通框，1=保护框；点的 `kind`：0=准确点，1=遮挡点；点的 `role`：
0=附属点，1=普通点（旧工作文件没有该字段，按附属点读取）；`kpt_v_invert` 是
 coco-pose 导出的 v 映射反转开关。框坐标保存浮点原值，外部数据集导入后可按
原坐标回导。

## 导入扩展口（自定义数据集格式接入）

导入层基于 `src/import.h` 的 `anno::imp::importer` 接口 + 注册器实现，内置的
COCO-Pose 导入器只是第一个普通导入器。新增格式：继承 `anno::imp::importer` 实现
`id()` / `name()` / `import_from()`，在 `anno::imp::register_builtin_importers()` 里注册；
`can_import()` 负责嗅探格式，「打开数据集 / 导入标注」按注册表逐个嗅探后自动分发，
无需修改 UI 代码。导入器产出完整项目（标签表、图片目录、含点标注框）。

## 导出扩展口（自定义数据集格式接入）

导出层基于 `src/export.h` 的 `anno::exp::exporter` 接口 + 注册器实现，内置
YOLO / VOC / CSV / COCO-Pose JSON / DSWY 完整目录五个普通导出器。新增自定义数据集格式：

1. 继承 `anno::exp::exporter`，实现 `id()` / `name()` / `export_to()`；
   `description()` / `target_is_directory()` / `default_target()` 按需覆写。
2. 在 `anno::exp::register_builtin_exporters()`（或程序初始化处）调用
   `registry::get().add(std::make_unique<my_exporter>())` 注册。
3. 导出对话框的格式选项按注册表动态生成，无需修改 UI 代码；对话框高度随格式数量自适应。

导出器约定：`export_to(proj, target, err)` 中 `target` 为输出目录（目录型）或输出
文件路径（文件型），由 `target_is_directory()` 声明；失败返回 false 并写 `err`，
部分跳过返回 true 并把提示写入 `err`。

## 构建

工程位于 `examples/数据集标注`，随主工程一起配置：

```bash
cmake --build build --target dataset_annotator
# 运行：build/bin/<配置>/数据集标注/dataset_annotator.exe [图片目录 | 数据集.json]
```

依赖：SDL2 / SDL2_image / SDL2_ttf（vcpkg），My_lib 的 ui_core / file / parser / message。

## 目录结构

```
src/
  main.cpp        程序入口
  app.h/.cpp      窗口组装、菜单栏、面板、覆盖层（开始页/标签/导出）、布局
  canvas_view.h/.cpp  标注画布：视图变换、标注框/关键点交互、撤销重做、快捷键
  video_frame.h/.cpp  视频帧解码：video_id→file_name、frame_index 取帧、RGBA 内存纹理
  annotation.h/.cpp   数据模型（含源路径/结构口径/视频登记）、旧格式读写、YOLO/VOC/CSV 导出实现
  dataset_io.h/.cpp   数据集写盘适配层：命名规则、coco 实例表序列化复用、原地保存（DSWY 标识）、完整目录导出（save_full_directory）
  import.h/.cpp   【扩展口】导入器接口 + 注册器 + 内置 DSWY 导入器（含 detect 兼容）
  export.h/.cpp   【扩展口】导出器接口 + 注册器 + 内置导出器（含 DSWY 目录型，coco 序列化复用 dataset_io）
  theme.h         暗色主题
```

原地保存与 DSWY 写盘的单元测试位于 tests/dataset_annotator/test_dataset_annotator_io.cpp，
注册到 CTest（目标 test_dataset_annotator_io）。数据集划分与三格式导出、
标签切换同步的单元测试位于 tests/dataset_annotator/test_dataset_annotator_split.cpp
（目标 test_dataset_annotator_split）。视频帧解码与逐帧导航的单元测试位于
tests/dataset_annotator/test_dataset_annotator_video_frame.cpp
（目标 test_dataset_annotator_video_frame）。DSWY 完整目录导出、从头标注首次保存完整目录、
打开已有数据集原地保存结构保真的单元测试位于
tests/dataset_annotator/test_dataset_annotator_dswy_dir.cpp
（目标 test_dataset_annotator_dswy_dir）。

## 本期范围说明

- 矩形框与关键点已开放；线 / 多边形标注待后续开放。
- 普通关键点的 YOLO 导出本期未接入，先完成标注与数据模型。
- 本地 AI 辅助标注本期不包含。
- 图片拖放导入依赖窗口层的拖放事件支持，本期以按钮导入为准。
