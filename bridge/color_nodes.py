# -*- coding: utf-8 -*-
"""色彩类节点（调色 / OCIO / 色域转线性 / 通道模型）的序列帧处理。

四个桥方法共用一条管线：读输入序列（PNG/JPG，float 0..1）→ 逐帧
numpy 变换（color_math.py）→ 写 PNG 序列到节点自己的 out_dir。
alpha 原样保留（pre-divide/post-multiply 开了才动 RGB 与 alpha 的关系）；
effect mask（蓝口）给了就按蒙版亮度混合原图与结果（Fusion 语义）。
进度走 taskProgress（带 node_id），停止/暂停走 task_control 现有机制。

诚实边界：PNG 序列是 8 位，线性光 >1 的部分写出时会被限幅到 1，
回包里 clipped 字段会说明；要保浮点请走 EXR 导出节点。
OCIO：装了 PyOpenColorIO 且给了 config 就真用 config；没装/没 config
时用内置数学（原色矩阵+曲线+ACES 近似），回包 ocio_engine 明确标注，
选了内置认不出的空间且没 config 直接中文报错，绝不假装转了。
"""
from __future__ import annotations

import os

import numpy as np

import color_math
from common import BridgeError, _as_bool, _check_str, _expand_pattern
from node_outputs import build_outputs, require_out_dir
from task_control import _check_stop, emit_progress

_BUILTIN_LOOKS = ("", "none", "aces_filmic", "aces_fitted")


def _merged_params(params):
    """节点参数可以平铺，也可以放在 node_params 里（工程文件原样透传）。"""
    merged = {}
    nested = params.get("node_params")
    if isinstance(nested, dict):
        merged.update(nested)
    for key, value in params.items():
        if key != "node_params":
            merged[key] = value
    return merged


def _input_files(params):
    files = params.get("frames") or params.get("input_files")
    if files:
        if not isinstance(files, list) or not all(
                isinstance(f, str) for f in files):
            raise BridgeError("PARAM_INVALID",
                              "frames 必须是图片文件路径的列表。")
        missing = [f for f in files if not os.path.isfile(f)]
        if missing:
            raise BridgeError("FILE_NOT_FOUND",
                              "输入序列里有文件找不到：%s" % missing[0])
        return list(files)
    pattern = params.get("input_pattern") or ""
    if not pattern and params.get("input_dir"):
        _check_str(params["input_dir"], "输入目录")
        pattern = os.path.join(params["input_dir"],
                               params.get("input_name", "frame_%04d.png"))
    _check_str(pattern, "输入序列")
    if not pattern:
        raise BridgeError(
            "PARAM_INVALID",
            "没给输入序列：上游节点还没跑，或者没接线。"
            "先跑上游节点，再跑这个节点。")
    files = _expand_pattern(pattern)
    if not files:
        raise BridgeError(
            "FILE_NOT_FOUND",
            "输入序列一帧都找不到：%s\n上游节点的结果可能被删了，"
            "重新跑一遍上游节点。" % pattern)
    return files


def _effect_mask_files(params, count):
    pattern = params.get("effect_mask_pattern") or ""
    if not pattern:
        return None
    _check_str(pattern, "效果蒙版序列")
    files = _expand_pattern(pattern)
    if len(files) != count:
        raise BridgeError(
            "PARAM_INVALID",
            "效果蒙版有 %d 帧，输入有 %d 帧，帧数对不上，"
            "没法逐帧混合。检查蓝口接的是不是同一段素材。"
            % (len(files), count))
    return files


def _read_frame(path):
    """读一帧 → (rgb float64 HxWx3 0..1, alpha float64 HxW 或 None)。"""
    try:
        from PIL import Image
    except ImportError:
        raise BridgeError("NO_IMAGE_LIB",
                          "没装 Pillow，读不了图片帧。装 Pillow 再试。")
    try:
        with Image.open(path) as img:
            img.load()
            if img.mode in ("RGBA", "LA", "PA"):
                rgba = np.asarray(img.convert("RGBA"), dtype=np.float64)
                return rgba[..., :3] / 255.0, rgba[..., 3] / 255.0
            rgb = np.asarray(img.convert("RGB"), dtype=np.float64)
            return rgb / 255.0, None
    except BridgeError:
        raise
    except Exception as e:
        raise BridgeError("SEQUENCE_FRAME_CORRUPT",
                          "这帧图片读不出来，文件可能坏了：%s\n%s" % (path, e))


