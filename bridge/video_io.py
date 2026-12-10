# -*- coding: utf-8 -*-
"""视频输入与抠像流水线：导入、解帧、SAM2 跟踪、MatAnyone2 抠像、ViTMatte 精修。

只管“视频进来、帧出来、mask/alpha 出去”。
不管导出怎么写文件（exporters.py / export_validation.py）、
不管任务怎么停（task_control.py）、不管日志（error_log.py）。"""
from __future__ import annotations

import json
import os
import subprocess

from common import (
    BridgeError, _as_float, _as_int, _expand_pattern, _pid_alive,
    _remove_quiet, log, module_dir, require_model, require_module,
)
from task_control import (
    _check_stop, _run_interruptible, _set_partial, run_runner,
)

def do_import_video(params):
    path = params.get("path", "")
    if not path or not os.path.isfile(path):
        raise BridgeError("FILE_NOT_FOUND", "找不到视频文件：%s" % path)
    # 优先用 ffprobe（快，不解码）；没有就用 OpenCV 兜底。
    info = None
    ffprobe_ran = False  # R14-1b：ffprobe 跑没跑过要记下来——跑过但读不
    # 出文件，和 ffprobe 根本不在，这是两回事，报错不能混成一句
    # “没有 ffprobe 也没有 OpenCV”。
    try:
        proc = subprocess.run(
            ["ffprobe", "-v", "quiet", "-print_format", "json",
             "-show_streams", "-show_format", path],
            capture_output=True, text=True, timeout=30)
        ffprobe_ran = True
        if proc.returncode == 0:
            data = json.loads(proc.stdout)
            stream = next(s for s in data["streams"] if s["codec_type"] == "video")
            num, den = stream["avg_frame_rate"].split("/")
            fps = float(num) / float(den) if float(den) else 0.0
            # 有些手机 VFR 视频 avg_frame_rate 是 0/0：fps 算出来是 0，
            # 后面不能拿它当“没有帧率”直接走 cv2（ffmpeg 明明在）。
            # fps 为 0 只表示“读不到帧率”，解帧时按帧号走，不走 -ss 秒数。
            info = {
                "path": path,
                "width": int(stream["width"]), "height": int(stream["height"]),
                "fps": fps,
                "duration": float(data["format"].get("duration", 0)),
                "frames": int(stream.get("nb_frames") or 0),
                "codec": stream.get("codec_name", ""),
            }
    except StopIteration:
        # R14-1：ffprobe 读到了文件，但里面没有视频流（只有音频的
        # 文件、或根本不是视频）。以前吞掉这个错去走 cv2 兜底：cv2
        # 在时打不开报 VIDEO_UNREADABLE 尚可，没装 cv2 时却报
        # NO_PROBE_TOOL——明明 ffmpeg 就在那儿，文件只是没画面。
        # 在这里直接讲清楚。
        raise BridgeError(
            "NO_VIDEO_STREAM",
            "这个文件里没有视频画面：%s\\n只有音频、或者根本不是视频文件。"
            "换个 MP4/MOV 再试。" % path)
    except (ValueError, KeyError, OSError, subprocess.SubprocessError):
        # KeyError：ffprobe 的 JSON 里缺 streams / width / avg_frame_rate
        # 这种字段——以前没抓，冒泡成含糊的 INTERNAL_ERROR，用户看不懂。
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
            if ffprobe_ran:
                # ffprobe 明明在，跑了也读不出——是文件本身坏了，
                # 不是缺工具，别让用户白去装一遍 ffmpeg。
                raise BridgeError(
                    "VIDEO_UNREADABLE",
                    "打不开这个视频：%s\n文件可能坏了，换个 MP4/MOV 再试。"
                    % path)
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
    帧文件夹放在视频旁边：<视频名>_frames，重复导入会覆盖重解。
    R14-7b：同时开两个 MatteBox 导同一个视频会抢同一个帧文件夹——
    一个在删旧帧、一个在写新帧，跟踪拿到的帧是混的。用锁文件互斥，
    锁里写 PID；进程死了留下的锁算陈旧锁，删掉接着导。"""
    stem = os.path.splitext(os.path.basename(path))[0]
    frame_dir = os.path.join(os.path.dirname(path) or ".", stem + "_frames")
    os.makedirs(frame_dir, exist_ok=True)
    lock = os.path.join(frame_dir, ".lock")
    try:
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    except FileExistsError:
        pid = 0
        try:
            with open(lock, "r") as lf:
                pid = int(lf.read().strip() or 0)
        except (OSError, ValueError):
            pass
        if _pid_alive(pid):
            raise BridgeError(
                "IMPORT_IN_PROGRESS",
                "另一个 MatteBox（进程 %d）正在导入这个视频，等它导完"
                "再试；如果那个进程已经没了，删掉 %s 再试。"
                % (pid, lock))
        try:
            os.remove(lock)
        except OSError:
            pass
        fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
    try:
        os.write(fd, str(os.getpid()).encode())
    except OSError:
        pass
    os.close(fd)
    _set_partial(video=path, frame_dir=frame_dir)
    try:
        return _extract_frames_inner(path, info, frame_dir, start_frame,
                                     end_frame, proxy)
    finally:
        try:
            os.remove(lock)
        except OSError:
            pass


def _extract_frames_inner(path, info, frame_dir, start_frame=0, end_frame=-1,
                          proxy="none"):
    # 重复导入会复用同一个帧文件夹：先清掉上次的 frame_*.png，
    # 否则这次范围更短（比如只取前 10 帧）时，旧的多余帧还留在里面，
    # 帧数数出来是错的，SAM2 还会去跟踪那些根本不存在的旧帧。
    # 只删纯数字帧号的文件（走 _expand_pattern）：用户放进去的
    # frame_0005_backup.png 这种不是解出来的帧，别替他删掉。
    import glob
    for old in _expand_pattern(os.path.join(frame_dir, "frame_%04d.png")):
        try:
            os.remove(old)
        except OSError:
            pass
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
    # 优先 ffmpeg（快，还能直接做代理缩放）；帧率是 0（VFR 读不到）时
    # -ss 算不出秒数，就不加 -ss，从头解、靠 -frames:v 截断。
    # R14-2：以前 fps=0 且 start_frame>0 时直接走 cv2 兜底，没装 cv2
    # 就报 NO_EXTRACT_TOOL，尽管 ffmpeg 明明在。现在 ffmpeg 自己用
    # select 按帧号跳（-vsync 0 别补帧），cv2 只在 ffmpeg 不在时才用。
    use_ffmpeg = True
    if use_ffmpeg:
        try:
            cmd = ["ffmpeg", "-y", "-v", "error"]
            vf = []
            if start_frame and info.get("fps"):
                cmd += ["-ss", str(start_frame / info["fps"])]
            elif start_frame:
                vf.append("select='gte(n\\,%d)'" % start_frame)
            cmd += ["-i", path]
            if proxy == "half":
                vf.append("scale=iw/2:ih/2")
            elif proxy == "quarter":
                vf.append("scale=iw/4:ih/4")
            if vf:
                cmd += ["-vf", ",".join(vf)]
            if start_frame and not info.get("fps"):
                cmd += ["-vsync", "0"]
            if count:
                cmd += ["-frames:v", str(count)]
            cmd += [pattern]
            _check_stop("解帧")
            try:
                proc = _run_interruptible(cmd, timeout=3600, label="解帧")
            except BridgeError:
                raise
            except FileNotFoundError:
                use_ffmpeg = False
                proc = None
            if proc is not None and proc.returncode != 0:
                err = (proc.stderr or "").strip()[-500:]
                hint = ""
                if len(path) > 200:
                    hint = ("\n路径特别长（%d 个字符）也可能导致这个问题："
                            "Windows 路径上限 260 个字符，试试把视频挪到"
                            "磁盘根目录下短路径再导入。" % len(path))
                raise BridgeError(
                    "VIDEO_EXTRACT_FAILED",
                    "解帧失败了：%s\n%s%s" % (path, err, hint))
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
            _check_stop("解帧")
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
    # R22：别用裸 glob 数帧——帧文件夹里混进 frame_0005_backup.png
    # 也会被 "frame_*.png" 数进去，导入页报的帧数就比实际多，
    # 和 R20 修 _expand_pattern 是同一个坑，这里漏了。
    # 走 _expand_pattern，只认纯数字帧号。
    files = _expand_pattern(os.path.join(frame_dir, "frame_%04d.png"))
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
    frame_idx = _as_int(params, "frame_idx", 0, 0, 10 ** 9, "起始帧号")
    _as_int(params, "obj_id", 1, 1, 10 ** 9, "目标编号")
    _as_float(params, "threshold", 0.0, -10.0, 10.0, "mask 阈值")
    # R13-1：打点帧超出范围在这里拦——以前直接进 runner，SAM2 在
    # add_new_points_or_box 里炸，报的是英文 traceback，用户看不懂。
    # 界面现在也会拦（粗选页 onTrackClicked），这里是最后一道。
    # R22：同上，别用裸 glob 数帧——混进来的备份文件会被多算一帧，
    # 打点帧的范围校验就松了（本来超范围的帧号也会放过去）。
    _frames = _expand_pattern(os.path.join(frame_dir, "frame_%04d.png"))
    if not _frames:
        raise BridgeError(
            "NO_FRAME_DIR",
            "帧文件夹里一帧都没有：%s\\n先在导入页重新导入一次视频。" % frame_dir)
    if frame_idx >= len(_frames):
        raise BridgeError(
            "PARAM_INVALID",
            "打点帧 %d 超出范围：这段片子解出来只有 %d 帧（0 到 %d）。"
            % (frame_idx, len(_frames), len(_frames) - 1))
    require_module("sam2")
    model, path = require_model(model_id)
    _set_partial(frame_dir=frame_dir, out_dir=params.get("out_dir", ""))
    payload = dict(params)
    payload["model_path"] = path
    payload["config"] = params.get("config", "")
    result = run_runner("sam2", payload)
    # 代理模式修掉（B6）：导入时若用了 1/2 或 1/4 代理，帧是半分辨率的，
    # SAM2 出的 mask 也是半分辨率的；直接拿去抠像，全分辨率视频 +
    # 半分辨率 mask 尺寸对不上。桥在这里把 mask 放大回原片尺寸
    #（最近邻，不模糊边缘），再交给抠像页。界面发 video_width /
    # video_height（导入时读到的原片尺寸）；没发就跳过，不猜。
    target_w = params.get("video_width")
    target_h = params.get("video_height")
    try:
        target_w = int(target_w) if target_w else 0
        target_h = int(target_h) if target_h else 0
    except (TypeError, ValueError):
        target_w = target_h = 0
    if target_w and target_h and result.get("masks"):
        try:
            from PIL import Image
            first = Image.open(result["masks"][0])
            if first.size != (target_w, target_h):
                log("mask 是 %s，原片是 %dx%d，放大回原片尺寸"
                    % (first.size, target_w, target_h))
                for mask_path in result["masks"]:
                    _check_stop("跟踪")
                    img = Image.open(mask_path)
                    if img.size != (target_w, target_h):
                        img.resize((target_w, target_h),
                                   Image.NEAREST).save(mask_path)
        except Exception as e:  # noqa: BLE001 - 放大失败不能静默出半尺寸 mask
            raise BridgeError("RUNNER_FAILED",
                              "mask 放大回原片尺寸失败了：%s\n"
                              "重新导入时选“原片”代理再跟踪。" % e)
    return result


def _matte_input_valid(tmp, expected_frames):
    """临时视频能不能用：ffprobe 数出来的帧数必须和帧文件夹里一样。
    只比 mtime 不够——上次拼到一半被停掉/被杀掉会留半截文件，
    mtime 比帧还新，以前会直接复用它，抠出来是坏片还不报错。
    读不出帧数就当不能用，重拼一段（慢几秒，好过出坏片）。"""
    try:
        proc = subprocess.run(
            ["ffprobe", "-v", "error", "-select_streams", "v:0",
             "-show_entries", "stream=nb_frames", "-of", "csv=p=0", tmp],
            capture_output=True, text=True, timeout=30)
        if proc.returncode != 0:
            return False
        return int(proc.stdout.strip()) == expected_frames
    except (OSError, ValueError, subprocess.SubprocessError):
        return False


def _synth_matte_input_video(frame_dir, video, fps):
    """导入截了范围时（R13-2），抠像不能直接喂原片视频：MatAnyone2
    要的是视频 + 视频第一帧的 mask，而 mask 是截取段第一帧的——
    直接喂原片，mask 对的是原片第 N 帧，抠出来全程错位还不报错。
    这里用解出来的帧拼一段临时视频（CRF 16，接近无损）喂给抠像，
    帧号和 mask 就对上了。帧没变过就不重拼（按最新帧的 mtime 判断，
    再加 ffprobe 帧数校验——半截文件 mtime 也比帧新，不能只信 mtime）。
    拼失败/被停掉时把半截临时视频删掉，别留给下次复用。
    """
    import glob
    stem = os.path.splitext(os.path.basename(video or "clip"))[0]
    tmp = os.path.join(os.path.dirname(frame_dir) or ".",
                       stem + "_matte_input.mp4")
    # R20：别用裸 glob 读 frame_*.png——混进 frame_0005_backup.png
    # 也会被数成一帧，ffprobe 校验的帧数就对不上，每次都重拼。
    # 走 _expand_pattern，只认纯数字帧号。
    frames = _expand_pattern(os.path.join(frame_dir, "frame_%04d.png"))
    if not frames:
        raise BridgeError(
            "NO_FRAME_DIR",
            "帧文件夹里一帧都没有：先在导入页重新导入一次视频。")
    try:
        fps_f = float(fps) if fps else 25.0
    except (TypeError, ValueError):
        fps_f = 25.0
    if fps_f <= 0:
        fps_f = 25.0
    try:
        newest = max(os.path.getmtime(f) for f in frames)
    except OSError:
        # 另一个 MatteBox 正在重导同一段视频、帧文件夹被改写：
        # 当旧的，复用已有的临时视频（和旧 mask 是一套的），别去读
        # 一半新一半旧的帧。
        newest = 0
    if os.path.isfile(tmp) and os.path.getmtime(tmp) >= newest:
        if _matte_input_valid(tmp, len(frames)):
            log("抠像输入是截取段：复用临时视频 %s" % tmp)
            return tmp
        log("抠像输入是截取段：旧临时视频帧数对不上，重拼一段 %s" % tmp)
    pattern = os.path.join(frame_dir, "frame_%04d.png")
    ffmpeg_err = ""
    try:
        # R14-3：yuv420p 要求宽高都是偶数，1919x1079 这种奇数边
        # 会直接报错；改 yuv444p（无色度抽样，奇数边也能编，画质
        # 还更好），反正是临时文件，大一点没关系。
        _check_stop("拼临时视频")
        proc = _run_interruptible(
            ["ffmpeg", "-y", "-v", "error", "-framerate", str(fps_f),
             "-i", pattern, "-c:v", "libx264", "-crf", "16",
             "-pix_fmt", "yuv444p", tmp],
            timeout=600, label="拼临时视频")
        if proc.returncode == 0 and os.path.isfile(tmp):
            log("抠像输入是截取段：已用解出的帧拼临时视频 %s" % tmp)
            return tmp
        ffmpeg_err = (proc.stderr or "").strip()[-500:]
    except BridgeError:
        # 停止要原样抛上去，别被下面当成“没 ffmpeg”走 OpenCV 兜底
        # 继续拼——用户都点了停止了，兜底也是白拼。
        # 半截临时视频要删掉：不删的话它 mtime 比帧新，下次会被复用。
        _remove_quiet(tmp)
        raise
    except FileNotFoundError:
        ffmpeg_err = "没找到 ffmpeg"
    # 没有 ffmpeg：OpenCV 兜底写一段 mp4v 编码的临时视频。
    # 兜底里任何一步失败，半截临时视频也要删掉，原因同上。
    try:
        import cv2
        first = cv2.imread(frames[0])
        if first is None:
            raise BridgeError("VIDEO_EXTRACT_FAILED",
                              "读不出第一帧，没法拼临时视频。")
        h, w = first.shape[:2]
        vw = cv2.VideoWriter(tmp, cv2.VideoWriter_fourcc(*"mp4v"),
                             fps_f, (w, h))
        if not vw.isOpened():
            raise BridgeError("VIDEO_EXTRACT_FAILED",
                              "写不出临时视频：%s" % tmp)
        for i, f in enumerate(frames):
            _check_stop("拼临时视频")
            img = cv2.imread(f)
            if img is None:
                # 读不出的帧不能悄悄跳过——少一帧后面全错位一帧，
                # 还不如直接报错让用户重导。
                vw.release()
                raise BridgeError(
                    "VIDEO_EXTRACT_FAILED",
                    "第 %d 帧读不出来，没法拼临时视频：%s\\n"
                    "先在导入页重新导入一次。" % (i, f))
            vw.write(img)
        vw.release()
        log("抠像输入是截取段：ffmpeg 不在，用 OpenCV 拼了临时视频 %s" % tmp)
        return tmp
    except BridgeError:
        # 兜底里读帧失败/被停掉：半截临时视频删掉，别留给下次复用。
        _remove_quiet(tmp)
        raise
    except ImportError:
        _remove_quiet(tmp)
        raise BridgeError(
            "NO_EXTRACT_TOOL",
            "导入截了范围，抠像要先拼一段临时视频，但没有 ffmpeg 也没有 "
            "OpenCV。%s\\n要么装 ffmpeg，要么回导入页选整段再跟踪。"
            % ffmpeg_err)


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
    # R13-2：导入截了范围（start_frame>0 或 end_frame>=0）时，抠像
    # 不能直接喂原片视频——mask 是截取段第一帧的，原片第一帧是另一帧。
    # 用解出的帧拼临时视频喂抠像；整段导入时仍用原片，不多一次转码。
    video = params.get("video", "")
    frame_dir = params.get("frame_dir", "")
    try:
        start_frame = int(params.get("start_frame") or 0)
        end_frame = int(params.get("end_frame")
                        if params.get("end_frame") is not None else -1)
    except (TypeError, ValueError):
        start_frame, end_frame = 0, -1
    if frame_dir and os.path.isdir(frame_dir) and (start_frame > 0 or end_frame >= 0):
        video = _synth_matte_input_video(frame_dir, video,
                                         params.get("fps") or 25)
    # 尺寸守门（B6 的后备）：mask 和视频第一帧尺寸必须一致，
    # 否则 MatAnyone2 轻则报错、重则错位出坏片。代理 mask 已在
    # sam2Track 里放大回原片尺寸，这里再拦一道，别让错配溜过去。
    # 截取段时用拼出来的临时视频比（它的第 0 帧就是截取段第 0 帧）。
    _check_mask_video_size(video, params.get("mask", ""))
    _set_partial(video=video, out_dir=params.get("out_dir", ""))
    payload = dict(params)
    payload["video"] = video
    payload["model_path"] = path
    payload["module"] = "matanyone2"
    return run_runner("matanyone2", payload)


def _check_mask_video_size(video, mask):
    """mask 尺寸 vs 视频第一帧尺寸：不一样就报错，别硬跑。"""
    if not video or not mask:
        return
    try:
        from PIL import Image
        mw, mh = Image.open(mask).size
    except Exception:
        return  # mask 读不出来由 runner 去报，这里不抢
    vw = vh = 0
    try:
        import tempfile
        tmp = os.path.join(tempfile.gettempdir(), "mattebox_size_check.png")
        proc = subprocess.run(
            ["ffmpeg", "-y", "-v", "error", "-i", video,
             "-frames:v", "1", tmp],
            capture_output=True, text=True, timeout=60)
        if proc.returncode == 0 and os.path.isfile(tmp):
            from PIL import Image as _Image
            vw, vh = _Image.open(tmp).size
    except (OSError, subprocess.SubprocessError):
        pass
    if vw and vh and (mw, mh) != (vw, vh):
        raise BridgeError(
            "MASK_VIDEO_SIZE_MISMATCH",
            "mask 是 %dx%d，视频是 %dx%d，尺寸对不上，不能抠。\n"
            "一般是导入时用了代理模式：重新导入时选“原片”再跟踪，"
            "或者检查第一帧 mask 是不是别的视频的。" % (mw, mh, vw, vh))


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
    _set_partial(out_dir=params.get("out_dir", ""))
    payload = dict(params)
    payload["model_path"] = path
    return run_runner("vitmatte", payload)


