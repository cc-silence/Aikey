# -*- coding: utf-8 -*-
"""导出：参数校验 + 导出编排（PNG / EXR / ProRes / MP4 预览）。

只管“导出参数对不对、两路帧数对不对、按什么格式写”。
真正写文件的是 exporters.py（一帧一帧读、写、释放）；
任务怎么停是 task_control.py；日志是 error_log.py。"""
from __future__ import annotations

import os

import exporters
from common import (
    BridgeError, _expand_pattern, _pid_alive,  # noqa: F401  (_pid_alive 供测试/兼容保留)
)
from task_control import (
    _check_stop, _set_partial, current_stop_event,
)

def do_apply_refined(params):
    """把精修结果应用到导出（B1）：精修页只修了几帧关键帧，精修出的
    alpha 在 <outDir>/refined/alpha_%04d.png；导出页读的是抠像出的
    alpha 序列，两边没连起来，精修白做、全程没提示。
    这个方法把抠像 alpha 全拷一份到 <out>/refined_merged/，再用精修过
    的帧按帧号覆盖，返回合并后的 pattern；导出页改用这个 pattern。
    没精修过的帧仍用原 alpha，不丢帧。"""
    import glob
    import re
    import shutil
    alpha_pattern = params.get("alpha_pattern", "")
    refined_dir = params.get("refined_dir", "")
    out_dir = params.get("out_dir", "")
    if not alpha_pattern or not refined_dir or not out_dir:
        raise BridgeError("PARAM_INVALID",
                          "应用精修要给 alpha_pattern / refined_dir / out_dir，"
                          "缺了一个。先跑完抠像和精修再点。")
    matte_files = _expand_pattern(alpha_pattern)
    if not matte_files:
        raise BridgeError("EXPORT_NO_FRAMES",
                          "没找到抠像出的 alpha 序列：%s" % alpha_pattern)
    # R20：别用裸 glob 读 alpha_*.png——混进 alpha_0001_backup.png
    # 也会被当成一帧精修结果。走 _expand_pattern，只认纯数字帧号。
    refined_files = _expand_pattern(os.path.join(refined_dir, "alpha_%04d.png"))
    if not refined_files:
        raise BridgeError("PARAM_INVALID",
                          "精修目录里一帧精修结果都没有：%s\n"
                          "先在精修页修至少一帧再点“应用到导出”。" % refined_dir)

    def _frame_no(path):
        m = re.search(r"(\d+)\.png$", os.path.basename(path))
        return int(m.group(1)) if m else -1

    merged_dir = os.path.join(out_dir, "refined_merged")
    os.makedirs(merged_dir, exist_ok=True)
    # 上次合并的旧帧要先清掉：换个更短的片子再点“应用到导出”，
    # 旧的多余帧还留在目录里，导出按 pattern 展开时会把它们也算进去，
    # 帧数就对不上了。只清纯数字帧号的 alpha 文件，别的东西不动。
    for _old in _expand_pattern(os.path.join(merged_dir, "alpha_%04d.png")):
        try:
            os.remove(_old)
        except OSError:
            pass
    refined_by_no = {_frame_no(p): p for p in refined_files}
    merged = []
    for src in matte_files:
        _check_stop("应用到导出")
        _set_partial(merged=len(merged), total=len(matte_files),
                     merged_dir=merged_dir)
        no = _frame_no(src)
        dst = os.path.join(merged_dir, "alpha_%04d.png" % no if no >= 0
                           else os.path.basename(src))
        if no in refined_by_no:
            shutil.copyfile(refined_by_no[no], dst)
        else:
            shutil.copyfile(src, dst)
        merged.append(dst)
    pattern = os.path.join(merged_dir, "alpha_%04d.png")
    return {"alpha_pattern": pattern, "frames": len(merged),
            "refined_frames": len(refined_by_no),
            "merged_dir": merged_dir}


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
    if os.path.isfile(out_dir):
        # R20：导出目录填成了一个已有的文件（比如误选了视频文件），
        # 以前要等写文件时才炸成含糊的错，现在直接讲清楚。
        raise BridgeError("EXPORT_NO_OUT_DIR",
                          "导出目录不是文件夹，是一个文件：%s\n"
                          "重新选一个文件夹当输出目录。" % out_dir)
    prefix = params.get("prefix", "clip")
    if (not prefix or prefix in (".", "..") or ".." in prefix.split(os.sep)
            or any(c in _PREFIX_BAD for c in prefix)):
        raise BridgeError("EXPORT_BAD_PREFIX",
                          "文件名前缀不能用：%r\n前缀只能用字母、数字、中文、"
                          "下划线、横杠、空格，不能带 / \\ : * ? \" < > |，"
                          "也不能是 ..。" % prefix)
    raw_fps = params.get("fps", 25)
    # 25.9 这种小数以前 int() 直接截成 25，静默改了用户的帧率：
    # 必须是整数，小数就报错，别猜。
    if isinstance(raw_fps, float) and raw_fps != int(raw_fps):
        raise BridgeError("PARAM_INVALID",
                          "参数 帧率 必须是整数，收到的是：%s。" % (raw_fps,))
    try:
        fps = int(raw_fps)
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
    _set_partial(out_dir=out_dir, format=fmt, prefix=prefix)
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
    # 停止标志：导出在工作线程里跑，stopTask 置位后各写出函数逐帧查它。
    stop_event = current_stop_event()
    try:
        return _do_export_inner(params, fmt, out_dir, prefix, fps, dwa,
                                bit_depth, compression, export_fg,
                                export_alpha, stop_event)
    except exporters.ExportStopped as e:
        # 半截序列留在原地，但回 TASK_STOPPED，别当完成。
        raise BridgeError(
            "TASK_STOPPED",
            "已停止：导出被用户停掉了，已写出 %d 帧（不完整），"
            "在 %s 里，不能当正式结果用；想继续就重新点导出。"
            % (e.written, out_dir))


