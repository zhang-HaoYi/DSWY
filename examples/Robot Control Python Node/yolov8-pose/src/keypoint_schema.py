"""类别-关键点通道的**唯一真源**（single source of truth）。

设计意图
========
本项目是 YOLOv8-Pose 的多任务变体，核心约束是**类别条件关键点**：

* 保护区作物（:data:`PROTECTED_CROPS`，默认声明只有 ``asparagus`` 芦笋）
  **只检测框，不回归关键点**；
* 草种（:data:`GRASS_SPECIES`，默认声明 ``grass_a / grass_b / grass_c``）
  **各自独占一条关键点通道**（slot），互不共享。

类别表是**单一声明表**：增删保护作物 / 草种只需修改 ``PROTECTED_CROPS`` 与
``GRASS_SPECIES`` 两个元组，其余常量（``CLASS_NAMES`` / ``CLASS_KEYPOINT_SLOT`` /
``KPT_SHAPE`` / ``FLIP_IDX`` / ``CLASS_COLORS`` / ``KEYPOINT_SLOT_MEANINGS`` 等）
全部由声明派生，并在导入期由 :func:`assert_schema_consistent` 强制自洽（fail fast）。

因此关键点张量的第 ``k`` 个 slot 只对**唯一一个**类别有意义。任何模块（数据生成、
训练 loss 掩码、后处理 gather、指标计算、ONNX 导出校验）都**必须**从本模块取类别号
与 slot 映射，**不得硬编码 0/1/2/3 或 slot 下标**。硬编码的直接后果是跨种错配：草种 A
的点被当作草种 B 的主茎点，激光会打到错误位置。

关键点语义
==========
每个 slot 对应的物理点是**主茎基部 / 生长点**——即激光能量能有效破坏整株的那个点。
**不是叶片中心、不是包围框中心**。这一点必须在数据标注、后处理与文档中保持一致，
否则 ``allowed_offset`` 的几何含义全部失效。

vis 约定
========
``kpt_shape = (M, 3)``（M = 草种数量，默认声明下为 ``(3, 3)``），每个关键点三元组为 ``(x, y, visibility)``，坐标归一化到
``[0, 1]``。visibility 取值：

=====  =====  ====================================================
常量   值     含义
=====  =====  ====================================================
VIS_ABSENT   0  该 slot 对本类别无意义 / 点不可见 —— 训练时被
                ultralytics 的 ``kpt_mask = (vis != 0)`` 天然屏蔽梯度
VIS_PRESENT  1  **本类别的有效主茎点**（噪声数据生成器统一写这个值）
VIS_OCCLUDED 2  COCO 语义「标注了但被遮挡」；仅作语义对照常量，
                YOLO 侧只接受 0/1（txt 里 v=2 判 FAIL）
=====  =====  ====================================================

项目内的统一口径是 **只用 0 与 1**：非本类 slot 写 0，本类 slot 写 1。
``2`` 是 COCO 通用语义里的「标注了但被遮挡 / 不可见」。本模块保留 ``VIS_OCCLUDED = 2``
**仅作 COCO 语义对照常量**（``VIS_VALUES = (0, 1, 2)`` 是 schema 层定义，不等于校验器放行）。
**本项目 YOLO 侧只产出、只接受 ``0`` / ``1``**：``scripts/verify_dataset_format.py`` 的
``ALLOWED_VIS = (0, 1)``，YOLO txt 里出现 ``v=2`` 会被数据集校验器判 FAIL；
外部 COCO-Pose 数据进入本项目链路前，``v=2`` 必须先**降为 ``1``**。
"""

from __future__ import annotations

from typing import Final

__all__ = [
    # ---- 异常 ----
    "KeypointSchemaError",
    # ---- 单一声明表（类别表唯一真源）----
    "PROTECTED_CROPS",
    "GRASS_SPECIES",
    # ---- 派生类别表 ----
    "CLASS_NAMES",
    "NUM_CLASSES",
    "CLASS_IDS",
    "PROTECTED_CLASS_IDS",
    "GRASS_CLASS_IDS",
    "protected_class_ids",
    "grass_class_ids",
    "PROTECTED_NAMES",
    "GRASS_NAMES",
    "CLASS_COLORS",
    # ---- 历史便捷别名（默认表下与派生值逐位一致；非默认表下语义失效，见各定义处 docstring）----
    "CLASS_ASPARAGUS",
    "CLASS_GRASS_A",
    "CLASS_GRASS_B",
    "CLASS_GRASS_C",
    "ASPARAGUS_CLASS_IDS",
    # ---- 关键点形状 ----
    "KPT_SHAPE",
    "NUM_KEYPOINTS",
    "KEYPOINT_DIM",
    "KEYPOINT_MEANING",
    "KEYPOINT_SLOT_MEANINGS",
    # ---- vis 约定 ----
    "VIS_ABSENT",
    "VIS_PRESENT",
    "VIS_OCCLUDED",
    "VIS_VALUES",
    "DEFAULT_PRESENT_VIS",
    # ---- slot 映射 ----
    "CLASS_KEYPOINT_SLOT",
    "SLOT_CLASS",
    "FLIP_IDX",
    # ---- 类别名/ID 互查 ----
    "class_id",
    "class_name",
    "check_class_id",
    "is_grass",
    "is_protected",
    "has_keypoints",
    "class_ids_with_keypoints",
    # ---- slot 查询 ----
    "keypoint_slot",
    "class_for_slot",
    "check_slot",
    # ---- 一致性断言（T11/D6）----
    "check_schema_consistency",
    "assert_schema_consistent",
    # ---- 模板与校验 ----
    "visibility_template",
    "check_visibility",
    "visibility_is_valid",
    "validate_instance",
    "validate_visibility_row",
    # ---- 数据集描述 ----
    "dataset_names",
    "dataset_yaml_dict",
]


