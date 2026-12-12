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

# stdio 钉 UTF-8：Windows 默认 cp936 时中文 NDJSON 请求会崩桥/
# 乱码（桥协议是 UTF-8）。入口处 reconfigure，不靠环境变量。
for _stream in (sys.stdin, sys.stdout, sys.stderr):
    try:
        _stream.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass


def fail(message):
    print(message, file=sys.stderr)
    sys.exit(1)


def main():
    try:
        payload = json.load(sys.stdin)
    except ValueError:
        fail("输入不是合法 JSON。")
    if not isinstance(payload, dict):
        fail("输入必须是一个 JSON 对象，收到的是：%s" % type(payload).__name__)
    for _k in ('video', 'frame_dir', 'model_path', 'out_dir', 'config'):
        if payload.get(_k) is not None and not isinstance(payload.get(_k), str):
            fail("%s 必须是文字路径，收到的是：%r" % (_k, payload.get(_k)))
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
    # 清旧 mask 尾巴：重跑更短的片子时旧 mask_*.png 还在，
    # 下游按 pattern 展开会把旧帧算进来错位。只清 mask_####.png
    # 这一种自己的产物，不动目录里别的文件。
    import glob as _glob
    import re as _re
    for _old in _glob.glob(os.path.join(_glob.escape(out_dir), "mask_*.png")):
        if _re.fullmatch(r"mask_\d+\.png", os.path.basename(_old)):
            try:
                os.remove(_old)
            except OSError:
                pass
    # 提示校验放加载模型之前：以前是先加载 torch、建好 predictor 才发现
    # 没给点/框，白白等几十秒。现在先拦下来。
    points = payload.get("points") or None
    labels = payload.get("labels") or None
    box = payload.get("box") or None
    if points is None and box is None:
        fail("没给提示：至少要在第一帧点一个前景点，或拖一个框。")
    # A-L10：frame_idx/obj_id 必须是整数——bool 和小数（25.9、
    # True）以前 int() 静默截断/当 1，悄悄改用户参数。
    for _k in ("frame_idx", "obj_id"):
        _v = payload.get(_k, 0 if _k == "frame_idx" else 1)
        if isinstance(_v, bool) or (isinstance(_v, float) and not _v.is_integer()):
            fail("%s 必须是整数，收到的是：%r" % (_k, _v))
    try:
        frame_idx = int(payload.get("frame_idx", 0))
        obj_id = int(payload.get("obj_id", 1))
        threshold = float(payload.get("threshold", 0.0))
    except (TypeError, ValueError):
        fail("frame_idx / obj_id / threshold 里有不是数字的："
             "frame_idx=%r obj_id=%r threshold=%r"
             % (payload.get("frame_idx"), payload.get("obj_id"),
                payload.get("threshold")))
    if isinstance(payload.get("threshold"), bool):
        fail("threshold 不能是布尔值。")
    if threshold != threshold or abs(threshold) == float("inf"):
        # NaN 阈值以前 mask 全 False，还报 ok:true 交一堆黑 mask。
        fail("threshold 不是有限数字：%r" % (payload.get("threshold"),))
    if frame_idx < 0:
        fail("起始帧号不能是负数：%d" % frame_idx)
    # A-L10：points/labels 长度、点/框超画面、frame_idx 超总帧，
    # 在加载模型之前拦——桥里也拦了一道，这里是最后一道（直接调
    # runner 时桥不在中间）。
    _frame_files = [p for p in os.listdir(frame_dir)
                    if __import__("re").match(r"frame_\d+\.png$", p)] \
        if os.path.isdir(frame_dir) else []
    if frame_idx >= len(_frame_files):
        fail("打点帧 %d 超出范围：帧文件夹里只有 %d 帧（0 到 %d）。"
             % (frame_idx, len(_frame_files), len(_frame_files) - 1))
    if points is not None and labels is not None and len(points) != len(labels):
        fail("points 有 %d 个，labels 只有 %d 个，数量对不上："
             "每个点都要配一个标签（1=前景，0=背景）。"
             % (len(points), len(labels)))
    _fw = _fh = 0
    try:
        from PIL import Image as _Image
        _fw, _fh = _Image.open(
            os.path.join(frame_dir, "frame_%04d.png" % frame_idx)).size
    except Exception:
        pass
    if _fw and _fh:
        if points is not None:
            for _i, _pt in enumerate(points):
                if (not isinstance(_pt, (list, tuple)) or len(_pt) != 2
                        or not (0 <= _pt[0] < _fw and 0 <= _pt[1] < _fh)):
                    fail("第 %d 个点 %r 超出画面：这帧是 %dx%d，点要落在画面里。"
                         % (_i, _pt, _fw, _fh))
        if box is not None:
            if (len(box) != 4 or not (box[0] < box[2] and box[1] < box[3])
                    or not (0 <= box[0] < _fw and 0 <= box[1] < _fh
                            and 0 < box[2] <= _fw and 0 < box[3] <= _fh)):
                fail("框选 %r 不对：要在 %dx%d 的画面里，且 x1<x2、y1<y2。"
                     % (box, _fw, _fh))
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
    try:
        predictor = build_sam2_video_predictor(config, model_path, device=device)
    except Exception as e:  # noqa: BLE001 - 英文堆栈用户看不懂，包中文
        fail("SAM2 模型建不起来：%s\n权重可能下坏了或和配置对不上，"
             "删掉重下一次；显存不够也会这样，换小一档模型试试。" % e)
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

        def _write_mask(f_idx, mask_logits, done_count):
            # 进度走 stderr 的 PROGRESS 行，桥实时转成 taskProgress 事件：
            # stdout 只留最后一行 JSON，别混进度进去。
            print("PROGRESS %d %d sam2" % (done_count, total_frames or done_count),
                  file=sys.stderr, flush=True)
            mask = (mask_logits[0] > threshold).cpu().numpy().squeeze()
            if payload.get("fill_hole", True):
                mask_u8 = (mask.astype(np.uint8)) * 255
                contours, hierarchy = cv2.findContours(
                    mask_u8, cv2.RETR_CCOMP, cv2.CHAIN_APPROX_SIMPLE)
                # 小洞填掉：只填内轮廓（洞，hierarchy 父级 != -1）
                # 里面积小于整帧 0.1% 的。以前所有小轮廓都填，
                # 洞里的小岛（前景）会被洞的填充一起吞掉。
                parents = (hierarchy[0][:, 3] if hierarchy is not None
                           else [-1] * len(contours))
                for cnt, parent in zip(contours, parents):
                    if parent != -1 and \
                            cv2.contourArea(cnt) < mask.size * 0.001:
                        cv2.drawContours(mask_u8, [cnt], -1, 255, -1)
                mask = mask_u8 > 0
            path = os.path.join(out_dir, "mask_%04d.png" % f_idx)
            if not cv2.imwrite(path, (mask.astype(np.uint8)) * 255):
                fail("mask 写不进去：%s\n检查输出目录能不能写、"
                     "磁盘满没满。" % path)
            return path

        # A-S2：打点帧 > 0 时只向前跟踪，交出的 mask 从打点帧开始，
        # “第一帧 mask”其实是第 N 帧——抠像页拿它当第 0 帧的 mask，
        # 全程错位。SAM2 上游 propagate_in_video 有 reverse 参数
        # （facebookresearch/sam2，start_frame_idx / reverse），
        # 先向前跑一遍，再从打点帧向后跑一遍，两边按帧号合并，
        # masks[0] 一定是第 0 帧，全片一帧不少。
        # 上游版本不支持 reverse（旧版 sam2）时明确报错，不假装全片都有。
        by_idx = {}
        done = 0
        for f_idx, obj_ids, mask_logits in predictor.propagate_in_video(state):
            by_idx[f_idx] = _write_mask(f_idx, mask_logits, done + 1)
            done += 1
        if frame_idx > 0:
            try:
                rev_iter = predictor.propagate_in_video(
                    state, start_frame_idx=frame_idx, reverse=True)
            except TypeError:
                fail("当前 SAM2 版本不支持反向传播（propagate_in_video 没有 "
                     "reverse 参数）：打点帧 %d 只能向后跟踪，之前的帧没有 "
                     "mask。请升级 sam2 到支持 reverse 的版本，或在第 0 帧打点。"
                     % frame_idx)
            for f_idx, obj_ids, mask_logits in rev_iter:
                if f_idx not in by_idx:
                    by_idx[f_idx] = _write_mask(f_idx, mask_logits, done + 1)
                    done += 1
        if len(by_idx) != (total_frames or len(by_idx)):
            fail("SAM2 跟踪完只出了 %d 帧 mask，这段片子有 %d 帧："
                 "缺的帧没 mask，抠像会错位，请重跑一次。"
                 % (len(by_idx), total_frames))
        masks = [by_idx[i] for i in sorted(by_idx)]
    print(json.dumps({"ok": True, "masks": masks, "frames": len(masks)},
                       ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except SystemExit:
        raise
    except Exception as e:  # noqa: BLE001 - 英文堆栈用户看不懂，包中文
        fail("SAM2 跟踪跑失败了：%s\n常见原因：显存不够（换小一档模型/"
             "降分辨率）、权重下坏了（删掉重下）。" % e)
