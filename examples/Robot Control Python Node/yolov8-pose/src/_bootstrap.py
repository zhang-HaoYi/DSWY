"""把项目内 vendored ``third_party`` 插到 ``sys.path[0]``。

目的
----
``third_party/ultralytics`` 是 site-packages 中 ultralytics 的原样副本（T1 阶段
不做任何修改）。本模块保证 ``import ultralytics`` 解析到这份 vendored 副本，
而不是 site-packages 里的那份。

用法
----
    import src._bootstrap  # 导入即生效
    import ultralytics

    # 或者显式调用（幂等）：
    from src._bootstrap import ensure_vendored_ultralytics
    ensure_vendored_ultralytics()

注意
----
* 若 ``ultralytics`` 已经被导入且解析到了第三方路径，本模块会把它从
  ``sys.modules`` 中清除（连同 ``ultralytics.*`` 子模块），以便下次导入走
  vendored 副本。已持有旧模块对象的代码不受影响。
* 本模块不修改 vendored 目录里的任何文件。
"""

from __future__ import annotations

import sys
from pathlib import Path

#: 项目根目录（本文件位于 ``<root>/src/_bootstrap.py``）
PROJECT_ROOT = Path(__file__).resolve().parent.parent
#: vendored 第三方包目录
THIRD_PARTY_DIR = PROJECT_ROOT / "third_party"
#: vendored ultralytics 包目录
VENDORED_ULTRALYTICS_DIR = THIRD_PARTY_DIR / "ultralytics"

_VENDORED_PREFIX = str(VENDORED_ULTRALYTICS_DIR)


def _is_vendored(module_path: str | None) -> bool:
    """判断某个模块的 ``__file__`` 是否落在 vendored ultralytics 目录内。"""
    if not module_path:
        return False
    try:
        Path(module_path).resolve().relative_to(VENDORED_ULTRALYTICS_DIR.resolve())
    except (ValueError, OSError):
        return False
    return True


def _purge_foreign_ultralytics() -> list[str]:
    """移除 sys.modules 中解析到非 vendored 路径的 ultralytics 模块。

    返回被移除的模块名列表（用于诊断/打印）。
    """
    removed: list[str] = []
    for name in [n for n in sys.modules if n == "ultralytics" or n.startswith("ultralytics.")]:
        mod = sys.modules.get(name)
        mod_file = getattr(mod, "__file__", None)
        if _is_vendored(mod_file):
            continue
        sys.modules.pop(name, None)
        removed.append(name)
    return removed


def ensure_vendored_ultralytics(verbose: bool = False) -> str:
    """确保 ``third_party`` 位于 ``sys.path[0]`` 且 ultralytics 走 vendored 副本。

    Parameters
    ----------
    verbose:
        为 True 时把动作打印到 stdout。

    Returns
    -------
    str
        被插入的 ``third_party`` 绝对路径。
    """
    if not THIRD_PARTY_DIR.is_dir():
        raise RuntimeError(f"vendored 目录不存在: {THIRD_PARTY_DIR}")

    target = str(THIRD_PARTY_DIR)
    # 规范化后比较，避免大小写/相对路径造成的重复插入
    existing = [p for p in sys.path if _same_path(p, target)]
    for p in existing:
        sys.path.remove(p)
    sys.path.insert(0, target)

    removed = _purge_foreign_ultralytics()
    if verbose:
        print(f"[bootstrap] sys.path[0] = {sys.path[0]}")
        if removed:
            print(f"[bootstrap] 已清除非 vendored 的 ultralytics 模块: {removed}")
    return target


def _same_path(a: str, b: str) -> bool:
    """大小写不敏感地比较两个路径字符串是否指向同一位置。"""
    try:
        return Path(a).resolve() == Path(b).resolve()
    except OSError:
        return a == b


def ensure_ultralytics_config_dir(config_dir: str | Path | None = None) -> str:
    """把 ultralytics 的配置目录重定向到项目内（可选，需在 import ultralytics 之前调用）。

    背景：本机 ``C:\\Users\\<user>\\AppData\\Roaming\\Ultralytics\\settings.json`` 写入被拒
    （Permission denied，非本项目文件，**不修改其 ACL**），导致每次 import ultralytics
    都会打印 WARNING + 两条 ERROR。设置环境变量 ``YOLO_CONFIG_DIR`` 可让 ultralytics
    改写到项目目录，从而消除该噪音。

    本函数**不在导入时自动调用**（避免擅自改变下游任务的 runs_dir 等默认行为），
    由调用方显式启用::

        import src._bootstrap as b
        b.ensure_ultralytics_config_dir()   # 必须早于 import ultralytics
        import ultralytics

    Parameters
    ----------
    config_dir:
        目标目录，默认 ``<root>/configs/ultralytics``。

    Returns
    -------
    str
        生效的配置目录绝对路径。
    """
    import os

    target = Path(config_dir) if config_dir is not None else (PROJECT_ROOT / "configs" / "ultralytics")
    target.mkdir(parents=True, exist_ok=True)
    os.environ["YOLO_CONFIG_DIR"] = str(target)
    return str(target)


# 导入即生效
ensure_vendored_ultralytics()


if __name__ == "__main__":
    ensure_vendored_ultralytics(verbose=True)
    import ultralytics

    print(f"ultralytics.__file__ = {ultralytics.__file__}")
    print(f"vendored? = {_is_vendored(getattr(ultralytics, '__file__', None))}")
