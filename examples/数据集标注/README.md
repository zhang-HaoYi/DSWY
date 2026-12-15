# 数据集标注工具

基于 My_lib WindowUI（SDL2 后端）构建的图像标注软件。支持矩形框的绘制、选中、移动、
缩放，在普通框上打关键点（附属 / 普通两类归属，各自分准确 / 遮挡），标签管理，标注数据的自动保存，
COCO-Pose JSON 外部数据集的导入与回导，以及 YOLO / VOC XML / CSV / COCO-Pose JSON
四种内置格式导出。导入与导出层都留了扩展口，可接入自定义数据集格式。

## 功能

- **图片集导入**：打开文件夹批量扫描（jpg / png / bmp / webp / tiff），或选择多个图片文件
- **标注绘制**：画布内拖拽绘制矩形框；点击选中、拖拽移动、8 个控制点缩放
- **框类型**：普通框可打点，保护框（保护作物）用虚线边框标识、禁止打点；右键菜单可互相转换
- **关键点**：点工具下点击普通框内任意位置打点。点的类型是两维正交的：归属分附属点、
  普通点，每种都分准确点、遮挡点。附属关键点跟随所属框的类别槽位（如杂草1对应生长点1），
  每框至多一个，再点即移动，coco-pose-json 导出只用这种点；普通关键点每框不限数量，
  每次点击新增一个，面向 YOLO 语义，导出规则待定。画布上圆点是附属点、方点是普通点，
  实心是准确点、空心加叉是遮挡点。右键点本身弹出点菜单（切换精度、切换归属、删除该点），
  右键框弹出框菜单，只含框级操作
- **画布视图**：滚轮以光标为锚缩放，中键/右键拖拽平移，F 复位视图
- **标签管理**：创建 / 重命名 / 删除标签，从 txt 标签表批量加载，标签颜色自动分配
- **数据持久化**：标注自动保存到程序目录 `res/temp/<图片目录哈希>/annotations.json`，
  打开目录时自动合并载入（旧位置 `<图片目录>/annotations.json` 仍可读取回退）
- **外部数据集**：打开 COCO-Pose JSON 数据集（annotations/instances.json + images/），
  导入后继续标注并可原样回导；已有图片时「导入标注」按文件名合并标注框、按名称合并标签
- **标注导出**：YOLO（labels/*.txt + classes.txt）、VOC XML（Annotations/*.xml）、CSV 单文件、
  COCO-Pose JSON（annotations/instances.json + images/）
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
  点 id 导入时重新编号
- 保护框不建点（维持禁止打点与 9 零占位的不变量），全零槽位不建点

当前项目已有图片时，「导入标注」会把外部数据集按文件名合并进现有图片；
合并时点 id 重新编号避免冲突。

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
| W | 框工具（沿用上次选择：普通框 / 保护框） |
| P | 点工具（沿用上次选择：附属 / 普通 × 准确 / 遮挡） |
| F | 视图复位（适应窗口） |
| Esc | 取消当前绘制 / 取消选中 / 关闭对话框 |

## 数据格式

`annotations.json`（图片目录下，自动保存）：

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
YOLO / VOC / CSV 只是三个普通导出器。新增自定义数据集格式：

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
  annotation.h/.cpp   数据模型、annotations.json 读写、YOLO/VOC/CSV 导出实现
  import.h/.cpp   【扩展口】导入器接口 + 注册器 + 内置 COCO-Pose 导入器
  export.h/.cpp   【扩展口】导出器接口 + 注册器 + 内置导出器
  theme.h         暗色主题
```

## 本期范围说明

- 矩形框与关键点已开放；线 / 多边形标注待后续开放。
- 普通关键点的 YOLO 导出本期未接入，先完成标注与数据模型。
- 本地 AI 辅助标注本期不包含。
- 图片拖放导入依赖窗口层的拖放事件支持，本期以按钮导入为准。