def _write_frame(path, rgb, alpha):
    """写一帧 PNG（8 位）。返回被限幅的像素比例（>1 或 <0 的通道占比）。"""
    from PIL import Image
    clipped = float(np.mean((rgb > 1.0) | (rgb < 0.0))) if rgb.size else 0.0
    data = np.clip(np.round(rgb * 255.0), 0, 255).astype(np.uint8)
    if alpha is not None:
        a = np.clip(np.round(alpha * 255.0), 0, 255).astype(np.uint8)
        Image.fromarray(np.dstack([data, a]), "RGBA").save(path)
    else:
        Image.fromarray(data, "RGB").save(path)
    return clipped


def _pre_post(rgb, alpha, params, transform):
    """pre-divide/post-multiply（Fusion 语义）：预乘图先除 alpha 再调色、
    调完乘回去，边缘不发黑。alpha 为 None 或开关没开时直接变换。"""
    pre = _as_bool(params, "pre_divide", False, "预除开关")
    post = _as_bool(params, "post_multiply", False, "后乘开关")
    work = rgb
    if pre and alpha is not None:
        safe = np.maximum(alpha, 1e-6)[..., None]
        work = np.where(alpha[..., None] > 1e-6, rgb / safe, rgb)
    out = transform(work)
    if post and alpha is not None:
        out = out * alpha[..., None]
    return out


def _run_sequence(params, label, transform, extra_result=None):
    """四节点共用管线。transform(rgb, params, index) → 新 rgb。"""
    params = _merged_params(params)
    files = _input_files(params)
    masks = _effect_mask_files(params, len(files))
    out_dir = require_out_dir(params)
    node_id = params.get("node_id", "")
    written = []
    clipped_total = 0.0
    size = None
    for index, src in enumerate(files):
        _check_stop(label)
        rgb, alpha = _read_frame(src)
        if size is None:
            size = rgb.shape[:2]
        elif rgb.shape[:2] != size:
            raise BridgeError(
                "SEQUENCE_FRAME_MISMATCH",
                "输入序列帧尺寸不一致：第 %d 帧是 %dx%d，前面的是 %dx%d。"
                % (index, rgb.shape[1], rgb.shape[0], size[1], size[0]))
        out = _pre_post(rgb, alpha, params,
                        lambda work, i=index: transform(work, params, i))
        if masks is not None:
            mask_rgb, _ = _read_frame(masks[index])
            weight = (mask_rgb @ np.array([0.2126, 0.7152, 0.0722]))[..., None]
            out = rgb + (out - rgb) * np.clip(weight, 0.0, 1.0)
        dest = os.path.join(out_dir, "frame_%04d.png" % index)
        clipped_total += _write_frame(dest, out, alpha)
        written.append(dest)
        emit_progress(label, index + 1, len(files), node_id)
    result = {
        "node_id": node_id, "out_dir": out_dir,
        "frame_count": len(written), "frames": len(written),
        "first_frame": written[0] if written else "",
        "width": size[1] if size else 0, "height": size[0] if size else 0,
        "clipped_ratio": round(clipped_total / max(len(written), 1), 6),
        "outputs": build_outputs(node_id, out_dir, {"image": written}),
    }
    if result["clipped_ratio"] > 0:
        result["warning"] = ("有像素超出 0..1 被限幅（8 位 PNG 存不下"
                             "线性光的高光）；要保浮点请走 EXR 导出。")
    if extra_result:
        result.update(extra_result)
    return result