class KeypointSchemaError(ValueError):
    """类别号 / slot / vis 违反本模块定义的约定。"""


# ---------------------------------------------------------------------------
# 类别表：顺序即 class_id
# ---------------------------------------------------------------------------

# ---------------------------------------------------------------------------
# ★ 单一声明表（类别表唯一真源，C1）
#
# 增删保护作物 / 草种 **只改这两个元组**，其余常量全部由下方派生并在导入期
# 由 check_schema_consistency 强制自洽。声明顺序即 class_id：保护区作物在前、
# 草种在后（labeler 快捷键 1-9 动态映射依赖保护区前缀天然居前）。
#
# 默认声明 = asparagus + grass_a/b/c：现有 data/ 与已训练权重的口径不变。
# ---------------------------------------------------------------------------

#: 保护区作物名（只检测框、永不产生关键点、永不是打击对象）。顺序即 class_id 前缀。
PROTECTED_CROPS: Final[tuple[str, ...]] = ("asparagus",)
#: 草种名（各自独占一条关键点 slot）。顺序即保护区之后的 class_id 后缀。
GRASS_SPECIES: Final[tuple[str, ...]] = ("grass_a", "grass_b", "grass_c")


# ---------------------------------------------------------------------------
# 派生类别表（不得手写，改表只动上面两个声明元组）
# ---------------------------------------------------------------------------

#: 类别名，**元组下标即 class_id**（保护区前缀 + 草种后缀拼接；顺序不可调整，改了就是换数据集）
CLASS_NAMES: Final[tuple[str, ...]] = PROTECTED_CROPS + GRASS_SPECIES

#: 类别总数
NUM_CLASSES: Final[int] = len(CLASS_NAMES)

#: 全部合法 class_id
CLASS_IDS: Final[tuple[int, ...]] = tuple(range(NUM_CLASSES))

#: 保护区作物数量 N_p 与草种数量 M（草种数量 = 关键点数量）
NUM_PROTECTED: Final[int] = len(PROTECTED_CROPS)
NUM_GRASS: Final[int] = len(GRASS_SPECIES)

#: 保护区作物的 class_id 区间（前缀，恒为 ``range(NUM_PROTECTED)``）
PROTECTED_CLASS_IDS: Final[tuple[int, ...]] = tuple(range(NUM_PROTECTED))
#: 草种的 class_id 区间（后缀，恒为 ``range(NUM_PROTECTED, NUM_CLASSES)``）
GRASS_CLASS_IDS: Final[tuple[int, ...]] = tuple(range(NUM_PROTECTED, NUM_CLASSES))

#: 保护区作物名元组 / 草种名元组（按 class_id 顺序）
PROTECTED_NAMES: Final[tuple[str, ...]] = PROTECTED_CROPS
GRASS_NAMES: Final[tuple[str, ...]] = GRASS_SPECIES


def protected_class_ids() -> tuple[int, ...]:
    """保护区作物 class_id 集合（按 class_id 顺序）。

    函数形态（而非元组常量）是 T1 的契约：调用方一律经本入口取保护区集合，
    不缓存结果——将来声明表扩类时取到的总是最新派生值。
    """
    return PROTECTED_CLASS_IDS


def grass_class_ids() -> tuple[int, ...]:
    """草种 class_id 集合（按 class_id 顺序）。与 :func:`protected_class_ids` 同一纪律。"""
    return GRASS_CLASS_IDS


# ---------------------------------------------------------------------------
# 历史便捷别名（默认声明下与派生值逐位一致，既有调用方零改动）
#
# ★ 非默认声明表下这些名字**语义失效**：
#   * ``CLASS_ASPARAGUS`` / ``ASPARAGUS_CLASS_IDS``：仅当「默认表第 0 类保护区
#     作物是芦笋」时才有意义；换成其它保护区作物组合后它们不再指向任何真实类别。
#   * ``CLASS_GRASS_A/B/C``：仅当草种名恰为 grass_a/b/c 时按名命中，否则为 ``-1``。
#   新代码请改用 :func:`protected_class_ids` / :func:`grass_class_ids` 与
#   ``class_id(name)`` 按名互查。
# ---------------------------------------------------------------------------

