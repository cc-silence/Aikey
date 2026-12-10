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
  vitmatteRefine / applyRefined / export / downloadModel / getDownloadStatus /
  pauseDownload / cancelDownload / stopTask / getErrorLog
  TODO(Phase 2)：批量队列、多目标并行抠像、LTX Alpha-Gen。

停止（CC 2026-12-10 决定，加真实的“停止”按钮）：
  长任务（importVideo / sam2Track / matanyone2Matte / vitmatteRefine /
  applyRefined / export）在工作线程里跑，主循环继续读 stdin，
  所以 stopTask 请求能在任务跑着的时候进来——以前长任务直接在主
  循环里跑，stop 请求排在 stdin 里要等 60 分钟才轮到，根本停不了。
  stopTask 会：置停止标志、杀正在跑的 runner/ffmpeg 子进程、等工作
  线程收尾（最多 10 秒），再回包。被停的任务回 TASK_STOPPED，
  不算成功；半成品文件留在原地，但回包里写清“不完整，不能当正式
  结果用”，界面也不会把它当完成来显示。
"""
from __future__ import annotations

import atexit
import errno
import json
import os
import signal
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
     "remark": "先看效果：max-size 720，warmup 5",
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
    if not model_supported(model):
        # B19：MEMatte / BiRefNet / EfficientTAM / SAM3 这些在 Phase 1
        # 的 runner 里跑不了——别等进了 runner 才报“不认识这个权重文件”，
        # 在这里就讲清楚，界面下拉里也不列它们。
        raise BridgeError(
            "MODEL_UNSUPPORTED",
            "模型 %s 在 Phase 1 里还跑不了：%s\n"
            "请换同模块里推荐的模型（下拉里只列能跑的）。"
            % (model["name"], model["remark"]))
    path = model_path(model)
    if not os.path.isfile(path):
        raise BridgeError(
            "MODEL_NOT_INSTALLED",
            "模型 %s 没下载：models/%s/%s 不存在。\n"
            "打开模型管理，下载 %s（%s）再试；也可以只拷这个文件过来。" % (
                model["name"], model["module"], model["file"],
                model["name"], model["remark"]))
    # R14-6：文件在不等于文件对——手动拷错了（下了个 404 网页、
    # 下到一半的空文件），以前要等进了 runner 加载权重才炸，
    # 报的是 torch 的英文错。先闻一下文件头：权重是 ZIP（PK 开头）
    # 或 pickle（\x80 开头）或 safetensors（数字长度 + JSON），
    # 网页一定是 < 开头，空文件什么都没有。
    try:
        with open(path, "rb") as f:
            head = f.read(64)
    except OSError:
        head = None
    if head is not None:
        if len(head) == 0:
            raise BridgeError(
                "MODEL_CORRUPT",
                "模型文件是空的：%s\n删掉它，在模型管理里重新下载。" % path)
        stripped = head.lstrip()
        if stripped[:1] == b"<" or b"<html" in head.lower() \
                or b"<!doctype" in head.lower():
            raise BridgeError(
                "MODEL_CORRUPT",
                "模型文件 %s 看起来是个网页，不是权重（可能是下载时"
                "链接错了，下回来个 404 页面）。\n删掉它，在模型管理"
                "里重新下载；手动拷的话，去核对一下文件头是不是 PK "
                "或 \x80 开头。" % path)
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


_emit_lock = threading.Lock()
_current_runner = None  # 正在跑的 runner 子进程（关桥时要一起杀掉，别留孤儿占 GPU）
_current_runner_lock = threading.Lock()

# ---- 停止任务的状态（stopTask 用）----
# 长任务在工作线程里跑，_current_task 是当前那一个任务的记录：
#   id：原请求的 id；method：方法名；thread：工作线程；
#   stop_event：停止标志（工作线程里的各步轮询它）；
#   finished：工作线程结束时置位；partial：半成品信息（写了几帧、
#   在哪个目录），停了之后回给界面，写清“不完整”。
_task_lock = threading.Lock()
_current_task = None
_current_proc = None  # 正在跑的任意长任务子进程（runner / ffmpeg）
_current_proc_lock = threading.Lock()
LONG_METHODS = {"importVideo", "sam2Track", "matanyone2Matte",
                "vitmatteRefine", "applyRefined", "export"}


def _stop_requested():
    with _task_lock:
        task = _current_task
        return task is not None and task["stop_event"].is_set()


def _set_partial(**kwargs):
    """工作线程更新半成品信息（写了几帧、在哪），停了之后回给界面。"""
    with _task_lock:
        task = _current_task
        if task is not None:
            task["partial"].update(kwargs)


def _task_partial_snapshot():
    with _task_lock:
        task = _current_task
        return dict(task["partial"]) if task is not None else {}


def _check_stop(label="任务"):
    """各步轮询：用户点了停止就抛 TASK_STOPPED，别继续往下写。"""
    if _stop_requested():
        raise BridgeError(
            "TASK_STOPPED",
            "已停止：%s被用户停掉了，未完成的部分不算成功。\n"
            "之前写出的文件还在原地，但不完整，不能当正式结果用；"
            "想继续就重新点开始跑一遍。" % label)


def _register_proc(proc):
    with _current_proc_lock:
        global _current_proc
        _current_proc = proc


def _unregister_proc(proc):
    with _current_proc_lock:
        global _current_proc
        if _current_proc is proc:
            _current_proc = None


def _kill_current_proc():
    """杀正在跑的长任务子进程：先 terminate，等 3 秒，不死再 kill。"""
    with _current_proc_lock:
        proc = _current_proc
    if proc is not None and proc.poll() is None:
        try:
            proc.terminate()
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=3)
        except Exception:
            pass


def _run_interruptible(cmd, timeout=3600, label="任务"):
    """跑一个 ffmpeg 之类的长命令，能被停止打断。
    以前 subprocess.run 一跑就是几十分钟，停按钮按了也没用。
    返回 CompletedProcess；被停时抛 TASK_STOPPED。"""
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE,
                            stderr=subprocess.PIPE, text=True)
    _register_proc(proc)
    try:
        import time
        waited = 0.0
        while True:
            try:
                out, err = proc.communicate(timeout=0.2)
                return subprocess.CompletedProcess(cmd, proc.returncode, out, err)
            except subprocess.TimeoutExpired:
                waited += 0.2
                if _stop_requested():
                    _kill_current_proc()
                    raise BridgeError(
                        "TASK_STOPPED",
                        "已停止：%s被用户停掉了，未完成的部分不算成功。" % label)
                if waited >= timeout:
                    _kill_current_proc()
                    raise BridgeError(
                        "RUNNER_FAILED",
                        "%s跑了 %d 秒还没完，已停掉。" % (label, timeout))
    finally:
        _unregister_proc(proc)


# ---- 按窗口分的错误日志（CC 2026-12-10 决定）----
# 每个窗口一个文件：logs/<窗口>.log，只记出错的（error/失败），
# 成功的 info 不记。桥和 runner 的错按调它的窗口归类：
# 界面发请求时带 params["window"]（如“抠像”），桥按它分文件。
# C++ 界面也往同一个文件里记自己那边的本地校验错，格式一样。
LOG_DIR = os.path.join(APP_DIR, "logs")
LOG_MAX_BYTES = 1024 * 1024  # 单个窗口的日志超过 1MB 就截到最后 1000 行
LOG_MAX_LINES = 1000
_log_lock = threading.Lock()
_WINDOW_FILE_SAFE = set('/\\:*?"<>|')


def _log_error(window, method, code, message):
    """记一条出错日志。window 为空时归到“桥”下面。
    文件超过 1MB 时截到最后 1000 行，免得跑得久的任务把日志目录
    撑满（R20：日志目录满了）。截断是写临时文件再换名，换名是原子的；
    但 C++ 界面也往同一个文件里追加，换名那一瞬间它可能追加到旧文件
    上丢一行——丢的是日志行，不是业务数据，可以接受。"""
    name = (window or "桥").strip() or "桥"
    name = "".join(c if c not in _WINDOW_FILE_SAFE else "_" for c in name)
    path = os.path.join(LOG_DIR, name + ".log")
    try:
        with _log_lock:
            os.makedirs(LOG_DIR, exist_ok=True)
            import datetime
            ts = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
            flat = "；".join(str(message).splitlines()).strip()
            line = ("[%s] [%s] [%s] 错码=%s | 原因=%s\n"
                    % (ts, name, method, code, flat))
            if (os.path.isfile(path)
                    and os.path.getsize(path) > LOG_MAX_BYTES):
                with open(path, "r", encoding="utf-8", errors="replace") as f:
                    kept = f.readlines()[-LOG_MAX_LINES:]
                tmp = path + ".tmp"
                with open(tmp, "w", encoding="utf-8") as f:
                    f.writelines(kept)
                os.replace(tmp, path)
            with open(path, "a", encoding="utf-8") as f:
                f.write(line)
    except OSError:
        pass  # 日志写不进去不能把正事也拦下来


def _log_error_lines(window):
    name = (window or "桥").strip() or "桥"
    name = "".join(c if c not in _WINDOW_FILE_SAFE else "_" for c in name)
    path = os.path.join(LOG_DIR, name + ".log")
    try:
        with open(path, "r", encoding="utf-8") as f:
            return [ln.rstrip("\n") for ln in f if ln.strip()]
    except OSError:
        return []


def _kill_current_runner():
    """桥退出/被杀时，把正在跑的 runner 也杀掉：以前只杀桥进程，
    runner（torch/ffmpeg，最长 1 小时）会留下来继续占显存、继续写文件。"""
    with _current_runner_lock:
        proc = _current_runner
    if proc is not None and proc.poll() is None:
        try:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
        except Exception:
            pass
    _kill_current_proc()


def _on_signal(signum, frame):  # noqa: ARG001
    _kill_current_runner()
    sys.exit(0)


try:
    signal.signal(signal.SIGTERM, _on_signal)
    signal.signal(signal.SIGINT, _on_signal)
except (ValueError, OSError, AttributeError):
    pass
atexit.register(_kill_current_runner)


def run_runner(module, payload):
    """调 modules/<module>/runner.py 子进程，传 JSON，收 JSON。
    runner 说 ok:true 也要验：fg/alpha/mask 列表是空的就等于没跑成，
    不能当成功回给界面。
    用 Popen 流式读输出：runner 在 stderr 打的 "PROGRESS <已跑> <总数> <任务>"
    会实时转成 taskProgress 事件发给界面（进度条不再全程 0% 跑完跳 100%）；
    stdout 里非 JSON 的行（库打的进度条之类）直接忽略，只取最后一行 JSON
    当结果——以前 subprocess.run + splitlines()[-1] 遇到库往 stdout 打
    进度条时，最后一行可能不是 JSON，会误报 RUNNER_BAD_OUTPUT。"""
    runner = os.path.join(module_dir(module), "runner.py")
    # R14-8：桥被任务管理器杀掉时，正在跑的 runner 成了孤儿，还在
    # 往同一个输出目录写文件；用户重开软件再跑，两个 runner 交错
    # 写同一批 mask/fg/alpha，拼出来是坏片。每个 runner 在输出目录
    # 留 .runner.pid：上一个还活着就拦下来讲清楚，死了的算陈旧锁，
    # 直接覆盖接着跑。
    pid_dir = payload.get("out_dir") or os.path.dirname(
        payload.get("out", "")) or "."
    pid_file = os.path.join(pid_dir, ".runner.pid")
    try:
        os.makedirs(pid_dir, exist_ok=True)
        if os.path.isfile(pid_file):
            pid = 0
            try:
                with open(pid_file, "r") as pf:
                    pid = int(pf.read().strip() or 0)
            except (OSError, ValueError):
                pid = 0
            if not _pid_alive(pid):
                pid = 0  # 进程没了，陈旧锁，覆盖它接着跑
            if pid:
                raise BridgeError(
                    "RUNNER_STILL_RUNNING",
                    "上一次的 %s 还在跑（进程 %d），先等它跑完，或者去"
                    "任务管理器里结束那个 python 进程；如果它其实已经"
                    "没了，删掉 %s 再试。" % (module, pid, pid_file))
    except BridgeError:
        raise
    except OSError:
        pass  # 锁文件写不进去不拦任务，runner 自己还会再报错
    global _current_runner
    proc = subprocess.Popen(
        [sys.executable, runner],
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
        stderr=subprocess.PIPE, text=True)
    _register_proc(proc)
    try:
        with open(pid_file, "w") as pf:
            pf.write(str(proc.pid))
    except OSError:
        pass
    with _current_runner_lock:
        _current_runner = proc
    stdout_lines = []
    stderr_tail = []

    def _drain(stream, is_stderr):
        for line in stream:
            if is_stderr:
                stderr_tail.append(line)
                if len(stderr_tail) > 200:
                    del stderr_tail[:-200]
                # runner 进度：stderr 打 "PROGRESS 12 240 sam2" 这种行，
                # 桥实时转成事件；库自己的日志行不转发，别刷爆界面。
                if line.startswith("PROGRESS "):
                    parts = line.split()
                    try:
                        done = int(parts[1])
                        total = int(parts[2])
                        task = parts[3] if len(parts) > 3 else module
                        _emit({"event": "taskProgress", "data": {
                            "task": task, "frame": done, "total": total,
                            "percent": round(done / total * 100, 1) if total else 0,
                        }})
                    except (ValueError, IndexError):
                        pass
            else:
                stdout_lines.append(line)
                # R11-4：stderr 只留最后 200 行，stdout 却全留着——
                # 库往 stdout 打几个小时日志会把内存吃光。
                # 结果 JSON 是 runner 最后打的那行，只留最后 500 行
                # 完全够找它（倒序找第一个能解析的 JSON 行）。
                if len(stdout_lines) > 500:
                    del stdout_lines[:-500]

    try:
        try:
            proc.stdin.write(json.dumps(payload))
            proc.stdin.close()
        except BrokenPipeError:
            # R11-5：runner 启动就炸了（比如没装 torch，import 就报错），
            # stdin 已经断了——别在这里报含糊的 Broken pipe，
            # 让下面按 returncode 走，把 runner 的 stderr 原样报给用户。
            pass
        t_out = threading.Thread(target=_drain, args=(proc.stdout, False), daemon=True)
        t_err = threading.Thread(target=_drain, args=(proc.stderr, True), daemon=True)
        t_out.start()
        t_err.start()
        try:
            # 轮询等 runner：一次只等 0.2 秒，中间看停止标志。
            # 以前 proc.wait(timeout=3600) 一等就是 1 小时，停按钮
            # 按了也得等它自己跑完，根本停不了。
            import time
            waited = 0.0
            while True:
                try:
                    proc.wait(timeout=0.2)
                    break
                except subprocess.TimeoutExpired:
                    waited += 0.2
                    if _stop_requested():
                        _kill_current_proc()
                        _set_partial(runner=module, stopped=True)
                        raise BridgeError(
                            "TASK_STOPPED",
                            "已停止：%s被用户停掉了。\n"
                            "runner 进程已杀掉，之前写出的文件还在输出目录里，"
                            "但不完整，不能当正式结果用；想继续就重新点开始。"
                            % module)
                    if waited >= 3600:
                        proc.kill()
                        raise BridgeError("RUNNER_FAILED",
                                          "模块 %s 跑了 1 小时还没完，已停掉。\n"
                                          "换个小一点的 max-size 或切短一点再试。" % module)
        except BridgeError:
            # 停止时 drain 线程还在读已死的管道：先等它们收尾，
            # 再把 TASK_STOPPED 原样抛上去，别被 finally 盖掉。
            t_out.join(timeout=5)
            t_err.join(timeout=5)
            raise
        t_out.join(timeout=5)
        t_err.join(timeout=5)
    finally:
        _unregister_proc(proc)
        with _current_runner_lock:
            if _current_runner is proc:
                _current_runner = None
        # R14-8：runner 跑完（成功/失败/超时都算）就把 pid 锁清掉，
        # 不然下次跑会被自己的旧锁拦住。
        try:
            if os.path.isfile(pid_file):
                with open(pid_file, "r") as pf:
                    if int(pf.read().strip() or 0) == proc.pid:
                        os.remove(pid_file)
        except (OSError, ValueError):
            pass
    if proc.returncode != 0:
        err = "".join(stderr_tail).strip()[-800:] or "".join(stdout_lines).strip()[-800:]
        raise BridgeError("RUNNER_FAILED",
                          "模块 %s 跑失败了：\n%s" % (module, err or "没有报错信息"))
    result = None
    for line in reversed(stdout_lines):
        line = line.strip()
        if not line:
            continue
        try:
            result = json.loads(line)
            break
        except ValueError:
            continue  # 不是 JSON 的行（库打的日志）直接跳过，别误报
    if not isinstance(result, dict):
        raise BridgeError("RUNNER_BAD_OUTPUT",
                          "模块 %s 的输出不是合法 JSON，请看日志。" % module)
    if result.get("ok") is False:
        # runner 明确说失败了（即使退出码是 0）：别包一层 ok:true 回给界面，
        # 否则界面会当成功处理，后面全是错的。
        raise BridgeError(
            "RUNNER_FAILED",
            "模块 %s 报错了：\n%s" % (module, result.get("error") or result))
    if result.get("ok") is True:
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


# B19：这个模块的 runner 实际能跑的权重（下拉里只列这些，跑不了的
# 别放进下拉让用户下完才报错）。ViTMatte runner 只认两个 DIS .pth
#（见 modules/vitmatte/runner.py 的 _PTH_TO_CONFIG）；SAM2 runner
# 拦 EfficientTAM/SAM3；RVM 是 Phase 2 未接通。
_RUNNABLE_FILES = {
    "vitmatte": {"vitmatte_s_dis.pth", "vitmatte_b_dis.pth"},
}


def model_supported(model):
    """这个模型在 Phase 1 里能不能跑（不只是能不能下）。"""
    if model["module"] == "vitmatte":
        return model["file"].lower() in _RUNNABLE_FILES["vitmatte"]
    if model["module"] == "sam2":
        return "efficienttam" not in model["id"] and "sam3" not in model["id"]
    if model["module"] == "rvm":
        return False
    if model["id"] == "videomama":
        return False
    return True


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
            "supported": model_supported(model),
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


def _pid_alive(pid):
    """pid 对应的进程还活着吗（锁文件/ pid 文件里读出来的）？"""
    if not pid:
        return False
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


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
    import glob
    files = sorted(glob.glob(os.path.join(glob.escape(frame_dir), "frame_*.png")))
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
    import glob
    _frames = sorted(glob.glob(os.path.join(glob.escape(frame_dir), "frame_*.png")))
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


def _remove_quiet(path):
    """删一个文件，删不掉就算了（别让清理失败盖掉真正的错）。"""
    try:
        if path and os.path.isfile(path):
            os.remove(path)
    except OSError:
        pass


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


def _expand_pattern(pattern):
    """把 fg_%04d.png 这种通配符展开成排好序的文件列表。
    只认纯数字帧号的文件：R20——帧文件夹里混进一个
    frame_0005_backup.png，`frame_*.png` 也会把它匹配进来，
    多算一帧，导出报帧数对不上。%04d 还原成“纯数字”的正则再过一遍，
    位数不限（MatAnyone2 输出也可能是 5 位数）。"""
    import glob
    import re
    if "%" in pattern:
        # R14-4：目录部分先 escape——视频名里有 [ ] * ? 时，
        # glob 会把它们当通配符，文件明明在却一个都找不回来。
        # 只 escape 目录，文件名里的 %04d 还是要换成 *。
        d, f = os.path.split(pattern)
        glob_pattern = os.path.join(
            glob.escape(d), re.sub(r"%\d*d", "*", f))
        files = sorted(glob.glob(glob_pattern))
        # 注意：re.sub 的替换串里 \d 会报 bad escape，必须用函数替换，
        # 返回值才按原样用。
        name_re = re.compile(
            "^" + re.sub(r"%\d*d", lambda m: r"\d+", re.escape(f)) + "$")
        files = [p for p in files
                 if name_re.match(os.path.basename(p))]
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
    with _task_lock:
        _task = _current_task
        stop_event = _task["stop_event"] if _task is not None else None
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
    # 多线程都会调（下载回调 + runner 进度转发）：加锁，别让两行 JSON
    # 交错写坏一行，界面解析不到就丢事件。
    with _emit_lock:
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
        # B10：以前说“批了之后 hf auth login 登录一次再回来下载”——
        # 是假承诺。下载器是 urllib 裸请求，没有任何 Authorization /
        # token 逻辑，批了权限也照样 401，只能手动下载。
        raise BridgeError(
            "MODEL_GATED",
            "模型 %s 是门控模型，应用内下不了：要先在 Hugging Face 申请权限，"
            "批了之后手动去仓库页面下载 %s，放到 models/%s/ 里。\n"
            "应用内下载不支持登录/token，别在这里等。" % (
                model["name"], model["file"], model["module"]))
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


def do_stop_task(params):
    """停掉当前正在跑的长任务（stopTask）。
    界面上的“停止”按钮调它。流程：置停止标志 → 杀 runner/ffmpeg
    子进程 → 等工作线程收尾（最多 10 秒）。
    - 没任务在跑：不算错，回 stopped:false + state:idle，界面直接提示。
    - 任务已经跑完了：回 state:finished，不用停。
    - 10 秒还没停下来：回 stopped:false + state:stopping，别假装停了；
      界面收到这个也要解开导航（见 C++ 侧的 failsafe），任务自己跑完
      之后回包会被客户端丢掉（m_timedOutId）。
    下载不在这里停：下载是后台线程，有自己的 cancelDownload。"""
    with _task_lock:
        task = _current_task
    if task is None:
        return {"stopped": False, "state": "idle", "task": None,
                "message": "当前没有正在跑的任务，不用停。"}
    if task["finished"].is_set():
        return {"stopped": False, "state": "finished",
                "task": task["method"],
                "message": "任务已经跑完了，不用停。"}
    task["stop_event"].set()
    _kill_current_proc()
    task["thread"].join(timeout=10)
    partial = dict(task["partial"])
    if task["thread"].is_alive():
        return {"stopped": False, "state": "stopping",
                "task": task["method"], "partial": partial,
                "message": "已发停止信号，但任务 10 秒内还没停下来："
                "runner 可能正在写一个大文件。导航已解开，任务跑完"
                "之后不用管它；半成品在 %s 里，不完整，别当正式结果用。"
                % (partial.get("out_dir") or partial.get("frame_dir")
                   or "输出目录")}
    out = partial.get("out_dir") or partial.get("frame_dir") or ""
    msg = "已停止：%s没跑完。" % task["method"]
    if out:
        msg += "之前写出的文件还在 %s 里，但不完整，不能当正式结果用；" % out
    msg += "想继续就重新点开始跑一遍。"
    return {"stopped": True, "state": "stopped", "task": task["method"],
            "partial": partial, "message": msg}


def do_get_error_log(params):
    """读某个窗口的出错日志（给界面导出用，也给测试用）。
    只回这个窗口的、出错的那些行，不回别的窗口、不回 info。
    文件在但读不出来（被别的程序占住了）时回 unreadable:true，
    别回 count:0 让人以为没出过错——C++ 侧同理。"""
    window = params.get("window", "")
    lines = _log_error_lines(window)
    name = (window or "桥").strip() or "桥"
    name = "".join(c if c not in _WINDOW_FILE_SAFE else "_" for c in name)
    path = os.path.join(LOG_DIR, name + ".log")
    # 空文件不是“打不开”：文件在、能打开、没行 = 这个窗口真没出过错。
    # 以前只要文件在就报 unreadable，空日志导出会说“打不开”，是错的。
    # 只有打开真的失败（权限、被占住）才报 unreadable；文件正好在
    # 两次检查之间被删掉不算打不开（FileNotFoundError 单独排除）。
    unreadable = False
    if not lines and os.path.isfile(path):
        try:
            with open(path, "r", encoding="utf-8") as f:
                f.read(1)
        except FileNotFoundError:
            unreadable = False
        except OSError:
            unreadable = True
    return {"window": window or "桥", "lines": lines, "count": len(lines),
            "unreadable": unreadable}


def _run_task(req_id, method, fn, params, task):
    """长任务的工作线程：跑完/失败/被停都回包，然后清掉 _current_task。
    主循环继续读 stdin，stopTask 才能在任务跑着的时候进来。"""
    global _current_task
    try:
        result = fn(params)
        _emit({"id": req_id, "ok": True, "result": result})
    except BridgeError as e:
        _log_error(params.get("window"), method, e.code, e.message)
        payload = {"code": e.code, "message": e.message}
        if e.code == "TASK_STOPPED":
            payload["partial"] = dict(task["partial"])
        _emit({"id": req_id, "ok": False, "error": payload})
    except OSError as e:
        if e.errno == errno.ENOSPC:
            _log_error(params.get("window"), method, "DISK_FULL", str(e))
            _emit({"id": req_id, "ok": False, "error": {
                "code": "DISK_FULL",
                "message": "磁盘满了，写不进去了：%s\n"
                "腾点地方再试（解帧、导出都要几百 MB 到几 GB）。" % e}})
        elif e.errno == errno.EACCES:
            # R20：输出目录只读/没写入权限，以前报含糊的 INTERNAL_ERROR。
            _log_error(params.get("window"), method, "NO_WRITE_PERMISSION",
                       str(e))
            _emit({"id": req_id, "ok": False, "error": {
                "code": "NO_WRITE_PERMISSION",
                "message": "没有写入权限，写不进去：%s\n"
                "换个能写的地方（比如换个输出目录），或者右键文件夹看"
                "一下是不是只读/被别的程序占住了。" % e}})
        else:
            log("method %s failed: %r" % (method, e))
            _log_error(params.get("window"), method, "INTERNAL_ERROR", str(e))
            _emit({"id": req_id, "ok": False, "error": {
                "code": "INTERNAL_ERROR",
                "message": "内部错误：%s（看桥日志）" % e}})
    except Exception as e:  # noqa: BLE001 - 桥不能因为一个请求崩掉
        log("method %s failed: %r" % (method, e))
        _log_error(params.get("window"), method, "INTERNAL_ERROR", str(e))
        _emit({"id": req_id, "ok": False, "error": {
            "code": "INTERNAL_ERROR",
            "message": "内部错误：%s（看桥日志）" % e}})
    finally:
        task["finished"].set()
        with _task_lock:
            if _current_task is task:
                _current_task = None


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
    "applyRefined": do_apply_refined,
    "export": do_export,
    "downloadModel": do_download_model,
    "getDownloadStatus": do_get_download_status,
    "pauseDownload": do_pause_download,
    "cancelDownload": do_cancel_download,
    "stopTask": do_stop_task,
    "getErrorLog": do_get_error_log,
}


def main():
    # 给 _current_task 赋值会让它变成 main() 的局部变量（不加 global
    # 会在读的那一行报 UnboundLocalError，桥一接长任务就崩）。
    global _current_task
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
        if method in LONG_METHODS:
            # 长任务放工作线程跑，主循环继续读 stdin，stopTask 才能进来。
            # 以前长任务直接在主循环里跑，stop 请求排在 stdin 里要等
            # 任务自己跑完（最长 1 小时）才轮到，停止按钮等于摆设。
            with _task_lock:
                cur = _current_task
                if cur is not None and not cur["finished"].is_set():
                    _emit({"id": req_id, "ok": False, "error": {
                        "code": "TASK_ALREADY_RUNNING",
                        "message": "已经有一个任务在跑（%s），等它跑完"
                        "或者点“停止”再开始。" % cur["method"]}})
                    continue
            task = {"id": req_id, "method": method, "thread": None,
                    "stop_event": threading.Event(),
                    "finished": threading.Event(), "partial": {}}
            thread = threading.Thread(
                target=_run_task, args=(req_id, method, fn, params, task),
                daemon=True)
            task["thread"] = thread
            with _task_lock:
                _current_task = task
            thread.start()
            continue
        try:
            result = fn(params)
            _emit({"id": req_id, "ok": True, "result": result})
        except BridgeError as e:
            _log_error(params.get("window"), method, e.code, e.message)
            _emit({"id": req_id, "ok": False,
                   "error": {"code": e.code, "message": e.message}})
        except OSError as e:
            # R14-5：磁盘满了是最常见的 OSError——别让它变成含糊的
            # INTERNAL_ERROR。导出、解帧、下载校验都可能在这里炸，
            # 一个地方拦，全都讲清楚。
            if e.errno == errno.ENOSPC:
                _log_error(params.get("window"), method, "DISK_FULL", str(e))
                _emit({"id": req_id, "ok": False, "error": {
                    "code": "DISK_FULL",
                    "message": "磁盘满了，写不进去了：%s\n"
                    "腾点地方再试（解帧、导出都要几百 MB 到几 GB）。"
                    % e}})
            elif e.errno == errno.EACCES:
                # R20：没写入权限，和上面长任务里的处理一样，别报 INTERNAL_ERROR。
                _log_error(params.get("window"), method,
                           "NO_WRITE_PERMISSION", str(e))
                _emit({"id": req_id, "ok": False, "error": {
                    "code": "NO_WRITE_PERMISSION",
                    "message": "没有写入权限，写不进去：%s\n"
                    "换个能写的地方，或者右键文件夹看一下是不是只读/"
                    "被别的程序占住了。" % e}})
            else:
                log("method %s failed: %r" % (method, e))
                _log_error(params.get("window"), method,
                           "INTERNAL_ERROR", str(e))
                _emit({"id": req_id, "ok": False, "error": {
                    "code": "INTERNAL_ERROR",
                    "message": "内部错误：%s（看桥日志）" % e}})
        except Exception as e:  # noqa: BLE001 - 桥不能因为一个请求崩掉
            log("method %s failed: %r" % (method, e))
            _log_error(params.get("window"), method, "INTERNAL_ERROR", str(e))
            _emit({"id": req_id, "ok": False, "error": {
                "code": "INTERNAL_ERROR",
                "message": "内部错误：%s（看桥日志）" % e}})
    log("MatteBox bridge exiting (stdin closed)")


if __name__ == "__main__":
    main()
