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
    if not out_dir:
        fail("没给 mask 输出目录（out_dir）。")
    # 输出目录现在就建好、建不出来现在就报：别等模型加载完、跟踪跑完
    # 才发现写不出去。
    try:
        os.makedirs(out_dir, exist_ok=True)
    except OSError as e:
        fail("建不出 mask 输出目录：%s\n%s" % (out_dir, e))
    # 提示校验放加载模型之前：以前是先加载 torch、建好 predictor 才发现
    # 没给点/框，白白等几十秒。现在先拦下来。
    points = payload.get("points") or None
    labels = payload.get("labels") or None
    box = payload.get("box") or None
    if points is None and box is None:
        fail("没给提示：至少要在第一帧点一个前景点，或拖一个框。")
    try:
        frame_idx = int(payload.get("frame_idx", 0))
        obj_id = int(payload.get("obj_id", 1))
        threshold = float(payload.get("threshold", 0.0))
    except (TypeError, ValueError):
        fail("frame_idx / obj_id / threshold 里有不是数字的："
             "frame_idx=%r obj_id=%r threshold=%r"
             % (payload.get("frame_idx"), payload.get("obj_id"),
                payload.get("threshold")))
    if frame_idx < 0:
        fail("起始帧号不能是负数：%d" % frame_idx)
    # 目录里 sam2 模块下还挂着 EfficientTAM 和 SAM3：它们的权重不是
    # SAM2 格式，build_sam2_video_predictor 一定会炸。以前按名字猜
    # config，未知名字默认当成 "s"，错得悄无声息；现在直接拦下来讲清楚。
    name = os.path.basename(model_path).lower()
    if "efficienttam" in name or "sam3" in name:
        fail("这个权重不是 SAM2 格式，不能用 SAM2 跟踪：%s\n"
             "EfficientTAM / SAM3 各有自己的推理代码，Phase 1 只接了 SAM2.1，"
             "请在粗选页换 SAM2.1 的模型。" % model_path)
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
        # SAM2.1 四档配置名：tiny→t、small→s、base_plus→b+、large→l。
        # 以前 tiny 也猜成 "s"，拿 small 的配置去建 tiny 的权重，
        # build_sam2_video_predictor 里才炸。
        size = "t" if "tiny" in name else "s" if "small" in name else \
            "l" if "large" in name else "b+" if "base_plus" in name else "s"
        config = "configs/sam2.1/sam2.1_hiera_%s.yaml" % size
    device = "cuda" if torch.cuda.is_available() else "cpu"
    print("设备：%s，模型：%s" % (device, model_path), file=sys.stderr)
    predictor = build_sam2_video_predictor(config, model_path, device=device)
    with torch.inference_mode(), torch.autocast("cuda", dtype=torch.bfloat16,
                                                enabled=(device == "cuda")):
        state = predictor.init_state(video_path=frame_dir)
        kwargs = {}
        if points is not None:
            kwargs["points"] = np.array(points, dtype=np.float32)
            kwargs["labels"] = np.array(labels or [1] * len(points), dtype=np.int32)
        if box is not None:
            kwargs["box"] = np.array(box, dtype=np.float32)
        predictor.add_new_points_or_box(
            inference_state=state,
            frame_idx=frame_idx,
            obj_id=obj_id,
            **kwargs)
        masks = []
        import glob as _glob
        import re as _re
        # R14-4：帧文件夹路径里有 [ ] * ?（视频名里带的）时，
        # glob 会把它们当通配符，帧数数出来是 0，进度条全程错。
        # R22：别数 "*.png"——帧文件夹里混进 frame_0005_backup.png
        # 也会被数进去，进度条总数就比实际多。只认 frame_<纯数字>.png。
        total_frames = len([p for p in _glob.glob(
            os.path.join(_glob.escape(frame_dir), "frame_*.png"))
            if _re.match(r"frame_\d+\.png$", os.path.basename(p))]) \
            or len(_glob.glob(os.path.join(_glob.escape(frame_dir), "*.jpg"))) or 0
        for f_idx, obj_ids, mask_logits in predictor.propagate_in_video(state):
            # 进度走 stderr 的 PROGRESS 行，桥实时转成 taskProgress 事件：
            # stdout 只留最后一行 JSON，别混进度进去。
            print("PROGRESS %d %d sam2" % (f_idx + 1, total_frames or f_idx + 1),
                  file=sys.stderr, flush=True)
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
            path = os.path.join(out_dir, "mask_%04d.png" % f_idx)
            cv2.imwrite(path, (mask.astype(np.uint8)) * 255)
            masks.append(path)
    print(json.dumps({"ok": True, "masks": masks, "frames": len(masks)},
                       ensure_ascii=False))


if __name__ == "__main__":
    main()