def _do_export_inner(params, fmt, out_dir, prefix, fps, dwa,
                     bit_depth, compression, export_fg, export_alpha,
                     stop_event):
    fg_pattern = params.get("fg_pattern", "")
    alpha_pattern = params.get("alpha_pattern", "")
    if fmt == "prores4444":
        out_path = os.path.join(out_dir, prefix + "_prores4444.mov")
        fg_files = _expand_pattern(fg_pattern)
        al_files = _expand_pattern(alpha_pattern)
        # 以前 ProRes 只查“文件存在”，不查两路帧数一样：帧数不一样时
        # ffmpeg 的 alphamerge 会静默按短的那路截断/错位，出坏片。
        _check_sequences(fg_files, al_files, fg_pattern, alpha_pattern)
        exporters.export_prores4444(fg_pattern, alpha_pattern, out_path,
                                    fps=fps, stop_event=stop_event)
        result = {"files": [out_path], "frames": len(fg_files),
                  "out_path": out_path}
    elif fmt == "png_sequence":
        fg_files = _expand_pattern(fg_pattern)
        al_files = _expand_pattern(alpha_pattern)
        # B20：只导一边时别查另一边——以前 _check_sequences 要求两路
        # 都在，alpha 损坏/尺寸不对也会让“只导前景”失败，违背单导承诺。
        if export_fg:
            _check_one_side(fg_files, fg_pattern, "前景")
        if export_alpha:
            _check_one_side(al_files, alpha_pattern, "alpha")
        if export_fg and export_alpha and len(fg_files) != len(al_files):
            raise BridgeError(
                "EXPORT_FRAME_MISMATCH",
                "前景和 alpha 帧数不一样：前景 %d 帧，alpha %d 帧，"
                "先检查抠像输出，别硬转。" % (len(fg_files), len(al_files)))
        which = ("both" if export_fg and export_alpha
                 else "fg" if export_fg else "alpha")
        written = exporters.write_png_sequence(
            fg_files, al_files, out_dir, prefix, which=which,
            stop_event=stop_event)
        files = []
        for pair in written:
            files.extend([p for p in pair if p])
        result = {"files": files, "frames": len(written), "out_path": out_dir}
    else:  # exr_sequence
        fg_files = _expand_pattern(fg_pattern)
        al_files = _expand_pattern(alpha_pattern)
        _check_sequences(fg_files, al_files, fg_pattern, alpha_pattern)
        written = exporters.write_exr_sequence(
            fg_files, al_files, out_dir, prefix,
            bit_depth=bit_depth, compression=compression, dwa_quality=dwa,
            stop_event=stop_event)
        result = {"files": written, "frames": len(written), "out_path": out_dir}
    # MP4 预览（导出页勾选时才出）：黑底合成，只看效果，不当正式输出。
    preview_mp4 = params.get("preview_mp4", False)
    if isinstance(preview_mp4, str):
        preview_mp4 = preview_mp4.lower() in ("1", "true", "yes")
    if preview_mp4:
        preview_path = os.path.join(out_dir, prefix + "_preview.mp4")
        exporters.export_mp4_preview(
            fg_pattern, alpha_pattern, preview_path, fps=fps,
            stop_event=stop_event)
        result["preview_mp4"] = preview_path
        result["files"] = result["files"] + [preview_path]
    return result


def _check_one_side(files, pattern, name):
    if not files:
        raise BridgeError(
            "EXPORT_NO_FRAMES",
            "没找到%s序列文件：%s（0 帧）" % (name, pattern))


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