def _name_or_minus_one(name: str) -> int:
    """按名查 id，查不到返回 -1（历史别名在非默认表下的「诚实缺失」）。

    此处不能调用下方定义的 :func:`class_id`（模块级执行顺序在前），
    改用 ``CLASS_NAMES.index`` 内联等价实现。
    """
    try:
        return CLASS_NAMES.index(name)
    except ValueError:
        return -1


#: 芦笋的 class_id（= ``class_id("asparagus")``；默认表第 0 类，非默认表无意义）
CLASS_ASPARAGUS: Final[int] = _name_or_minus_one("asparagus")
#: 草种 A / B / C 的 class_id（按名查，非默认表下找不到即 -1）
CLASS_GRASS_A: Final[int] = _name_or_minus_one("grass_a")
CLASS_GRASS_B: Final[int] = _name_or_minus_one("grass_b")
CLASS_GRASS_C: Final[int] = _name_or_minus_one("grass_c")
#: 无关键点的类别集合的历史别名（= protected_class_ids()，仅默认表下语义准确）
ASPARAGUS_CLASS_IDS: Final[tuple[int, ...]] = PROTECTED_CLASS_IDS


#: 各类别在噪声数据/可视化中的 BGR 颜色（仅用于人眼目检，不参与任何计算）。
#: 放在 schema 里是为了「同类别永远同色」，避免各脚本各写一套。
#: 派生规则：保护区作物循环使用绿色系，草种循环使用 (红, 蓝, 黄, 品红, 青)；
#: 默认声明下 4 类的取值与 T1 之前的手写表逐位一致。
_PROTECTED_PALETTE: Final[tuple[tuple[int, int, int], ...]] = ((0, 200, 0), (0, 160, 0), (0, 120, 0))
_GRASS_PALETTE: Final[tuple[tuple[int, int, int], ...]] = (
    (0, 0, 255),  # 红
    (255, 0, 0),  # 蓝
    (0, 220, 255),  # 黄
    (255, 0, 255),  # 品红
    (255, 255, 0),  # 青
)
CLASS_COLORS: Final[dict[int, tuple[int, int, int]]] = {
    cid: (_PROTECTED_PALETTE[cid] if cid < NUM_PROTECTED else _GRASS_PALETTE[cid - NUM_PROTECTED])
    for cid in CLASS_IDS
}


# ---------------------------------------------------------------------------
# 关键点形状与语义
# ---------------------------------------------------------------------------

#: ``(关键点数, 每点维度)`` —— ultralytics dataset.yaml 的 ``kpt_shape``；
#: 关键点数 = 草种数量 M（每个草种独占一条 slot）
KPT_SHAPE: Final[tuple[int, int]] = (NUM_GRASS, 3)

#: 关键点数量（= 草种数量）
NUM_KEYPOINTS: Final[int] = KPT_SHAPE[0]

#: 每个关键点的维度：x, y, visibility
KEYPOINT_DIM: Final[int] = KPT_SHAPE[1]

#: 关键点语义（一句话版本，用于日志/文档/断言消息）
KEYPOINT_MEANING: Final[str] = "主茎基部/生长点（激光有效破坏点），不是叶片中心"

#: 每个 slot 的语义，下标即 slot（slot k 属于第 k 个草种，由声明表派生）
KEYPOINT_SLOT_MEANINGS: Final[tuple[str, ...]] = tuple(
    f"slot {slot} = {name} 的主茎基部（{KEYPOINT_MEANING}）" for slot, name in enumerate(GRASS_SPECIES)
)


# ---------------------------------------------------------------------------
# vis 约定
# ---------------------------------------------------------------------------

#: 该 slot 对本类别无意义 / 点不可见；ultralytics 用它屏蔽 kpt 梯度
VIS_ABSENT: Final[int] = 0
#: 本类别有效主茎点（生成器统一写这个值）
VIS_PRESENT: Final[int] = 1
#: COCO 语义「标注了但被遮挡」；仅作语义对照常量，YOLO 侧只接受 0/1（v=2 判 FAIL）
VIS_OCCLUDED: Final[int] = 2

#: 全部合法 vis 取值
VIS_VALUES: Final[tuple[int, ...]] = (VIS_ABSENT, VIS_PRESENT, VIS_OCCLUDED)

#: 本项目写盘时使用的「有点」取值（唯一口径）
DEFAULT_PRESENT_VIS: Final[int] = VIS_PRESENT


# ---------------------------------------------------------------------------
# 种特异 slot 映射
# ---------------------------------------------------------------------------

#: ``class_id -> 占用的关键点 slot``；``None`` 表示该类别不回归关键点。
#: 保护区作物映射到 None 是**核心设计**，任何模块都不许把它改成 0..M-1；
#: 草种按声明顺序各占 slot 0..M-1。
CLASS_KEYPOINT_SLOT: Final[dict[int, int | None]] = {
    **{cid: None for cid in PROTECTED_CLASS_IDS},
    **{cid: offset for offset, cid in enumerate(GRASS_CLASS_IDS)},
}

