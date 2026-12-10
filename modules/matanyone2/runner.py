# -*- coding: utf-8 -*-
"""抠像模块（MatAnyone 2）runner：桥的子进程。

输入（stdin 一行 JSON）：
  {"video": "...", "mask": "第一帧 mask PNG", "model_path": "...",
   "warmup": 10, "erode": 10, "dilate": 10, "max_size": 1080,
   "temporal_smooth": true, "temporal_smooth_strength": 0.55,
   "out_dir": "...", "save_image": true}
输出（stdout 最后一行 JSON）：
  {"ok": true, "fg": [".../fg_0000.png", ...], "alpha": [".../alpha_0000.png", ...]}
参数含义（官方 CLI 同名参数）：
  warmup 预热帧数（默认 10）、erode 腐蚀（默认 10）、dilate 膨胀（默认 10）、
  max_size 最大边（短边超过就降采样，-1 不限，1080p 建议 1024，4K 代理 1280）。
  temporal_smooth 时间平滑：对 alpha 做相邻帧加权平均压闪烁，强度 0-1。
依赖：matanyone2（pip install -e .，见 MatAnyone2 官方仓库）。
RVM 不走这个文件：桥在 rvm_ 模型上直接拦下（Phase 2 未接通），
modules/rvm/runner.py 才是 RVM 的入口。
没装就报清楚缺什么，不假装跑成功。
"""
from __future__ import annotations

import json
import os
import sys


def fail(message):
    print(message, file=sys.stderr)
    sys.exit(1)


def main():
    try:
        payload = json.load(sys.stdin)
    except ValueError:
        fail("输入不是合法 JSON。")
    model_path = payload.get("model_path", "")
    if not os.path.isfile(model_path):
        fail("抠像权重不存在：%s\n去模型管理里下载对应模型再试。" % model_path)
    video = payload.get("video", "")
    mask = payload.get("mask", "")
    if not video or not os.path.isfile(video):
        fail("找不到输入视频：%s" % video)
    if not mask or not os.path.isfile(mask):
        fail("找不到第一帧 mask：%s\n先在粗选页跟踪出 mask，再来抠像。" % mask)
    module = payload.get("module", "matanyone2")
    out_dir = payload.get("out_dir", "")
    if not out_dir:
        fail("没给输出目录（out_dir）。")
    os.makedirs(out_dir, exist_ok=True)
    # 参数校验放加载模型之前：数字写错了先拦下来，别等模型加载完才炸。
    try:
        warmup = int(payload.get("warmup", 10))
        erode = int(payload.get("erode", 10))
        dilate = int(payload.get("dilate", 10))
        max_size = int(payload.get("max_size", -1))
        smooth_strength = float(payload.get("temporal_smooth_strength", 0.55))
    except (TypeError, ValueError):
        fail("warmup / erode / dilate / max_size / temporal_smooth_strength 里有"
             "不是数字的：warmup=%r erode=%r dilate=%r max_size=%r"
             % (payload.get("warmup"), payload.get("erode"),
                payload.get("dilate"), payload.get("max_size")))
    if warmup < 0 or erode < 0 or dilate < 0:
        fail("warmup / erode / dilate 不能是负数。")
    if max_size != -1 and max_size < 64:
        fail("max_size 只能是 -1（不限）或不小于 64，收到的是：%d" % max_size)
    if smooth_strength < 0 or smooth_strength > 1:
        fail("时间平滑强度只能在 0 到 1 之间，收到的是：%s" % smooth_strength)
    try:
        from matanyone2 import MatAnyone2
    except ImportError as e:
        fail("MatAnyone2 没装好：%s\n装法：git clone https://github.com/pq-yang/MatAnyone2，"
             "进目录 pip install -e .，再把 matanyone2 装进 modules/matanyone2/ 的环境里。" % e)
    processor = MatAnyone2.from_pretrained(model_path)
    fg_path, alpha_path = processor.process_video(
        input_path=video,
        mask_path=mask,
        output_path=out_dir,
        n_warmup=warmup,
        r_erode=erode,
        r_dilate=dilate,
        save_image=True,
        max_size=max_size,
    )
    import glob
    fg = sorted(glob.glob(os.path.join(out_dir, "**", "fg_*.png"), recursive=True))
    alpha = sorted(glob.glob(os.path.join(out_dir, "**", "alpha_*.png"), recursive=True))
    if not fg or not alpha:
        fail("MatAnyone2 跑完了，但没产出前景/alpha 图片（输出目录 %s 里没找到 "
             "fg_*.png / alpha_*.png），这不算成功，请看日志。" % out_dir)
    if len(fg) != len(alpha):
        fail("前景和 alpha 帧数不一样：前景 %d 帧，alpha %d 帧，先检查输出。"
             % (len(fg), len(alpha)))
    # 时间平滑（界面上的开关）：对 alpha 做相邻帧加权平均，压闪烁。
    # 强度 0 = 不动，1 = 完全取前后帧平均。只动 alpha，不动前景。
    if payload.get("temporal_smooth", True) and smooth_strength > 0:
        _temporal_smooth(alpha, smooth_strength)
    print(json.dumps({"ok": True, "fg": fg, "alpha": alpha,
                      "fg_video": fg_path, "alpha_video": alpha_path},
                     ensure_ascii=False))


def _temporal_smooth(alpha_files, strength):
    """alpha 序列相邻帧加权平均。首尾帧只和邻居平均，中间帧取前后平均。"""
    import numpy as np
    from PIL import Image
    frames = [np.asarray(Image.open(p).convert("L")).astype(np.float32)
              for p in alpha_files]
    n = len(frames)
    if n < 2:
        return
    out = []
    for i in range(n):
        if i == 0:
            avg = (frames[0] + frames[1]) / 2
        elif i == n - 1:
            avg = (frames[-2] + frames[-1]) / 2
        else:
            avg = (frames[i - 1] + frames[i + 1]) / 2
        out.append(((1 - strength) * frames[i] + strength * avg)
                   .clip(0, 255).astype(np.uint8))
    for path, arr in zip(alpha_files, out):
        Image.fromarray(arr).save(path)


if __name__ == "__main__":
    main()