def _validate_corrector_params(params):
    """调色参数范围校验：写错范围中文报错，不静默钳制。"""
    from common import _as_float
    for range_name in color_math.RANGES:
        for key, lo, hi in (("tint_r", -1, 1), ("tint_g", -1, 1),
                            ("tint_b", -1, 1), ("hue", -180, 180),
                            ("saturation", 0, 4), ("contrast", 0, 4),
                            ("gain", 0, 8), ("lift", -1, 1),
                            ("gamma", 0.1, 4), ("brightness", -1, 1)):
            full = "%s_%s" % (range_name, key)
            if params.get(full) is not None:
                _as_float(params, full, 0.0, lo, hi, "调色参数 %s" % full)
    for key, lo, hi in (("level_black", -0.5, 1), ("level_white", 0, 2),
                        ("level_gamma", 0.1, 4), ("level_out_low", -0.5, 1),
                        ("level_out_high", 0, 2),
                        ("range_shadow_end", 0.01, 1),
                        ("range_highlight_start", 0, 0.99)):
        if params.get(key) is not None:
            _as_float(params, key, 0.0, lo, hi, "调色参数 %s" % key)
    for color in color_math.SUPPRESS_COLORS:
        key = "suppress_%s" % color
        if params.get(key) is not None:
            _as_float(params, key, 0.0, 0.0, 1.0, "抑制强度 %s" % key)


def do_color_corrector(params):
    params = _merged_params(params)
    _validate_corrector_params(params)
    mode = params.get("histogram_mode", "keep")
    if mode not in ("keep", "equalize", "match"):
        raise BridgeError("PARAM_INVALID",
                          "直方图模式只能是 keep / equalize / match，"
                          "收到的是：%s" % mode)
    reference_stats = None
    if mode == "match":
        # Match 需要参考帧：拿 reference_pattern 的第一帧做目标直方图。
        ref_pattern = params.get("reference_pattern") or ""
        ref_files = _expand_pattern(ref_pattern) if ref_pattern else []
        if not ref_files:
            raise BridgeError(
                "PARAM_INVALID",
                "直方图 Match 需要参考帧：给 reference_pattern 指向"
                "参考序列（比如想匹配的那段素材），或把模式改回 keep。")
        ref_rgb, _ = _read_frame(ref_files[0])
        reference_stats = []
        for ch in range(3):
            quantized = np.clip(np.round(
                ref_rgb[..., ch].ravel() * 255.0), 0, 255).astype(int)
            hist = np.bincount(quantized, minlength=256).astype(np.float64)
            reference_stats.append(np.cumsum(hist) / max(hist.sum(), 1.0))

    def transform(rgb, p, _index):
        if mode == "match":
            work = dict(p)
            work["histogram_mode"] = "keep"
            out = color_math.color_correct(rgb, work)
            matched = np.empty_like(out)
            for ch in range(3):
                quantized = np.clip(np.round(
                    out[..., ch].ravel() * 255.0), 0, 255).astype(int)
                hist = np.bincount(quantized, minlength=256).astype(np.float64)
                cdf = np.cumsum(hist) / max(hist.sum(), 1.0)
                lut = np.interp(cdf, reference_stats[ch],
                                np.linspace(0.0, 1.0, 256))
                matched[..., ch] = lut[quantized].reshape(out.shape[:2])
            return matched
        return color_math.color_correct(rgb, p)

    return _run_sequence(params, "调色", transform)