#: ``slot -> 拥有该 slot 的 class_id``（``CLASS_KEYPOINT_SLOT`` 的反向索引）
SLOT_CLASS: Final[dict[int, int]] = {slot: cls for cls, slot in CLASS_KEYPOINT_SLOT.items() if slot is not None}

#: 水平翻转时 M 个 slot 的对应关系。
#: 每个 slot 只属于一个类别、且只有一个点（主茎基部，左右近似对称），
#: 翻转不会把某个草种的点变成另一个草种的点，所以映射是恒等 ``range(M)``。
#: ultralytics 要求其长度等于 ``kpt_shape[0]``，且为空会关掉 fliplr/flipud 增强。
FLIP_IDX: Final[tuple[int, ...]] = tuple(range(NUM_KEYPOINTS))


# ---------------------------------------------------------------------------
# 类别名 / ID 互查
# ---------------------------------------------------------------------------


def check_class_id(class_id: int) -> int:
    """校验 class_id 合法性并原样返回（便于链式调用）。"""
    if isinstance(class_id, bool) or not isinstance(class_id, int):
        raise KeypointSchemaError(f"class_id 必须是 int，收到 {type(class_id).__name__}: {class_id!r}")
    if class_id not in CLASS_IDS:
        raise KeypointSchemaError(f"class_id 越界: {class_id}，合法范围 0..{NUM_CLASSES - 1}（{CLASS_NAMES}）")
    return class_id


def class_id(name: str) -> int:
    """类别名 -> class_id。"""
    if not isinstance(name, str):
        raise KeypointSchemaError(f"类别名必须是 str，收到 {type(name).__name__}: {name!r}")
    try:
        return CLASS_NAMES.index(name)
    except ValueError:
        raise KeypointSchemaError(f"未知类别名 {name!r}，合法值: {CLASS_NAMES}") from None


def class_name(class_id: int) -> str:
    """class_id -> 类别名。"""
    return CLASS_NAMES[check_class_id(class_id)]


def is_grass(class_id: int) -> bool:
    """该类别是否属于草种（即是否回归关键点）。"""
    return check_class_id(class_id) in GRASS_CLASS_IDS


def is_protected(class_id: int) -> bool:
    """该类别是否属于保护区作物（只检测框、永不产生关键点、永不是打击对象）。"""
    return check_class_id(class_id) in PROTECTED_CLASS_IDS


def has_keypoints(class_id: int) -> bool:
    """该类别是否有关键点。保护区作物（含芦笋）返回 False。"""
    return CLASS_KEYPOINT_SLOT[check_class_id(class_id)] is not None


def class_ids_with_keypoints() -> tuple[int, ...]:
    """所有有关键点的类别（按 slot 顺序）。"""
    return GRASS_CLASS_IDS


# ---------------------------------------------------------------------------
# slot 查询
# ---------------------------------------------------------------------------


def keypoint_slot(class_id: int) -> int | None:
    """返回该类别占用的关键点 slot 索引；无关键点的类别（芦笋）返回 ``None``。"""
    return _validated_slot(check_class_id(class_id))


def _validated_slot(class_id: int) -> int | None:
    """取该类别占用的 slot，并**当场校验它在 [0, NUM_KEYPOINTS) 内**。

    内部统一入口（T11/D6）：``visibility_template`` 与 ``check_visibility`` 都走这里，
    于是越界 slot 一律抛 :class:`KeypointSchemaError`，而不是
    「静默返回全 0 模板」或 ``IndexError: list index out of range``。
    """
    slot = CLASS_KEYPOINT_SLOT[class_id]
    if slot is None:
        return None
    if isinstance(slot, bool) or not isinstance(slot, int) or not (0 <= slot < NUM_KEYPOINTS):
        raise KeypointSchemaError(
            f"类别 {class_id}（{CLASS_NAMES[class_id]}）的 slot={slot!r} 非法："
            f"必须是 [0, {NUM_KEYPOINTS}) 内的 int（NUM_KEYPOINTS = KPT_SHAPE[0] = {KPT_SHAPE[0]}）"
        )
    return slot


def class_for_slot(slot: int) -> int:
    """返回拥有该 slot 的 class_id。"""
    check_slot(slot)
    return SLOT_CLASS[slot]


def check_slot(slot: int) -> int:
    """校验 slot 合法性并原样返回。"""
    if isinstance(slot, bool) or not isinstance(slot, int):
        raise KeypointSchemaError(f"slot 必须是 int，收到 {type(slot).__name__}: {slot!r}")
    if slot not in SLOT_CLASS:
        raise KeypointSchemaError(f"slot 越界: {slot}，合法范围 0..{NUM_KEYPOINTS - 1}")
    return slot


