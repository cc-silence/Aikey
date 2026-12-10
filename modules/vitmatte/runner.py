# -*- coding: utf-8 -*-
"""精修模块（ViTMatte）runner：桥的子进程，只对关键帧用，不要全片跑。

输入（stdin 一行 JSON）：
  {"image": "关键帧图片", "mask": "粗 mask PNG",
   "model_path": "...", "threshold": 0.5,
   "core_erode": 10, "outer_dilate": 10, "out": ".../alpha.png"}
输出（stdout 最后一行 JSON）：
  {"ok": true, "alpha": ".../alpha.png", "trimap_band": 20}
trimap 做法：白=一定前景（mask 腐蚀 core_erode），黑=一定背景
（mask 膨胀 outer_dilate 之外），灰=不确定带，ViTMatte 只算灰带。
依赖：transformers（hustvl/vitmatte-small-composition-1k 或 base）。
没装就报清楚缺什么，不假装跑成功。
"""
from __future__ import annotations

import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "bridge"))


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
        fail("ViTMatte 权重不存在：%s\n去模型管理里下载对应模型再试。" % model_path)
    image = payload.get("image", "")
    mask = payload.get("mask", "")
    if not os.path.isfile(image) or not os.path.isfile(mask):
        fail("找不到关键帧图片或粗 mask：image=%s mask=%s" % (image, mask))
    from trimap import make_trimap, trimap_band_width
    try:
        import numpy as np
        from PIL import Image
        import torch
        from transformers import VitMatteImageProcessor, VitMatteForImageMatting
    except ImportError as e:
        fail("ViTMatte 没装好：%s\n装法：pip install transformers torch Pillow，"
             "再把 ViTMatte 装进 modules/vitmatte/ 的环境里。" % e)
    img = Image.open(image).convert("RGB")
    mask_arr = np.asarray(Image.open(mask).convert("L"))
    trimap = make_trimap(mask_arr,
                         threshold=float(payload.get("threshold", 0.5)),
                         core_erode=int(payload.get("core_erode", 10)),
                         outer_dilate=int(payload.get("outer_dilate", 10)))
    processor = VitMatteImageProcessor.from_pretrained(model_path)
    model = VitMatteForImageMatting.from_pretrained(model_path)
    device = "cuda" if torch.cuda.is_available() else "cpu"
    model.to(device)
    inputs = processor(images=img, trimaps=Image.fromarray(trimap),
                       return_tensors="pt").to(device)
    with torch.no_grad():
        alpha = model(**inputs).alphas[0, 0].cpu().numpy()
    h, w = img.size[1], img.size[0]
    alpha = alpha[:h, :w]
    out = payload.get("out", "")
    if not out:
        fail("没给输出路径（out）。")
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    Image.fromarray((alpha * 255).astype(np.uint8)).save(out)
    print(json.dumps({
        "ok": True, "alpha": out,
        "trimap_band": trimap_band_width(int(payload.get("core_erode", 10)),
                                         int(payload.get("outer_dilate", 10)))},
        ensure_ascii=False))


if __name__ == "__main__":
    main()