def do_gamut(params):
    """色域/转线性节点（Fusion Gamut）：源/目标空间、去/加曲线、
    白点适应、自定义原色（custom_primaries 给 6 个 xy + 白点）。"""
    params = _merged_params(params)
    src = color_math.canonical_space(params.get("source_space", "srgb"))
    dst = color_math.canonical_space(params.get("output_space", "linear_srgb"))
    for label, value, raw in (("源空间", src, params.get("source_space")),
                              ("目标空间", dst, params.get("output_space"))):
        if value is None and raw != "custom":
            raise BridgeError(
                "PARAM_INVALID",
                "%s不认识：%s。内置空间：%s；自定义原色选 custom 并给"
                " custom_primaries。" % (
                    label, raw, " / ".join(sorted(color_math.SPACES))))
    remove = _as_bool(params, "remove_curve", True, "去曲线开关")
    add = _as_bool(params, "add_curve", True, "加曲线开关")
    adapt = _as_bool(params, "white_adaptation", True, "白点适应开关")
    for key in ("source_curve", "output_curve"):
        curve = params.get(key)
        if curve and curve not in color_math.CURVES:
            raise BridgeError("PARAM_INVALID",
                              "%s不认识：%s。曲线可选：%s" % (
                                  key, curve, " / ".join(color_math.CURVES)))
    custom = params.get("custom_primaries")
    if "custom" in (params.get("source_space"), params.get("output_space")):
        _register_custom_space(custom)

    def transform(rgb, p, _index):
        return color_math.convert_space(
            rgb, src or "custom", dst or "custom",
            remove_curve=remove, add_curve=add, white_adaptation=adapt,
            src_curve=p.get("source_curve") or None,
            dst_curve=p.get("output_curve") or None)

    return _run_sequence(params, "色域转换", transform,
                         {"source_space": src or "custom",
                          "output_space": dst or "custom"})


def _register_custom_space(custom):
    """自定义原色注册成临时空间（进程内）：[rx,ry,gx,gy,bx,by,wx,wy]。"""
    if (not isinstance(custom, list) or len(custom) != 8
            or not all(isinstance(v, (int, float))
                       and not isinstance(v, bool) for v in custom)):
        raise BridgeError(
            "PARAM_INVALID",
            "自定义原色 custom_primaries 必须是 8 个数字："
            "[红x,红y,绿x,绿y,蓝x,蓝y,白x,白y]，收到的是：%r" % (custom,))
    values = [float(v) for v in custom]
    color_math.SPACES["custom"] = {
        "primaries": ((values[0], values[1]), (values[2], values[3]),
                      (values[4], values[5])),
        "white": (values[6], values[7]), "curve": "linear"}


def do_color_space(params):
    """通道模型节点（Fusion ColorSpace）：none / to_color / to_rgb。"""
    params = _merged_params(params)
    conversion = params.get("conversion", "none")
    color_type = params.get("color_type", "hsv")
    if conversion not in ("none", "to_color", "to_rgb"):
        raise BridgeError("PARAM_INVALID",
                          "转换方向只能是 none / to_color / to_rgb，"
                          "收到的是：%s" % conversion)
    if color_type not in color_math.COLOR_TYPES:
        raise BridgeError("PARAM_INVALID",
                          "通道模型不认识：%s。可选：%s" % (
                              color_type, " / ".join(color_math.COLOR_TYPES)))

    def transform(rgb, _p, _index):
        if conversion == "none":
            return rgb.copy()
        if conversion == "to_color":
            return color_math.rgb_to_color(rgb, color_type)
        return color_math.color_to_rgb(rgb, color_type)

    return _run_sequence(params, "通道模型转换", transform,
                         {"conversion": conversion, "color_type": color_type})