# ---------------------------------------------------------------------------
# slot 集合一致性（T11/D6：把「静默降级 / IndexError」变成显式失败）
# ---------------------------------------------------------------------------
def check_schema_consistency() -> dict[str, object]:
    """校验 ``CLASS_KEYPOINT_SLOT`` / ``SLOT_CLASS`` / ``NUM_KEYPOINTS`` 三者自洽。

    为什么需要它（T11/D6 实测的两种失败形态）
    ========================================
    修复前若 ``CLASS_KEYPOINT_SLOT`` 里出现越界 slot（手误改表、扩类时漏改
    ``KPT_SHAPE``），两条路径都不会给出有意义的错误：

    * :func:`visibility_template` **静默返回全 0**（``i == slot`` 永不成立），
      标注因此变成「芦笋式」的零关键点，训练时该类别彻底失去 pose 监督，
      而没有任何报错；
    * :func:`check_visibility` 抛的是 ``IndexError: list index out of range``，
      调用方按 ``KeypointSchemaError`` 去 catch 时接不住。

    本函数把以下不变量一次性查清，任一不满足抛 :class:`KeypointSchemaError`：

    1. ``CLASS_NAMES`` == ``PROTECTED_CROPS + GRASS_SPECIES``（声明表即真源）；
    2. ``CLASS_KEYPOINT_SLOT`` 的键集合 == ``CLASS_IDS``（不许漏类、不许凭空多类）；
    3. 所有非 None slot 都是 ``int``（不是 bool）且落在 ``[0, NUM_KEYPOINTS)``；
    4. 非 None slot **互不重复**（一个 slot 只能属一个类别）；
    5. ``SLOT_CLASS`` 与 ``CLASS_KEYPOINT_SLOT`` 互为反查；
    6. ``FLIP_IDX`` 长度 == ``NUM_KEYPOINTS``、是 ``range(NUM_KEYPOINTS)`` 的排列、
       且不把某个 slot 翻到别的类别（本项目的恒等映射必须保持恒等）；
    7. **保护区前缀连续性**：保护区作物 class_id 恰为前缀 ``range(NUM_PROTECTED)``、
       每个保护区作物 slot 均 None、草种 class_id 恰为后缀
       ``range(NUM_PROTECTED, NUM_CLASSES)``（labeler 快捷键 1-9 动态映射与
       训练侧翻转语义都依赖这个布局）；
    8. **草种 slot 连续性**：M 个草种按 class_id 顺序恰好占用 slot 0..M-1，
       与 ``KPT_SHAPE = (M, 3)`` / ``FLIP_IDX = identity(M)`` 互相锁定
       （``len(GRASS_CLASS_IDS) == NUM_KEYPOINTS`` 是其中一部分）。

    Returns
    -------
    dict
        校验通过的摘要（供日志/用例断言，不参与任何安全判定）。
    """
    problems: list[str] = []

    # 1) 声明表即真源：CLASS_NAMES 必须等于两个声明元组的前后缀拼接
    if CLASS_NAMES != PROTECTED_CROPS + GRASS_SPECIES:
        problems.append(
            f"CLASS_NAMES={CLASS_NAMES} != PROTECTED_CROPS + GRASS_SPECIES = {PROTECTED_CROPS + GRASS_SPECIES}"
        )
    if len(set(CLASS_NAMES)) != len(CLASS_NAMES):
        dup = sorted({n for n in CLASS_NAMES if CLASS_NAMES.count(n) > 1})
        problems.append(f"类别名重复: {dup}（类别名必须唯一，class_id(name) 互查依赖它）")

    # 2) 键集合
    keys = set(CLASS_KEYPOINT_SLOT)
    if keys != set(CLASS_IDS):
        missing = sorted(set(CLASS_IDS) - keys)
        extra = sorted(keys - set(CLASS_IDS))
        problems.append(f"CLASS_KEYPOINT_SLOT 键集合 != CLASS_IDS（缺 {missing}，多 {extra}）")

    # 3) 取值范围
    used: dict[int, int] = {}
    for cid, slot in CLASS_KEYPOINT_SLOT.items():
        if slot is None:
            continue
        if isinstance(slot, bool) or not isinstance(slot, int):
            problems.append(
                f"CLASS_KEYPOINT_SLOT[{cid}]={slot!r} 必须是 int 或 None，"
                f"收到 {type(slot).__name__}"
            )
            continue
        if not (0 <= slot < NUM_KEYPOINTS):
            problems.append(
                f"CLASS_KEYPOINT_SLOT[{cid}]={slot} 越界：必须在 [0, {NUM_KEYPOINTS}) 内"
                f"（NUM_KEYPOINTS = KPT_SHAPE[0] = {KPT_SHAPE[0]}）"
            )
            continue
        # 4) 唯一性
        if slot in used:
            problems.append(
                f"slot {slot} 被多个类别占用：class {used[slot]} 与 class {cid}"
                "（一个 slot 只能属一个类别，否则跨种串通道）"
            )
        else:
            used[slot] = cid

    # 5) SLOT_CLASS 反查一致
    expect_slot_class = {s: c for c, s in CLASS_KEYPOINT_SLOT.items() if s is not None}
    if SLOT_CLASS != expect_slot_class:
        problems.append(
            f"SLOT_CLASS 与 CLASS_KEYPOINT_SLOT 的反查不一致：{SLOT_CLASS} != {expect_slot_class}"
        )

    # 6) FLIP_IDX
    if len(FLIP_IDX) != NUM_KEYPOINTS:
        problems.append(f"FLIP_IDX 长度 {len(FLIP_IDX)} != NUM_KEYPOINTS {NUM_KEYPOINTS}")
    elif sorted(FLIP_IDX) != list(range(NUM_KEYPOINTS)):
        problems.append(f"FLIP_IDX={FLIP_IDX} 不是 0..{NUM_KEYPOINTS - 1} 的排列")
    else:
        for i, j in enumerate(FLIP_IDX):
            ci, cj = SLOT_CLASS.get(i), SLOT_CLASS.get(j)
            if ci != cj:
                problems.append(f"FLIP_IDX 把 slot {i}（class {ci}）翻到 slot {j}（class {cj}）")

    # 7) 保护区前缀连续性：保护区 = class_id 前缀且 slot 全 None，草种 = 后缀
    expect_protected = tuple(range(NUM_PROTECTED))
    expect_grass = tuple(range(NUM_PROTECTED, NUM_CLASSES))
    if PROTECTED_CLASS_IDS != expect_protected or GRASS_CLASS_IDS != expect_grass:
        problems.append(
            f"保护区/草种 id 区间不连续：PROTECTED_CLASS_IDS={PROTECTED_CLASS_IDS}"
            f"（应为 {expect_protected}），GRASS_CLASS_IDS={GRASS_CLASS_IDS}（应为 {expect_grass}）"
        )
    for cid in PROTECTED_CLASS_IDS:
        if cid < len(CLASS_KEYPOINT_SLOT) and CLASS_KEYPOINT_SLOT.get(cid) is not None:
            problems.append(
                f"保护区作物 class {cid}（{CLASS_NAMES[cid]}）slot={CLASS_KEYPOINT_SLOT.get(cid)!r} "
                "必须为 None（保护区作物永不产生关键点，红线 C2）"
            )
    if any(cid not in CLASS_KEYPOINT_SLOT for cid in PROTECTED_CLASS_IDS):
        problems.append("保护区作物 class_id 不在 CLASS_KEYPOINT_SLOT 中")
    grass_cids = tuple(cid for cid in CLASS_KEYPOINT_SLOT if CLASS_KEYPOINT_SLOT[cid] is not None)
    if grass_cids != expect_grass:
        problems.append(
            f"有关键点的类别集合 {grass_cids} != 草种后缀 {expect_grass}"
            "（保护区作物不得占用 slot，草种必须全部回归关键点）"
        )

    # 8) 草种 slot 连续性：草种按 class_id 顺序恰好占用 slot 0..M-1
    if len(GRASS_CLASS_IDS) != NUM_KEYPOINTS:
        problems.append(
            f"草种数量 {len(GRASS_CLASS_IDS)} != NUM_KEYPOINTS {NUM_KEYPOINTS}"
            "（每个草种独占一条 slot，KPT_SHAPE[0] 必须等于草种数）"
        )
    grass_sorted = sorted(CLASS_KEYPOINT_SLOT.items(), key=lambda kv: kv[0])
    expect_grass_slots = tuple(cid for cid, slot in grass_sorted if slot is not None)
    got_grass_slots = tuple(
        cid for cid, _ in grass_sorted if isinstance((s := CLASS_KEYPOINT_SLOT[cid]), int) and not isinstance(s, bool)
    )
    if got_grass_slots != expect_grass_slots:
        problems.append(f"占用 slot 的类别集合 {got_grass_slots} != 期望 {expect_grass_slots}")
    if sorted(used) != list(range(len(used))):
        problems.append(f"草种 slot 不连续: 占用了 {sorted(used)}，应为 0..{len(used) - 1}")

    if problems:
        raise KeypointSchemaError(
            "类别-关键点 schema 自洽性校验失败（任一问题都会让越界 slot 静默降级或抛 IndexError）：\n  - "
            + "\n  - ".join(problems)
        )
    return {
        "num_classes": NUM_CLASSES,
        "num_keypoints": NUM_KEYPOINTS,
        "num_protected": NUM_PROTECTED,
        "num_grass": NUM_GRASS,
        "protected_class_ids": list(PROTECTED_CLASS_IDS),
        "grass_class_ids": list(GRASS_CLASS_IDS),
        "kpt_shape": list(KPT_SHAPE),
        "slots_in_use": dict(sorted(used.items())),
        "unused_slots": [s for s in range(NUM_KEYPOINTS) if s not in used],
        "flip_idx": list(FLIP_IDX),
    }


