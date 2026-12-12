# -*- coding: utf-8 -*-
"""进程工具：只干“看进程活没活、悄悄删文件”这两件小事。

从 common.py 拆出来（第 27 轮）：common.py 是桥的公共底座，
进程生死不属于它；video_io.py / task_control.py 直接从这里 import，
不再经过 common.py 中转。
"""
from __future__ import annotations

import os


def _pid_alive(pid):
    """pid 对应的进程还活着吗（锁文件/ pid 文件里读出来的）？"""
    # 负 pid 不能传给 os.kill：kill(-1, 0) 是给所有进程发信号
    # 的语义，锁文件被写坏成负数时会误判/误伤。
    if not isinstance(pid, int) or isinstance(pid, bool) or pid <= 0:
        return False
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


def _remove_quiet(path):
    """删一个文件，删不掉就算了（别让清理失败盖掉真正的错）。"""
    try:
        if path and os.path.isfile(path):
            os.remove(path)
    except OSError:
        pass
