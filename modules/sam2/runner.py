# -*- coding: utf-8 -*-
"""粗选模块（SAM2）runner：桥的子进程，一次跑一个跟踪任务。

输入（stdin 一行 JSON）：
  {"video": "...", "frame_dir": "...", "model_path": "...",
   "config": "configs/sam2.1/sam2.1_hiera_b.yaml",
   "points": [[x, y], ...], "labels": [1, ...], "box": [x1, y1, x2, y2],
   "obj_id": 1, "frame_idx": 0, "threshold": 0.0,
   "fill_hole": true, "out_dir": "..."}
输出（stdout 最后一行 JSON）：
  {"ok": true, "masks": [".../mask_0000.png", ...], "frames": N}
  失败时退出码非零，stderr 写人话报错。

依赖：torch + sam2（pip install git+https://github.com/facebookresearch/sam2.git）。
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
    video = payload.get("video", "")
    frame_dir = payload.get("frame_dir", "")
    model_path = payload.get("model_path", "")
    out_dir = payload.get("out_dir", "")
    if not os.path.isfile(model_path):
        fail("SAM2 权重不存在：%s\n去模型管理里下载对应模型再试。" % model_path)
    if not frame_dir or not os.path.isdir(frame_dir):
        fail("没有帧文件夹：先在导入页把视频解成帧（frame_dir），再来跟踪。")
    try:
        import torch
        from sam2.build_sam import build_sam2_video_predictor
    except ImportError as e:
        fail("SAM2 没装好：%s\n装法：pip install git+https://github.com/facebookresearch/sam2.git，"
             "再把 sam2 装进 modules/sam2/ 的环境里。" % e)
    import numpy as np
    try:
        import cv2
    except ImportError:
        fail("没装 OpenCV：pip install opencv-python")

    config = payload.get("config") or ""
    if not config:
        name = os.path.basename(model_path)
        size = "s" if "tiny" in name else "l" if "large" in name else \
            "b+" if "base_plus" in name else "s"
        config = "configs/sam2.1/sam2.1_hiera_%s.yaml" % size
    device = "cuda" if torch.cuda.is_available() else "cpu"
    print("设备：%s，模型：%s" % (device, model_path), file=sys.stderr)
    predictor = build_sam2_video_predictor(config, model_path, device=device)
    with torch.inference_mode(), torch.autocast("cuda", dtype=torch.bfloat16,
                                                enabled=(device == "cuda")):
        state = predictor.init_state(video_path=frame_dir)
        points = payload.get("points") or None
        labels = payload.get("labels") or None
        box = payload.get("box") or None
        kwargs = {}
        if points is not None:
            kwargs["points"] = np.array(points, dtype=np.float32)
            kwargs["labels"] = np.array(labels or [1] * len(points), dtype=np.int32)
        if box is not None:
            kwargs["box"] = np.array(box, dtype=np.float32)
        if not kwargs:
            fail("没给提示：至少要在第一帧点一个前景点，或拖一个框。")
        predictor.add_new_points_or_box(
            inference_state=state,
            frame_idx=int(payload.get("frame_idx", 0)),
            obj_id=int(payload.get("obj_id", 1)),
            **kwargs)
        threshold = float(payload.get("threshold", 0.0))
        os.makedirs(out_dir, exist_ok=True)
        masks = []
        for frame_idx, obj_ids, mask_logits in predictor.propagate_in_video(state):
            mask = (mask_logits[0] > threshold).cpu().numpy().squeeze()
            if payload.get("fill_hole", True):
                mask_u8 = (mask.astype(np.uint8)) * 255
                contours, _ = cv2.findContours(mask_u8, cv2.RETR_CCOMP,
                                               cv2.CHAIN_APPROX_SIMPLE)
                # 小洞填掉：面积小于整帧 0.1% 的内轮廓当洞填
                for cnt in contours:
                    if cv2.contourArea(cnt) < mask.size * 0.001:
                        cv2.drawContours(mask_u8, [cnt], -1, 255, -1)
                mask = mask_u8 > 0
            path = os.path.join(out_dir, "mask_%04d.png" % frame_idx)
            cv2.imwrite(path, (mask.astype(np.uint8)) * 255)
            masks.append(path)
    print(json.dumps({"ok": True, "masks": masks, "frames": len(masks)},
                       ensure_ascii=False))


if __name__ == "__main__":
    main()