def assert_schema_consistent() -> dict[str, object]:
    """:func:`check_schema_consistency` 的别名，语义上强调「这是模块级不变量」。"""
    return check_schema_consistency()


#: 模块导入时立即自检：schema 不自洽就不允许任何模块继续跑（fail fast）。
#:
#: 为什么放在导入期而不是等调用方主动调用：``visibility_template`` /
#: ``check_visibility`` 的越界路径是**静默降级**（全 0 模板）或 ``IndexError``，
#: 靠调用方自觉检查不可靠 —— 数据生成器、loss 掩码、后处理 gather 三个消费者
#: 谁忘了查都会带着错表跑完整个训练。
_SCHEMA_SUMMARY: Final[dict[str, object]] = check_schema_consistency()


# ---------------------------------------------------------------------------
# 模板与校验
# ---------------------------------------------------------------------------


def visibility_template(class_id: int, present: int = DEFAULT_PRESENT_VIS) -> tuple[int, ...]:
    """生成该类别一条标注的 visibility 模板（长度 = NUM_KEYPOINTS）。

    本类 slot 写 ``present``，其余 slot 写 ``VIS_ABSENT``；
    保护区作物没有 slot，返回全 0 —— 这正是「保护作物不回归关键点」在标注上的体现。

    >>> visibility_template(CLASS_ASPARAGUS)
    (0, 0, 0)
    >>> visibility_template(CLASS_GRASS_B)
    (0, 1, 0)
    """
    check_class_id(class_id)
    if present not in VIS_VALUES or present == VIS_ABSENT:
        raise KeypointSchemaError(f"present 必须是 {VIS_PRESENT} 或 {VIS_OCCLUDED}，收到 {present!r}")
    # ★ 走 _validated_slot（T11/D6）：越界 slot 抛 KeypointSchemaError，
    #   不再静默返回全 0（那会让该类别在标注上退化成「芦笋式」零关键点）。
    slot = _validated_slot(class_id)
    return tuple(present if i == slot else VIS_ABSENT for i in range(NUM_KEYPOINTS))