def do_ocio_color_space(params):
    """OCIO 节点（Fusion OCIOColorSpace）：config + 源/目标空间 + Look。
    真 OCIO 可用就真用；否则内置数学并在回包标注 ocio_engine。"""
    params = _merged_params(params)
    config_path = params.get("config_path") or ""
    src_name = params.get("source_space", "srgb")
    dst_name = params.get("output_space", "acescg")
    look = params.get("look") or "none"
    _check_str(config_path, "OCIO config 路径")
    if config_path and not os.path.isfile(config_path):
        raise BridgeError(
            "OCIO_CONFIG_NOT_FOUND",
            "OCIO config 文件找不到：%s\n检查路径，或者把 config_path "
            "留空用内置空间（sRGB / Rec.709 / ACEScg 等）。" % config_path)
    try:
        import PyOpenColorIO as ocio
    except ImportError:
        ocio = None
    if config_path and ocio is None:
        raise BridgeError(
            "OCIO_NOT_INSTALLED",
            "给了 OCIO config（%s），但这个 Python 没装 PyOpenColorIO，"
            "读不了 config。\n装 PyOpenColorIO（pip install "
            "opencolorio）再试；或者把 config_path 留空，用内置"
            "空间转换（结果会标注是内置数学，不是真 OCIO）。" % config_path)
    if config_path and ocio is not None:
        return _run_ocio_real(params, ocio, config_path,
                              src_name, dst_name, look)
    # 内置数学路径：空间必须认得，Look 必须是内置的两个 ACES 近似。
    src = color_math.canonical_space(src_name)
    dst = color_math.canonical_space(dst_name)
    if src is None or dst is None:
        bad = src_name if src is None else dst_name
        raise BridgeError(
            "OCIO_CONFIG_REQUIRED",
            "空间「%s」内置数学认不出，需要 OCIO config 才能转。\n"
            "给 config_path 指向你的 .ocio 文件（并装 PyOpenColorIO），"
            "或者改用内置空间：%s。" % (
                bad, " / ".join(sorted(color_math.SPACES))))
    if look not in _BUILTIN_LOOKS:
        raise BridgeError(
            "OCIO_CONFIG_REQUIRED",
            "Look「%s」需要 OCIO config 才能用，内置只有 aces_filmic / "
            "aces_fitted 两个 ACES 近似。\n给 config_path 并装 "
            "PyOpenColorIO，或把 Look 改成内置的。" % look)

    def transform(rgb, _p, _index):
        out = color_math.convert_space(rgb, src, dst)
        if look == "aces_filmic":
            out = color_math.aces_filmic(np.maximum(out, 0.0))
        elif look == "aces_fitted":
            out = color_math.aces_fitted(np.maximum(out, 0.0))
        return out

    return _run_sequence(params, "OCIO 色彩转换", transform, {
        "ocio_engine": "builtin-math",
        "warning_ocio": ("没用真 OCIO：这是内置数学（原色矩阵+曲线"
                         "+ACES 近似），和 OCIO config 的结果会有差别。"
                         "要真 OCIO 请给 config_path 并装 PyOpenColorIO。"),
        "source_space": src, "output_space": dst, "look": look})


def _run_ocio_real(params, ocio, config_path, src_name, dst_name, look):
    """真 PyOpenColorIO 路径：config 里查空间/Look，查不到中文报错。"""
    try:
        config = ocio.Config.CreateFromFile(config_path)
    except Exception as e:
        raise BridgeError("OCIO_CONFIG_INVALID",
                          "OCIO config 读不出来：%s\n%s" % (config_path, e))
    for label, name in (("源空间", src_name), ("目标空间", dst_name)):
        if config.getColorSpace(name) is None:
            raise BridgeError(
                "OCIO_SPACE_UNKNOWN",
                "config 里没有%s「%s」。\n这个 config 的空间有：%s" % (
                    label, name,
                    "、".join(cs.getName() for cs in config.getColorSpaces())))
    if look not in ("", "none") and config.getLook(look) is None:
        raise BridgeError(
            "OCIO_LOOK_UNKNOWN",
            "config 里没有 Look「%s」。\n这个 config 的 Look 有：%s" % (
                look, "、".join(lk.getName() for lk in config.getLooks())
                or "（无）"))
    try:
        if look not in ("", "none"):
            processor = config.getProcessor(
                ocio.LookTransform(src=src_name, dst=dst_name, looks=look))
        else:
            processor = config.getProcessor(src_name, dst_name)
        cpu = processor.getDefaultCPUProcessor()
    except Exception as e:
        raise BridgeError("OCIO_PROCESSOR_FAILED",
                          "OCIO 转换建不起来（%s → %s）：%s"
                          % (src_name, dst_name, e))

    def transform(rgb, _p, _index):
        flat = np.ascontiguousarray(rgb, dtype=np.float32)
        cpu.applyRGB(flat)
        return flat.astype(np.float64)

    return _run_sequence(params, "OCIO 色彩转换", transform, {
        "ocio_engine": "PyOpenColorIO", "config_path": config_path,
        "source_space": src_name, "output_space": dst_name, "look": look})
