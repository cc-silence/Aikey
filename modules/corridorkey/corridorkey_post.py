# -*- coding: utf-8 -*-
"""CorridorKey 后处理：去溢色（despill）+ 去小岛（despeckle）。

按 CorridorKey 官方 color_utils 的算法适配（署名与许可证见
LICENSE-CorridorKey.md）：

- despill 是亮度保持式：幕色通道超出另外两通道平均的部分
  削掉，削掉的能量一半一半分给另外两通道，总亮度不变。
  官方只把 despill 作用在 processed 输出上；MatteBox 的 fg
  直接写去溢色后的 straight 前景，让参数真实生效。
- despeckle 是连通域去小岛：alpha 二值化后面积小于阈值的
  连通块（跟踪标记、噪点岛）清掉，再膨胀+模糊出安全区乘回
  原 alpha。官方同理只作用在 processed；MatteBox 的 alpha
  直接写清理后的。

这里只用 numpy + Pillow（连通域用行程编码并查集，不依赖
OpenCV），装了 OpenCV 时膨胀/模糊走官方同款 cv2 路径。
"""
from __future__ import annotations

import numpy as np


def linear_to_srgb(x):
    """线性光 → sRGB 曲线（官方分段公式），numpy 数组。"""
    x = np.clip(x, 0.0, None)
    return np.where(x <= 0.0031308, x * 12.92,
                    1.055 * np.power(x, 1.0 / 2.4) - 0.055)


def despill(image, strength=0.5, screen_channel=1):
    """亮度保持式去溢色。image: HxWx3 float 0-1（sRGB），
    screen_channel: 1=绿幕，2=蓝幕。strength 0=不动，1=全去。"""
    if screen_channel not in (1, 2):
        raise ValueError("screen_channel 只能是 1（绿）或 2（蓝）")
    if strength <= 0.0:
        return image
    others = [i for i in (0, 1, 2) if i != screen_channel]
    screen = image[..., screen_channel]
    a = image[..., others[0]]
    b = image[..., others[1]]
    spill = np.maximum(screen - (a + b) / 2.0, 0.0)
    out = np.empty_like(image)
    out[..., screen_channel] = screen - spill
    out[..., others[0]] = a + spill * 0.5
    out[..., others[1]] = b + spill * 0.5
    if strength < 1.0:
        out = image * (1.0 - strength) + out * strength
    return out


def _component_areas(binary):
    """8 连通域面积表：返回 (labels, areas)，labels 0=背景。

    行程编码 + 并查集：逐行找连续段，相邻行重叠（±1，8 连通）
    的段合并。纯 numpy/python，大图也快，不用 OpenCV/scipy。
    """
    height, width = binary.shape
    labels = np.zeros((height, width), dtype=np.int32)
    parent = [0]  # 并查集，0 号是背景占位

    def find(x):
        root = x
        while parent[root] != root:
            root = parent[root]
        while parent[x] != root:
            parent[x], x = root, parent[x]
        return root

    def union(x, y):
        rx, ry = find(x), find(y)
        if rx != ry:
            parent[max(rx, ry)] = min(rx, ry)

    prev_runs = []  # [(start, end, label)]，end 不含
    for row in range(height):
        line = binary[row]
        runs = []
        col = 0
        while col < width:
            if not line[col]:
                col += 1
                continue
            start = col
            while col < width and line[col]:
                col += 1
            label = len(parent)
            parent.append(label)
            labels[row, start:col] = label
            runs.append((start, col, label))
        # 与上一行重叠（左右各放宽 1 列 = 8 连通）的段合并。
        for start, end, label in runs:
            for p_start, p_end, p_label in prev_runs:
                if p_start > end:
                    break
                # 区间各放宽 1 列还重叠 = 8 连通。
                if start <= p_end:
                    union(label, p_label)
        prev_runs = runs
    if len(parent) == 1:
        return labels, {}
    roots = np.array([find(i) for i in range(len(parent))],
                     dtype=np.int32)
    labels = roots[labels]
    uniq, counts = np.unique(labels[labels > 0], return_counts=True)
    return labels, dict(zip(uniq.tolist(), counts.tolist()))


def _dilate_blur_safe_zone(keep_mask, dilation=25, blur_size=5):
    """保留区膨胀+模糊成 0-1 安全区（官方 dilation=25/blur=5）。

    装了 OpenCV 走官方同款椭圆核膨胀+高斯模糊；没装用 Pillow
    MaxFilter 近似（方形核），安全区只决定边缘过渡带，
    近似不会把小岛放回来。
    """
    try:
        import cv2
        mask8 = (keep_mask.astype(np.uint8)) * 255
        if dilation > 0:
            kernel = cv2.getStructuringElement(
                cv2.MORPH_ELLIPSE, (dilation * 2 + 1, dilation * 2 + 1))
            mask8 = cv2.dilate(mask8, kernel)
        if blur_size > 0:
            k = blur_size * 2 + 1
            mask8 = cv2.GaussianBlur(mask8, (k, k), 0)
        return mask8.astype(np.float32) / 255.0
    except ImportError:
        from PIL import Image, ImageFilter
        img = Image.fromarray((keep_mask.astype(np.uint8)) * 255)
        if dilation > 0:
            img = img.filter(ImageFilter.MaxFilter(dilation * 2 + 1))
        if blur_size > 0:
            img = img.filter(ImageFilter.GaussianBlur(blur_size))
        return np.asarray(img).astype(np.float32) / 255.0


def clean_matte(alpha, area_threshold=400, dilation=25, blur_size=5):
    """连通域去小岛。alpha: HxW float 0-1（线性）。

    alpha>0.5 二值化，面积 < area_threshold 的连通块清掉；
    保留区膨胀+模糊成安全区乘回原 alpha（边缘软过渡保留）。
    area_threshold<=1 时不删任何块（原样返回）。
    """
    if area_threshold <= 1:
        return alpha
    binary = alpha > 0.5
    if not binary.any():
        return alpha
    labels, areas = _component_areas(binary)
    keep_labels = [lab for lab, area in areas.items()
                   if area >= area_threshold]
    if len(keep_labels) == len(areas):
        return alpha  # 没有小岛，不动原图
    keep_mask = np.isin(labels, keep_labels) if keep_labels \
        else np.zeros_like(binary)
    safe_zone = _dilate_blur_safe_zone(keep_mask, dilation, blur_size)
    return alpha * safe_zone