def visibility_is_valid(class_id: int, vis) -> bool:
    """vis 序列对该类别是否合法（不抛异常版本）。"""
    try:
        check_visibility(class_id, vis)
    except KeypointSchemaError:
        return False
    return True


def check_visibility(class_id: int, vis) -> None:
    """校验一条标注的 vis 是否合法，不合法抛 :class:`KeypointSchemaError`。

    规则（对应硬约束 C3 的「跨种不得串通道」）：

    * 长度必须等于 ``NUM_KEYPOINTS``，取值必须都在 ``VIS_VALUES`` 内；
    * 芦笋：三个 slot 全为 ``VIS_ABSENT``；
    * 草种：**只有本类 slot 非 0**，其余 slot 必须为 0；本类 slot 不得为 0
      （草种样本必须给出主茎点）。
    """
    check_class_id(class_id)
    values = list(vis)
    if len(values) != NUM_KEYPOINTS:
        raise KeypointSchemaError(f"vis 长度必须是 {NUM_KEYPOINTS}，收到 {len(values)}: {values}")
    for i, v in enumerate(values):
        if isinstance(v, bool) or not isinstance(v, int) or v not in VIS_VALUES:
            raise KeypointSchemaError(f"vis[{i}]={v!r} 非法，只允许 {VIS_VALUES}")
    slot = _validated_slot(class_id)  # T11/D6：越界 slot 抛 KeypointSchemaError（不是 IndexError）
    if slot is None:
        if any(v != VIS_ABSENT for v in values):
            raise KeypointSchemaError(
                f"类别 {class_id}（{CLASS_NAMES[class_id]}）不回归关键点，vis 必须全为 {VIS_ABSENT}，收到 {values}"
            )
        return
    if values[slot] == VIS_ABSENT:
        raise KeypointSchemaError(
            f"类别 {class_id}（{CLASS_NAMES[class_id]}）必须在本类 slot {slot} 上给出主茎点，vis 收到 {values}"
        )
    others = {i: v for i, v in enumerate(values) if i != slot and v != VIS_ABSENT}
    if others:
        raise KeypointSchemaError(
            f"类别 {class_id}（{CLASS_NAMES[class_id]}）只允许 slot {slot} 非 0，"
            f"但 {others} 也非 0（跨种串通道）: {values}"
        )


