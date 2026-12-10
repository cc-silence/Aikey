# -*- coding: utf-8 -*-
"""MatteBox Python 桥：C++ 界面 ↔ Python 业务，QProcess + NDJSON。

协议（跟 Win_box 的 bridge.md 一样）：
  请求（C++ → Python，一行一个 JSON）：
    {"id": 12, "method": "listModules", "params": {}}
  回包（Python → C++，一行）：
    {"id": 12, "ok": true, "result": {...}}
    {"id": 12, "ok": false, "error": {"code": "...", "message": "..."}}
  事件（Python → C++，无 id，桥主动推）：
    {"event": "downloadProgress", "data": {"model_id": "...", "percent": 42, ...}}
    {"event": "taskProgress", "data": {"task": "matte", "frame": 12, "total": 240}}

规矩：
  - 日志只走 stderr，stdout 每行恰好一个完整 JSON。
  - 模型/模块没装时返回 ok:false + MODULE_NOT_INSTALLED，写清缺什么、
    去模型管理里下哪个，绝不假装跑成功了。
  - 桥只调业务逻辑，不碰界面；C++ 只管窗口/导航/主题/进程生命周期。
  - 退出时 C++ 先关 stdin，桥读到 EOF 就自己退出；超时才会被杀。
  - 重启最多一次的规矩在 C++ 侧（MatteboxBridgeClient），桥这里不管。

方法清单（Phase 1 已实现；标 TODO 的不接，界面按钮置灰）：
  ping / listModules / getModelStatus / getDefaults / getPresets /
  listExrCompressions / importVideo / sam2Track / matanyone2Matte /
  vitmatteRefine / export / downloadModel / getDownloadStatus /
  pauseDownload / cancelDownload
  TODO(Phase 2)：批量队列、多目标并行抠像、LTX Alpha-Gen。
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
import threading

BRIDGE_DIR = os.path.dirname(os.path.abspath(__file__))
APP_DIR = os.path.dirname(BRIDGE_DIR)
MODELS_DIR = os.path.join(APP_DIR, "models")
MODULES_DIR = os.path.join(APP_DIR, "modules")

sys.path.insert(0, BRIDGE_DIR)

from models_catalog import MODELS, by_id, by_module, recommended_id  # noqa: E402
from download_manager import DownloadManager  # noqa: E402
from exporters import list_exr_compressions  # noqa: E402
import exporters  # noqa: E402

VERSION = "0.1.0"


def log(*args):
    print("[bridge]", *args, file=sys.stderr, flush=True)


# 5060 Ti 默认参数（与 config.yaml 保持一致；config.yaml 改了这里也要改）。
DEFAULTS = {
    "sam": {
        "model": "sam2.1_hiera_base_plus", "threshold": 0.0,
        "fill_hole": True, "non_overlap_masks": True,
        "track_direction": "both",
    },
    "matanyone2": {
        "model": "matanyone2", "warmup": 10, "erode": 10, "dilate": 10,
        "max_size": 1080, "memory_frames": 8, "long_term_memory": True,
        "anchor_every_n_frames": 48, "temporal_smooth": True,
        "temporal_smooth_strength": 0.55, "deflicker_radius": 1,
    },
    "vitmatte": {
        "model": "vitmatte_base", "threshold": 0.5,
        "core_erode": 10, "outer_dilate": 10,
        "despill": False, "despill_strength": 50,
        "feather": 0, "blur_radius": 0, "shrink_expand": 0,
    },
    "export": {
        "format": "png_sequence", "exr_bit_depth": "16f",
        "exr_compression": "ZIP", "dwa_quality": 45, "fps": 25,
    },
}

# 预设：专业用户一键套参数，套完所有参数还能再单项改，不藏起来。
PRESETS = [
    {"id": "1080p_fast", "name": "1080p 快速",
     "remark": "先看效果：max-size 720，warmup 5，ViTMatte 只修关键帧",
     "params": {"matanyone2": {"max_size": 720, "warmup": 5},
                "export": {"format": "png_sequence"}}},
    {"id": "1080p_quality", "name": "1080p 画质",
     "remark": "默认推荐：max-size 1080，warmup 10，时间平滑 0.55",
     "params": {"matanyone2": {"max_size": 1080, "warmup": 10},
                "export": {"format": "png_sequence"}}},
    {"id": "4k_proxy", "name": "4K 代理",
     "remark": "4K 先降到 1280 出 alpha 再套回原片，显存稳",
     "params": {"matanyone2": {"max_size": 1280, "warmup": 10},
                "export": {"format": "exr_sequence", "exr_compression": "ZIP"}}},
    {"id": "archive", "name": "存档",
     "remark": "EXR 16f + PIZ（有颗粒）或 ZIP，长期存档用",
     "params": {"export": {"format": "exr_sequence", "exr_bit_depth": "16f",
                           "exr_compression": "PIZ"}}},
]


class BridgeError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code
        self.message = message


def module_dir(module):
    return os.path.join(MODULES_DIR, module)


def module_installed(module):
    """模块装没装：modules/<module>/runner.py 在不在。"""
    return os.path.isfile(os.path.join(module_dir(module), "runner.py"))


def model_path(model):
    return os.path.join(MODELS_DIR, model["module"], model["file"])


def require_module(module):
    if not module_installed(module):
        raise BridgeError(
            "MODULE_NOT_INSTALLED",
            "模块 %s 没装：modules/%s/ 文件夹里没有 runner.py。\n"
            "去模型管理里看缺什么，或从安装包里把 modules/%s/ 拷回来。" % (module, module, module))


def require_model(model_id):
    model = by_id(model_id)
    if model is None:
        raise BridgeError("MODEL_UNKNOWN", "不认识这个模型：%s" % model_id)
    path = model_path(model)
    if not os.path.isfile(path):
        raise BridgeError(
            "MODEL_NOT_INSTALLED",
            "模型 %s 没下载：models/%s/%s 不存在。\n"
            "打开模型管理，下载 %s（%s）再试；也可以只拷这个文件过来。" % (
                model["name"], model["module"], model["file"],
                model["name"], model["remark"]))
    return model, path


def _as_int(params, key, default, minimum, maximum, label):
    """取整型参数：不是数字、超出范围都报清楚错，不让它在后面炸成
    INTERNAL_ERROR 或静默变成别的值。"""
    raw = params.get(key, default)
    try:
        value = int(raw)
    except (TypeError, ValueError):
        raise BridgeError("PARAM_INVALID",
                          "参数 %s 不是数字：%r，请改成 %d 到 %d 之间的整数。"
                          % (label, raw, minimum, maximum))
    if value < minimum or value > maximum:
        raise BridgeError("PARAM_INVALID",
                          "参数 %s 超出范围：%d，只能在 %d 到 %d 之间。"
                          % (label, value, minimum, maximum))
    return value


def _as_float(params, key, default, minimum, maximum, label):
    raw = params.get(key, default)
    try:
        value = float(raw)
    except (TypeError, ValueError):
        raise BridgeError("PARAM_INVALID",
                          "参数 %s 不是数字：%r。" % (label, raw))
    if value < minimum or value > maximum:
        raise BridgeError("PARAM_INVALID",
                          "参数 %s 超出范围：%s，只能在 %s 到 %s 之间。"
                          % (label, value, minimum, maximum))
    return value


def run_runner(module, payload):
    """调 modules/<module>/runner.py 子进程，传 JSON，收 JSON。
    runner 说 ok:true 也要验：fg/alpha/mask 列表是空的就等于没跑成，
    不能当成功回给界面。"""
    runner = os.path.join(module_dir(module), "runner.py")
    proc = subprocess.run(
        [sys.executable, runner],
        input=json.dumps(payload), capture_output=True, text=True, timeout=3600)
    if proc.returncode != 0:
        err = (proc.stderr or proc.stdout or "").strip()[-800:]
        raise BridgeError("RUNNER_FAILED",
                          "模块 %s 跑失败了：\n%s" % (module, err or "没有报错信息"))
    try:
        result = json.loads(proc.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        raise BridgeError("RUNNER_BAD_OUTPUT",
                          "模块 %s 的输出不是合法 JSON，请看日志。" % module)
    if isinstance(result, dict) and result.get("ok") is True:
        empty = False
        if module == "sam2":
            empty = not result.get("masks")
        elif module in ("matanyone2", "rvm"):
            empty = not result.get("fg") or not result.get("alpha")
        elif module == "vitmatte":
            empty = not result.get("alpha")
        if empty:
            raise BridgeError(
                "RUNNER_EMPTY_RESULT",
                "模块 %s 说跑完了，但没产出任何文件（输出列表是空的），"
                "这不算成功。请检查输入路径和模型，再看桥日志。" % module)
    return result


# ---------------- 业务方法 ----------------

def do_ping(params):
    return {"version": VERSION, "app_dir": APP_DIR, "ok": True}


def do_list_modules(params):
    out = []
    for module in ("sam2", "matanyone2", "vitmatte", "rvm"):
        out.append({
            "module": module,
            "installed": module_installed(module),
            "runner": os.path.join(module_dir(module), "runner.py"),
            "models": [m["id"] for m in by_module(module)],
        })
    return {"modules": out}


def do_get_model_status(params):
    out = []
    for model in MODELS:
        path = model_path(model)
        installed = os.path.isfile(path)
        out.append({
            "id": model["id"], "module": model["module"], "name": model["name"],
            "file": model["file"], "size_mb": model.get("size_mb"),
            "remark": model["remark"], "license": model["license"],
            "url": model.get("url"), "mirror_url": model.get("mirror_url"),
            "gated": model.get("gated", False),
            "recommended": model.get("recommended", False),
            "installed": installed,
            "installed_bytes": os.path.getsize(path) if installed else 0,
            "module_installed": module_installed(model["module"]),
        })
    return {"models": out, "models_dir": MODELS_DIR}


def do_get_defaults(params):
    return {"defaults": DEFAULTS, "presets": PRESETS,
            "recommended": {m: recommended_id(m) for m in ("sam2", "matanyone2", "vitmatte")}}


def do_list_exr_compressions(params):
    return {"compressions": list_exr_compressions(),
            "default": exporters.DEFAULT_EXR_COMPRESSION,
            "default_dwa_quality": exporters.DEFAULT_DWA_QUALITY}


def do_import_video(params):
    path = params.get("path", "")
    if not path or not os.path.isfile(path):
        raise BridgeError("FILE_NOT_FOUND", "找不到视频文件：%s" % path)
    # 优先用 ffprobe（快，不解码）；没有就用 OpenCV 兜底。
    info = None
    try:
        proc = subprocess.run(
            ["ffprobe", "-v", "quiet", "-print_format", "json",
             "-show_streams", "-show_format", path],
            capture_output=True, text=True, timeout=30)
        if proc.returncode == 0:
            data = json.loads(proc.stdout)
            stream = next(s for s in data["streams"] if s["codec_type"] == "video")
            num, den = stream["avg_frame_rate"].split("/")
            fps = float(num) / float(den) if float(den) else 0.0
            info = {
                "path": path,
                "width": int(stream["width"]), "height": int(stream["height"]),
                "fps": fps,
                "duration": float(data["format"].get("duration", 0)),
                "frames": int(stream.get("nb_frames") or 0),
                "codec": stream.get("codec_name", ""),
            }
    except (ValueError, StopIteration, OSError, subprocess.SubprocessError):
        info = None
    if info is None:
        try:
            import cv2
            cap = cv2.VideoCapture(path)
            if not cap.isOpened():
                raise BridgeError("VIDEO_UNREADABLE",
                                  "打不开这个视频：%s\n换个 MP4/MOV 再试。" % path)
            info = {
                "path": path,
                "width": int(cap.get(cv2.CAP_PROP_FRAME_WIDTH)),
                "height": int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT)),
                "fps": cap.get(cv2.CAP_PROP_FPS),
                "duration": 0,
                "frames": int(cap.get(cv2.CAP_PROP_FRAME_COUNT)),
                "codec": "",
            }
            cap.release()
        except ImportError:
            raise BridgeError(
                "NO_PROBE_TOOL",
                "没有 ffprobe 也没有 OpenCV，读不到视频信息。\n"
                "装 ffmpeg（加进 PATH）或装 OpenCV 再试。")
    if info["duration"] > 10:
        info["warning"] = ("这段片子 %.1f 秒，超过 10 秒：建议先切成 5-10 秒一段跑，"
                           "显存和稳定性都好很多。" % info["duration"])
    # 抽第一帧给导入页预览（粗选页打点也用它）。
    import tempfile
    preview = os.path.join(tempfile.gettempdir(), "mattebox_first_frame.png")
    try:
        proc = subprocess.run(
            ["ffmpeg", "-y", "-v", "error", "-i", path,
             "-frames:v", "1", preview],
            capture_output=True, text=True, timeout=60)
        if proc.returncode == 0 and os.path.isfile(preview):
            info["first_frame"] = preview
    except (OSError, subprocess.SubprocessError):
        pass
    # 解帧：SAM2 跟踪要的是帧文件夹，不是视频文件。
    # 以前这步根本没做，导入完直接去跟踪一定会报“没有帧文件夹”。
    # 帧范围和代理从界面传：start_frame / end_frame（-1 = 到结尾）、
    # proxy = none / half / quarter（4K 先降一半/四分之一跑，省显存）。
    frame_dir, frame_count = _extract_frames(
        path, info,
        start_frame=_as_int(params, "start_frame", 0, 0, 10 ** 9, "起始帧"),
        end_frame=_as_int(params, "end_frame", -1, -1, 10 ** 9, "结束帧"),
        proxy=params.get("proxy", "none"))
    info["frame_dir"] = frame_dir
    info["frame_count"] = frame_count
    return info


def _extract_frames(path, info, start_frame=0, end_frame=-1, proxy="none"):
    """把视频解成 PNG 帧，返回 (帧文件夹, 帧数)。优先 ffmpeg，没有就用 cv2。
    帧文件夹放在视频旁边：<视频名>_frames，重复导入会覆盖重解。"""
    stem = os.path.splitext(os.path.basename(path))[0]
    frame_dir = os.path.join(os.path.dirname(path) or ".", stem + "_frames")
    os.makedirs(frame_dir, exist_ok=True)
    pattern = os.path.join(frame_dir, "frame_%04d.png")
    if proxy not in ("none", "half", "quarter"):
        raise BridgeError("PARAM_INVALID",
                          "代理模式只能是 none / half / quarter，收到的是：%s" % proxy)
    total = info.get("frames") or 0
    if end_frame >= 0 and end_frame < start_frame:
        raise BridgeError("PARAM_INVALID",
                          "帧范围不对：结束帧 %d 比起始帧 %d 还小。"
                          % (end_frame, start_frame))
    count = None
    if end_frame >= 0:
        count = end_frame - start_frame + 1
    elif total:
        count = total - start_frame
    # 优先 ffmpeg（快，还能直接做代理缩放）；帧率未知时 -ss 算不出秒数，
    # 直接走 cv2 兜底按帧号跳。
    use_ffmpeg = bool(info.get("fps"))
    if use_ffmpeg:
        try:
            cmd = ["ffmpeg", "-y", "-v", "error"]
            if start_frame:
                cmd += ["-ss", str(start_frame / info["fps"])]
            cmd += ["-i", path]
            vf = []
            if proxy == "half":
                vf.append("scale=iw/2:ih/2")
            elif proxy == "quarter":
                vf.append("scale=iw/4:ih/4")
            if vf:
                cmd += ["-vf", ",".join(vf)]
            if count:
                cmd += ["-frames:v", str(count)]
            cmd += [pattern]
            proc = subprocess.run(cmd, capture_output=True, text=True, timeout=3600)
            if proc.returncode != 0:
                raise BridgeError(
                    "VIDEO_EXTRACT_FAILED",
                    "解帧失败了：%s\n%s" % (path, proc.stderr.strip()[-500:]))
        except FileNotFoundError:
            use_ffmpeg = False
    if not use_ffmpeg:
        # 没有 ffmpeg：cv2 兜底，一帧一帧读出来写 PNG。
        try:
            import cv2
        except ImportError:
            raise BridgeError(
                "NO_EXTRACT_TOOL",
                "没有 ffmpeg 也没有 OpenCV，解不了帧。\n"
                "装 ffmpeg（加进 PATH）或装 OpenCV 再试。")
        cap = cv2.VideoCapture(path)
        if not cap.isOpened():
            raise BridgeError("VIDEO_UNREADABLE",
                              "打不开这个视频：%s\n换个 MP4/MOV 再试。" % path)
        if start_frame:
            cap.set(cv2.CAP_PROP_POS_FRAMES, start_frame)
        idx = 0
        while count is None or idx < count:
            ok, frame = cap.read()
            if not ok:
                break
            if proxy == "half":
                frame = cv2.resize(frame, None, fx=0.5, fy=0.5,
                                   interpolation=cv2.INTER_AREA)
            elif proxy == "quarter":
                frame = cv2.resize(frame, None, fx=0.25, fy=0.25,
                                   interpolation=cv2.INTER_AREA)
            cv2.imwrite(os.path.join(frame_dir, "frame_%04d.png" % idx), frame)
            idx += 1
        cap.release()
    import glob
    files = sorted(glob.glob(os.path.join(frame_dir, "frame_*.png")))
    if not files:
        raise BridgeError("VIDEO_EXTRACT_FAILED",
                          "解帧后一帧都没出来：%s\n换个 MP4/MOV 再试。" % path)
    return frame_dir, len(files)


def do_sam2_track(params):
    model_id = params.get("model", "sam2.1_hiera_base_plus")
    # 校验放前面：参数错了先报参数错，别让“缺模型”把它盖住。
    frame_dir = params.get("frame_dir", "")
    if not frame_dir or not os.path.isdir(frame_dir):
        raise BridgeError(
            "NO_FRAME_DIR",
            "没有帧文件夹：先在导入页导入视频（导入时会把视频解成帧），"
            "再来跟踪。")
    _as_int(params, "frame_idx", 0, 0, 10 ** 9, "起始帧号")
    _as_int(params, "obj_id", 1, 1, 10 ** 9, "目标编号")
    _as_float(params, "threshold", 0.0, -10.0, 10.0, "mask 阈值")
    require_module("sam2")
    model, path = require_model(model_id)
    payload = dict(params)
    payload["model_path"] = path
    payload["config"] = params.get("config", "")
    return run_runner("sam2", payload)


def do_matanyone2_matte(params):
    model_id = params.get("model", "matanyone2")
    if model_id.startswith("rvm_"):
        # RVM 还没接通：桥在这里直接拦下来，别等进了 runner 才报，
        # 也别让界面以为点了就能跑。
        raise BridgeError(
            "RVM_NOT_IMPLEMENTED",
            "RVM 还是 Phase 2，还没接通：先用 MatAnyone2，RVM 的视频读/写"
            "还没接好。模型可以先下载着，等 Phase 2。")
    # 参数校验放 require_model 前面：参数错了先报参数错。
    _as_int(params, "warmup", 10, 0, 60, "预热帧数")
    _as_int(params, "erode", 10, 0, 64, "腐蚀")
    _as_int(params, "dilate", 10, 0, 64, "膨胀")
    max_size = params.get("max_size", 1080)
    try:
        max_size = int(max_size)
    except (TypeError, ValueError):
        raise BridgeError("PARAM_INVALID", "参数 最大边 不是数字：%r。" % (max_size,))
    if max_size != -1 and max_size < 64:
        raise BridgeError("PARAM_INVALID",
                          "参数 最大边 超出范围：%d，只能是 -1（不限）或不小于 64。"
                          % max_size)
    _as_float(params, "temporal_smooth_strength", 0.55, 0.0, 1.0, "时间平滑强度")
    require_module("matanyone2")
    model, path = require_model(model_id)
    payload = dict(params)
    payload["model_path"] = path
    payload["module"] = "matanyone2"
    return run_runner("matanyone2", payload)


def do_vitmatte_refine(params):
    model_id = params.get("model", "vitmatte_base")
    # 参数校验放 require_model 前面：参数错了先报参数错。
    _as_float(params, "threshold", 0.5, 0.0, 1.0, "trimap 阈值")
    _as_int(params, "core_erode", 10, 0, 64, "核心腐蚀")
    _as_int(params, "outer_dilate", 10, 0, 64, "外扩")
    _as_int(params, "despill_strength", 50, 0, 100, "去溢色强度")
    _as_int(params, "feather", 0, 0, 64, "羽化")
    _as_int(params, "blur_radius", 0, 0, 64, "模糊半径")
    _as_int(params, "shrink_expand", 0, -64, 64, "收缩/扩张")
    require_module("vitmatte")
    model, path = require_model(model_id)
    payload = dict(params)
    payload["model_path"] = path
    return run_runner("vitmatte", payload)


def _expand_pattern(pattern):
    """把 fg_%04d.png 这种通配符展开成排好序的文件列表。"""
    import glob
    import re
    if "%" in pattern:
        glob_pattern = re.sub(r"%\d*d", "*", pattern)
        files = sorted(glob.glob(glob_pattern))
    else:
        files = [pattern] if os.path.isfile(pattern) else []
    return files


_PREFIX_BAD = set('/\\:*?"<>|')


def _validate_export_params(params):
    """导出参数校验：不在这里拦，错误会变成含糊的 INTERNAL_ERROR，
    或者更糟——静默写出错误的结果。"""
    fmt = params.get("format", "png_sequence")
    if fmt not in ("png_sequence", "exr_sequence", "prores4444"):
        raise BridgeError("EXPORT_UNKNOWN_FORMAT", "不支持的导出格式：%s" % fmt)
    out_dir = params.get("out_dir", "")
    if not out_dir:
        raise BridgeError("EXPORT_NO_OUT_DIR",
                          "没给导出目录：先在导出页选一个输出文件夹。")
    prefix = params.get("prefix", "clip")
    if (not prefix or prefix in (".", "..") or ".." in prefix.split(os.sep)
            or any(c in _PREFIX_BAD for c in prefix)):
        raise BridgeError("EXPORT_BAD_PREFIX",
                          "文件名前缀不能用：%r\n前缀只能用字母、数字、中文、"
                          "下划线、横杠、空格，不能带 / \\ : * ? \" < > |，"
                          "也不能是 ..。" % prefix)
    try:
        fps = int(params.get("fps", 25))
    except (TypeError, ValueError):
        raise BridgeError("PARAM_INVALID",
                          "参数 帧率 不是数字：%r。" % (params.get("fps"),))
    if fps < 1 or fps > 120:
        raise BridgeError("PARAM_INVALID",
                          "参数 帧率 超出范围：%d，只能在 1 到 120 之间。" % fps)
    dwa = params.get("dwa_quality", 45)
    try:
        dwa = int(dwa)
    except (TypeError, ValueError):
        raise BridgeError("PARAM_INVALID",
                          "参数 DWAA 质量 不是数字：%r。" % (dwa,))
    if dwa < 0 or dwa > 100:
        raise BridgeError("PARAM_INVALID",
                          "参数 DWAA 质量 超出范围：%d，只能在 0 到 100 之间。"
                          % dwa)
    bit_depth = params.get("exr_bit_depth", "16f")
    if fmt == "exr_sequence" and bit_depth not in ("16f", "32f"):
        raise BridgeError("PARAM_INVALID",
                          "EXR 位深只能是 16f 或 32f，收到的是：%s" % bit_depth)
    compression = params.get("exr_compression", "ZIP")
    if fmt == "exr_sequence" and compression not in exporters.EXR_COMPRESSIONS:
        raise BridgeError("PARAM_INVALID",
                          "不支持的 EXR 压缩：%s" % compression)
    return fmt, out_dir, prefix, fps, dwa, bit_depth, compression


def do_export(params):
    fg_pattern = params.get("fg_pattern", "")
    alpha_pattern = params.get("alpha_pattern", "")
    if not fg_pattern or not alpha_pattern:
        raise BridgeError("EXPORT_NO_INPUT",
                          "导出没有输入：先在抠像页跑出前景 + alpha 序列再导出。")
    fmt, out_dir, prefix, fps, dwa, bit_depth, compression = \
        _validate_export_params(params)
    # 前景/alpha 勾选：只对 PNG 序列有意义（能单导一边）；
    # EXR 是前景+alpha 合成的一个文件、ProRes 必须两路都有，缺一边就报错。
    export_fg = params.get("export_fg", True)
    export_alpha = params.get("export_alpha", True)
    if isinstance(export_fg, str):
        export_fg = export_fg.lower() in ("1", "true", "yes")
    if isinstance(export_alpha, str):
        export_alpha = export_alpha.lower() in ("1", "true", "yes")
    if not export_fg and not export_alpha:
        raise BridgeError("EXPORT_NOTHING_SELECTED",
                          "前景和 alpha 都没勾：至少勾一个再导出。")
    if fmt in ("exr_sequence", "prores4444") and not (export_fg and export_alpha):
        raise BridgeError(
            "EXPORT_NEEDS_BOTH",
            "%s 必须同时有前景和 alpha 才能导：%s 是合成文件，缺一边"
            "写不出来；只想导一边请换 PNG 序列。"
            % ("EXR" if fmt == "exr_sequence" else "ProRes 4444",
               "EXR" if fmt == "exr_sequence" else "ProRes 4444"))
    os.makedirs(out_dir, exist_ok=True)
    if fmt == "prores4444":
        out_path = os.path.join(out_dir, prefix + "_prores4444.mov")
        exporters.export_prores4444(fg_pattern, alpha_pattern, out_path, fps=fps)
        result = {"files": [out_path], "frames": _count_pattern(fg_pattern),
                  "out_path": out_path}
    elif fmt == "png_sequence":
        fg_files = _expand_pattern(fg_pattern)
        al_files = _expand_pattern(alpha_pattern)
        _check_sequences(fg_files, al_files, fg_pattern, alpha_pattern)
        which = ("both" if export_fg and export_alpha
                 else "fg" if export_fg else "alpha")
        written = exporters.write_png_sequence(
            fg_files, al_files, out_dir, prefix, which=which)
        files = []
        for pair in written:
            files.extend([p for p in pair if p])
        result = {"files": files, "frames": len(written)}
    else:  # exr_sequence
        fg_files = _expand_pattern(fg_pattern)
        al_files = _expand_pattern(alpha_pattern)
        _check_sequences(fg_files, al_files, fg_pattern, alpha_pattern)
        written = exporters.write_exr_sequence(
            fg_files, al_files, out_dir, prefix,
            bit_depth=bit_depth, compression=compression, dwa_quality=dwa)
        result = {"files": written, "frames": len(written)}
    # MP4 预览（导出页勾选时才出）：黑底合成，只看效果，不当正式输出。
    preview_mp4 = params.get("preview_mp4", False)
    if isinstance(preview_mp4, str):
        preview_mp4 = preview_mp4.lower() in ("1", "true", "yes")
    if preview_mp4:
        preview_path = os.path.join(out_dir, prefix + "_preview.mp4")
        exporters.export_mp4_preview(
            fg_pattern, alpha_pattern, preview_path, fps=fps)
        result["preview_mp4"] = preview_path
        result["files"] = result["files"] + [preview_path]
    return result


def _count_pattern(pattern):
    return len(_expand_pattern(pattern))


def _check_sequences(fg_files, al_files, fg_pattern, alpha_pattern):
    if not fg_files or not al_files:
        raise BridgeError(
            "EXPORT_NO_FRAMES",
            "没找到前景/alpha 序列文件：\n前景：%s（%d 帧）\n"
            "alpha：%s（%d 帧）" % (fg_pattern, len(fg_files),
                                   alpha_pattern, len(al_files)))
    if len(fg_files) != len(al_files):
        raise BridgeError(
            "EXPORT_FRAME_MISMATCH",
            "前景和 alpha 帧数不一样：前景 %d 帧，alpha %d 帧，"
            "先检查抠像输出，别硬转。" % (len(fg_files), len(al_files)))


# 下载管理器（单例，桥进程内常驻；并行任务跑在线程里，进度走事件）。
_download_manager = None
_download_lock = threading.Lock()


def _manager():
    global _download_manager
    with _download_lock:
        if _download_manager is None:
            _download_manager = DownloadManager(
                MODELS_DIR, max_parallel=3, on_progress=_on_download_progress)
        return _download_manager


def _emit(obj):
    sys.stdout.write(json.dumps(obj, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def _on_download_progress(task):
    total = task.total or 0
    percent = (task.downloaded / total * 100) if total else 0
    _emit({"event": "downloadProgress", "data": {
        "model_id": task.model["id"],
        "status": task.status,
        "downloaded": task.downloaded, "total": total,
        "percent": round(percent, 1),
        "speed_bps": task.speed_bps,
        "error": task.error,
    }})


def do_download_model(params):
    model = by_id(params.get("model_id", ""))
    if model is None:
        raise BridgeError("MODEL_UNKNOWN", "不认识这个模型：%s" % params.get("model_id"))
    if model.get("gated"):
        raise BridgeError(
            "MODEL_GATED",
            "模型 %s 要先在 Hugging Face 申请权限并登录（facebook/sam3 是门控仓库），"
            "批了之后用 hf auth login 登录一次，再回来下载。" % model["name"])
    _manager().start(model)
    return {"model_id": model["id"], "status": "started"}


def do_get_download_status(params):
    return {"downloads": _manager().all_status()}


def do_pause_download(params):
    task = _manager().pause(params.get("model_id", ""))
    return {"model_id": params.get("model_id"), "status": task.status if task else "idle"}


def do_cancel_download(params):
    task = _manager().cancel(params.get("model_id", ""))
    return {"model_id": params.get("model_id"), "status": task.status if task else "idle"}


METHODS = {
    "ping": do_ping,
    "listModules": do_list_modules,
    "getModelStatus": do_get_model_status,
    "getDefaults": do_get_defaults,
    "listExrCompressions": do_list_exr_compressions,
    "importVideo": do_import_video,
    "sam2Track": do_sam2_track,
    "matanyone2Matte": do_matanyone2_matte,
    "vitmatteRefine": do_vitmatte_refine,
    "export": do_export,
    "downloadModel": do_download_model,
    "getDownloadStatus": do_get_download_status,
    "pauseDownload": do_pause_download,
    "cancelDownload": do_cancel_download,
}


def main():
    log("MatteBox bridge %s started, app_dir=%s" % (VERSION, APP_DIR))
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except ValueError:
            _emit({"id": None, "ok": False,
                   "error": {"code": "BAD_JSON", "message": "请求不是合法 JSON"}})
            continue
        req_id = req.get("id")
        method = req.get("method", "")
        params = req.get("params") or {}
        fn = METHODS.get(method)
        if fn is None:
            _emit({"id": req_id, "ok": False, "error": {
                "code": "METHOD_UNKNOWN",
                "message": "桥没有这个方法：%s（Phase 1 未接通）" % method}})
            continue
        try:
            result = fn(params)
            _emit({"id": req_id, "ok": True, "result": result})
        except BridgeError as e:
            _emit({"id": req_id, "ok": False,
                   "error": {"code": e.code, "message": e.message}})
        except Exception as e:  # noqa: BLE001 - 桥不能因为一个请求崩掉
            log("method %s failed: %r" % (method, e))
            _emit({"id": req_id, "ok": False, "error": {
                "code": "INTERNAL_ERROR",
                "message": "内部错误：%s（看桥日志）" % e}})
    log("MatteBox bridge exiting (stdin closed)")


if __name__ == "__main__":
    main()
