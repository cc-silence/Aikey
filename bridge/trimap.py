# -*- coding: utf-8 -*-
"""trimap 生成：粗 mask → 白（一定前景）/ 黑（一定背景）/ 灰（不确定带）。

原理（ViTMatte 只算灰带，所以灰带的宽窄就是精修的范围）：
  白 = mask 腐蚀 core_erode 之后剩下的部分；
  黑 = mask 膨胀 outer_dilate 之后以外的部分；
  灰 = 中间那条带。
默认值按 SPEC：threshold 0.5，core_erode 10，outer_dilate 10；
头发松时 outer_dilate 调到 32。

只依赖 numpy + OpenCV（没有 OpenCV 时用 numpy 的最大/最小池化兜底，
速度慢一点但不报错）。输入输出都是 uint8 数组：0/128/255。
"""
from __future__ import annotations

import numpy as np


def _morph(mask, kernel, erode):
    """腐蚀/膨胀。优先用 cv2，没有就用 numpy 兜底。"""
    try:
        import cv2
        k = np.ones((kernel, kernel), np.uint8)
        op = cv2.erode if erode else cv2.dilate
        return op(mask, k)
    except ImportError:
        # 兜底：最大/最小池化，kernel 必须是奇数
        k = kernel if kernel % 2 == 1 else kernel + 1
        pad = k // 2
        padded = np.pad(mask, pad, mode="edge")
        out = np.empty_like(mask)
        h, w = mask.shape
        for y in range(h):
            for x in range(w):
                window = padded[y:y + k, x:x + k]
                out[y, x] = window.min() if erode else window.max()
        return out


def make_trimap(mask, threshold=0.5, core_erode=10, outer_dilate=10):
    """mask：0-1 浮点或 0-255 uint8 的粗 mask。返回 uint8 trimap。"""
    if mask.dtype != np.uint8:
        binary = (mask >= threshold).astype(np.uint8) * 255
    else:
        binary = (mask >= int(threshold * 255)).astype(np.uint8) * 255
    core = _morph(binary, max(1, core_erode), erode=True)
    dilated = _morph(binary, max(1, outer_dilate), erode=False)
    trimap = np.full(binary.shape, 128, dtype=np.uint8)
    trimap[core > 0] = 255
    trimap[dilated == 0] = 0
    return trimap


def trimap_band_width(core_erode, outer_dilate):
    """未知带宽度（像素）：core_erode + outer_dilate，界面提示用。"""
    return int(core_erode) + int(outer_dilate)