def validate_visibility_row(row, *, expect_class: int | None = None) -> list[str]:
    """校验一行 YOLO-Pose 标注，返回问题列表（空 = 通过）。

    ``row`` 是 ``class cx cy w h x1 y1 v1 x2 y2 v2 x3 y3 v3`` 这一整行的空白分隔字段
    （list[str] 或单个字符串均可）。**行内的 class 字段是权威类别**；``expect_class``
    若给出，则额外要求行内 class 与它一致（用于「这张图这个位置本应是 X 类」的交叉核对）。
    """
    fields = row.split() if isinstance(row, str) else list(row)
    expected = 5 + NUM_KEYPOINTS * KEYPOINT_DIM
    if len(fields) != expected:
        return [f"字段数 {len(fields)} != {expected}（YOLO-Pose 需要 class + 4 框参数 + {NUM_KEYPOINTS}×(x,y,vis)）"]
    problems: list[str] = []
    try:
        cls = int(float(fields[0]))
    except ValueError:
        return [f"class 字段无法解析: {fields[0]!r}"]
    if cls not in CLASS_IDS:
        return [f"class_id 越界: {cls}"]
    if expect_class is not None and cls != expect_class:
        problems.append(f"行内 class {cls} != 期望 {expect_class}")
    vis = []
    for k in range(NUM_KEYPOINTS):
        raw = fields[5 + k * KEYPOINT_DIM + 2]
        try:
            v = float(raw)
        except ValueError:
            problems.append(f"slot {k} 的 vis 无法解析: {raw!r}")
            continue
        if v != int(v):
            problems.append(f"slot {k} 的 vis 非整数: {v}")
            continue
        vis.append(int(v))
    if len(vis) == NUM_KEYPOINTS:
        try:
            check_visibility(cls, vis)
        except KeypointSchemaError as exc:
            problems.append(str(exc))
    return problems


def validate_instance(
    class_id: int,
    kpts,
    *,
    check_coords: bool = True,
    strict_zero_padding: bool = True,
    coord_tol: float = 1e-6,
) -> list[str]:
    """校验一个目标的完整关键点块，返回问题列表（空 = 通过）。

    Parameters
    ----------
    class_id:
        目标类别。
    kpts:
        ``[(x, y, vis), ...]``，长度必须为 ``NUM_KEYPOINTS``，坐标已归一化。
    check_coords:
        是否检查坐标落在 ``[0, 1]``（增强后的数据可能略微越界，可关闭）。
    strict_zero_padding:
        是否要求 vis 为 0 的 slot 坐标必须写成 0（磁盘标注口径）。
    coord_tol:
        坐标越界容差。
    """
    problems: list[str] = []
    try:
        check_class_id(class_id)
    except KeypointSchemaError as exc:
        return [str(exc)]
    points = [tuple(p) for p in kpts]
    if len(points) != NUM_KEYPOINTS:
        return [f"关键点数量 {len(points)} != {NUM_KEYPOINTS}"]
    vis: list[int] = []
    for i, p in enumerate(points):
        if len(p) != KEYPOINT_DIM:
            problems.append(f"slot {i} 维度 {len(p)} != {KEYPOINT_DIM}")
            continue
        x, y, v = p
        vis.append(int(v))
        if check_coords:
            for axis, val in (("x", x), ("y", y)):
                if not (0.0 - coord_tol <= float(val) <= 1.0 + coord_tol):
                    problems.append(f"slot {i} {axis}={val} 超出 [0, 1]")
        if strict_zero_padding and int(v) == VIS_ABSENT and (float(x) != 0.0 or float(y) != 0.0):
            problems.append(f"slot {i} vis=0 但坐标未写 0: ({x}, {y})")
    if len(vis) == NUM_KEYPOINTS:
        try:
            check_visibility(class_id, vis)
        except KeypointSchemaError as exc:
            problems.append(str(exc))
    return problems


# ---------------------------------------------------------------------------
# 数据集描述（dataset.yaml 的唯一来源）
# ---------------------------------------------------------------------------


def dataset_names() -> dict[int, str]:
    """``{class_id: name}``，直接写进 dataset.yaml 的 ``names``。"""
    return dict(enumerate(CLASS_NAMES))


def dataset_yaml_dict(
    data_path: str,
    *,
    train: str = "images/train",
    val: str = "images/val",
) -> dict:
    """生成 ultralytics 的 dataset.yaml 内容字典。

    ``kpt_shape`` / ``flip_idx`` / ``names`` 全部来自本模块，**不允许手写**。

    Parameters
    ----------
    data_path:
        数据根目录的绝对路径。
    train, val:
        相对 ``data_path`` 的图像子目录。
    """
    return {
        "path": str(data_path),
        "train": train,
        "val": val,
        "kpt_shape": list(KPT_SHAPE),
        "flip_idx": list(FLIP_IDX),
        "nc": NUM_CLASSES,
        "names": dataset_names(),
    }


if __name__ == "__main__":  # 人类可读的自述，便于快速核对
    print(f"类别表（顺序即 class_id）: {dict(enumerate(CLASS_NAMES))}")
    print(f"KPT_SHAPE = {KPT_SHAPE}（{NUM_KEYPOINTS} 个点 × (x, y, vis)）")
    print(f"关键点语义: {KEYPOINT_MEANING}")
    print("slot 映射:")
    for cid, name in enumerate(CLASS_NAMES):
        slot = CLASS_KEYPOINT_SLOT[cid]
        print(f"  class {cid} {name:10s} -> slot {slot}  vis 模板 {visibility_template(cid)}")
    print(f"FLIP_IDX = {list(FLIP_IDX)}")
