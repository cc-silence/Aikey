# -*- coding: utf-8 -*-
"""抠像模块（MatAnyone 2 / RVM 备选）runner：桥的子进程。

输入（stdin 一行 JSON）：
  {"video": "...", "mask": "第一帧 mask PNG", "model_path": "...",
   "module": "matanyone2" 或 "rvm",
   "warmup": 10, "erode": 10, "dilate": 10, "max_size": 1080,
   "out_dir": "...", "save_image": true}
输出（stdout 最后一行 JSON）：
  {"ok": true, "fg": [".../fg_0000.png", ...], "alpha": [".../alpha_0000.png", ...]}
参数含义（官方 CLI 同名参数）：
  warmup 预热帧数（默认 10）、erode 腐蚀（默认 10）、dilate 膨胀（默认 10）、
  max_size 最大边（短边超过就降采样，-1 不限，1080p 建议 1024，4K 代理 1280）。
依赖：matanyone2（pip install -e .，见 MatAnyone2 官方仓库）；
RVM 分支依赖 torch + torchvision（RobustVideoMatting）。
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
    os.makedirs(out_dir, exist_ok=True)
    if module == "rvm":
        _run_rvm(payload, out_dir)
        return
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
        n_warmup=int(payload.get("warmup", 10)),
        r_erode=int(payload.get("erode", 10)),
        r_dilate=int(payload.get("dilate", 10)),
        save_image=True,
        max_size=int(payload.get("max_size", -1)),
    )
    import glob
    fg = sorted(glob.glob(os.path.join(out_dir, "**", "fg_*.png"), recursive=True))
    alpha = sorted(glob.glob(os.path.join(out_dir, "**", "alpha_*.png"), recursive=True))
    print(json.dumps({"ok": True, "fg": fg, "alpha": alpha,
                      "fg_video": fg_path, "alpha_video": alpha_path},
                     ensure_ascii=False))


def _run_rvm(payload, out_dir):
    """RVM 备选：无 mask 要求，直接出 alpha。显存/画质都不如 MatAnyone2。"""
    try:
        import torch
        from model import MattingNetwork
    except ImportError as e:
        fail("RVM 没装好：%s\n装法：git clone https://github.com/PeterL1n/RobustVideoMatting，"
             "按其 README 装 torch + torchvision。" % e)
    fail("RVM 分支的视频读取/写入尚未接通：先用 MatAnyone2，RVM 是 Phase 2。")


if __name__ == "__main__":
    main()
