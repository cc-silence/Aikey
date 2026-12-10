# -*- coding: utf-8 -*-
"""模型下载器：断点续传 + 并行 + 国外直链失败自动换国内镜像 + SHA256 校验。

只用标准库（urllib / threading / hashlib），不依赖第三方下载库，
这样 core/ 小内核在联网电脑上也能直接跑下载，不用先装一堆包。

行为：
  - 每个模型一个任务，可同时跑多个（默认并行 3，1-5 可调）。
  - 先试 url（国外直链），HTTP 失败或超时就换 mirror_url 再试一次。
  - 支持 Range 断点续传：已有 .part 文件就从断点接着下。
  - 下完先校验 SHA256（目录里有值才校验，没有就跳过并在状态里写明）。
  - 校验通过才把 .part 改名成正式文件；失败就删掉 .part，等用户重试。
  - 进度通过回调上报：downloaded_bytes / total_bytes / bytes_per_second，
    桥把这些转成 NDJSON 事件发给 C++ 界面画进度条。
"""
from __future__ import annotations

import errno
import hashlib
import os
import threading
import time
import urllib.error
import urllib.request

CHUNK = 1024 * 256  # 256 KiB 一块


class DownloadError(Exception):
    """下载失败，message 已经是给用户看的人话（桥原样透传）。"""


class DownloadTask:
    """单个模型的下载任务。"""

    def __init__(self, model, dest_dir, on_progress=None, on_done=None):
        self.model = model
        self.dest_dir = dest_dir
        self.dest = os.path.join(dest_dir, model["file"])
        self.part = self.dest + ".part"
        self.on_progress = on_progress  # fn(task) 回调
        self.on_done = on_done  # fn(task) 任务结束（成功/失败/取消）时回调
        self.status = "queued"  # queued/downloading/paused/done/error/cancelled
        self.downloaded = 0
        # R23：size_mb 是十进制 MB（目录里写的值就是这么来的：
        # 实测 sam2.1_hiera_tiny.pt 是 156,008,466 字节 ≈ 156.0 MB，
        # large 是 898,083,611 字节 ≈ 898.1 MB，matanyone2.pth 是
        # 141,429,115 字节 ≈ 141.4 MB）。以前按 1024*1024 当 MiB
        # 算，预期值比真实文件大 4.6%，B11 收紧到 2% 容差之后，
        # 每个下完的模型都会被当成“大小不对”删掉重下——下载功能
        # 实际是坏的，只是测试里 size_mb 是按 MiB 造的假数据，
        # 才一直没露馅。这里改成 1000*1000，回归测试用真实字节数钉住。
        self.total = model.get("size_mb") * 1000 * 1000 if model.get("size_mb") else 0
        self.speed_bps = 0.0
        self.error = ""
        self._stop = threading.Event()
        self._pause = threading.Event()
        self._thread = None
        self._gen = 0  # B12：取消时 +1，写循环认到代数变了就停——
        # 旧线程可能还卡在 resp.read()（socket 超时 60 秒），
        # 立刻重下会起新线程写同一个 .part，两个线程交错写坏文件。
        self.sha256_verified = False  # 下完且有 SHA256 对上才 True

    def start(self):
        self._stop.clear()
        self._pause.clear()
        self._gen += 1
        self._thread = threading.Thread(target=self._run, daemon=True,
                                        name="download-" + self.model["id"])
        self._thread.start()

    def pause(self):
        self._pause.set()
        if self.status in ("downloading", "queued"):
            self.status = "paused"

    def resume(self):
        # 注意：暂停时下载线程还在 pause 循环里等着，只清标志位让它自己
        # 继续就行；绝不能另起一个线程，否则两个线程同时写同一个 .part。
        self._pause.clear()
        if self.status == "paused":
            self.status = "downloading"

    def cancel(self):
        self._stop.set()
        self._gen += 1  # B12：让还卡在 read() 里的旧线程醒来就停，别继续写
        self.status = "cancelled"

    def _report(self):
        if self.on_progress:
            self.on_progress(self)

    def _download_from(self, url):
        """从一个 URL 下载（带断点续传），返回 True 表示下完了。"""
        gen = self._gen  # B12：这趟下载的代数；中途被取消就停写
        resume_from = 0
        if os.path.exists(self.part):
            resume_from = os.path.getsize(self.part)
        req = urllib.request.Request(url, headers={"User-Agent": "MatteBox/0.1"})
        if resume_from:
            req.add_header("Range", "bytes=%d-" % resume_from)
        try:
            resp = urllib.request.urlopen(req, timeout=60)
        except urllib.error.HTTPError as e:
            # 416 = Range 超出范围：.part 很可能已经下完了，交给后面的
            # 大小校验 + SHA256 去判断，不要直接报错。
            # 第 27 轮（C-m1）：416 时 downloaded 要记成已有的断点
            # （resume_from），以前停在 0，进度事件看着像没下过。
            if e.code == 416:
                self.downloaded = resume_from
                self._report()
                return True
            raise
        with resp:
            # 下到的必须是文件：有的链接其实是仓库主页，下回来是 HTML，
            # 不检查就会把网页存成权重文件，跑模型时才报看不懂的错。
            ctype = (resp.headers.get("Content-Type") or "").lower()
            if "text/html" in ctype:
                raise DownloadError(
                    "这个链接下到的是网页，不是模型文件：%s\n"
                    "目录里的地址可能只是一个仓库主页，请手动去页面里找 "
                    "具体的 .pth/.safetensors 文件。" % url)
            # 服务器不认 Range 会回 200 并从头开始：这时 .part 要重写。
            if resp.status == 200 and resume_from:
                resume_from = 0
                mode = "wb"
            else:
                mode = "ab"
            content_length = resp.headers.get("Content-Length")
            if content_length:
                self.total = resume_from + int(content_length)
            self.downloaded = resume_from
            last_time = time.time()
            last_bytes = resume_from
            last_report = 0.0
            # 第 27 轮（C-m8）：只看 Content-Type 不够——有的服务器
            # 下 HTML 也不标 text/html。第一块数据到手就闻一下：
            # 权重是 PK（ZIP）/ \x80（pickle）/ 数字（safetensors）
            # 开头，绝不会以 '<' 开头；以 '<' 开头就是网页。
            _first_chunk = True
            with open(self.part, mode) as f:
                while not self._stop.is_set() and self._gen == gen:
                    while self._pause.is_set() and not self._stop.is_set() \
                            and self._gen == gen:
                        time.sleep(0.2)
                    if self._stop.is_set() or self._gen != gen:
                        break
                    chunk = resp.read(CHUNK)
                    if not chunk:
                        break
                    if _first_chunk:
                        _first_chunk = False
                        if chunk.lstrip()[:1] == b"<":
                            raise DownloadError(
                                "这个链接下到的是网页，不是模型文件：%s\n"
                                "内容开头是 HTML，请手动去页面里找具体的 "
                                ".pth/.safetensors 文件。" % url)
                    # 取消可能正好落在 read() 返回之后、write() 之前：
                    # 不再查一次就把这块写进去——旧线程写完这 256KB 才退，
                    # 新任务又从断点续传，文件中间就多一块垃圾，
                    # 大小校验的 1MB 容差还发现不了（见 R11-1）。
                    if self._stop.is_set() or self._gen != gen:
                        break
                    f.write(chunk)
                    self.downloaded += len(chunk)
                    now = time.time()
                    if now - last_time >= 0.5:
                        self.speed_bps = (self.downloaded - last_bytes) / (now - last_time)
                        last_time, last_bytes = now, self.downloaded
                    # B13：以前每写 256KB 就上报一次，3.45GB 的 SAM3
                    # 要发约 13800 个 NDJSON 事件，UI 被刷爆。
                    # 现在最多 0.5 秒上报一次（速度本身就是按 0.5 秒算的）。
                    if now - last_report >= 0.5:
                        last_report = now
                        self._report()
            self._report()  # 结束时补报一次，别让进度停在 99%
        return not self._stop.is_set() and self._gen == gen

    def _verify(self):
        sha = self.model.get("sha256")
        if not sha:
            return True  # 没核对过校验值：跳过，并在状态里写明
        h = hashlib.sha256()
        with open(self.part, "rb") as f:
            while True:
                chunk = f.read(1024 * 1024)
                if not chunk:
                    break
                h.update(chunk)
        return h.hexdigest().lower() == sha.lower()

    def _run(self):
        try:
            self._run_inner()
        finally:
            if self.on_done:
                self.on_done(self)

    def _run_inner(self):
        # R14-7：同时开两个 MatteBox 下同一个模型，两个进程会交错
        # 写同一个 .part，拼出来是坏文件。用锁文件互斥：锁里写 PID，
        # 死了的进程留下的锁算陈旧锁，直接删掉重下。
        # 锁是尽力而为的：建锁失败（磁盘满了、目录不可写、锁路径
        # 被别的东西占了）不能让任务卡在 downloading——没有锁也
        # 继续下，下载自己写 .part 时会报真正的错（磁盘满了等）。
        lock = self.dest + ".lock"
        have_lock = False
        try:
            fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            pid = 0
            try:
                with open(lock, "r") as lf:
                    pid = int(lf.read().strip() or 0)
            except (OSError, ValueError):
                pass
            alive = False
            if pid:
                try:
                    os.kill(pid, 0)
                    alive = True
                except OSError:
                    alive = False
            if alive and pid == os.getpid():
                # R20：取消一个下载、立刻点同一个模型重下，旧线程还没
                # 退出（卡在读数据上，最长 60 秒超时），锁还在自己
                # 进程手里——以前直接报“另一个 MatteBox 正在下”，
                # 把自己当成别人。等它收尾放锁，最长 65 秒；等不到
                # 再报错。等的时候用户又点了取消就直接停，别傻等。
                waited = 0.0
                while waited < 65:
                    if self._stop.is_set():
                        self.status = "cancelled"
                        self._report()
                        return
                    if not os.path.exists(lock):
                        break
                    time.sleep(0.2)
                    waited += 0.2
                else:
                    self.status = "error"
                    self.error = ("上一次下载还在收尾，等一下再点下载。"
                                  "如果一直这样，重启 MatteBox 再试。")
                    self._report()
                    return
                try:
                    fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
                except OSError:
                    fd = None  # 锁又被抢了：没锁也继续下
                if fd is not None:
                    try:
                        os.write(fd, str(os.getpid()).encode())
                    except OSError:
                        pass
                    os.close(fd)
                    have_lock = True
                try:
                    self._run_inner_locked()
                finally:
                    if have_lock:
                        try:
                            os.remove(lock)
                        except OSError:
                            pass
                return
            if alive:
                self.status = "error"
                self.error = (
                    "另一个 MatteBox（进程 %d）正在下载这个模型，等它下完；"
                    "如果那个进程已经没了，删掉 %s 再试。" % (pid, lock))
                self._report()
                return
            try:
                os.remove(lock)
            except OSError:
                pass
            try:
                fd = os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            except OSError:
                fd = None  # 陈旧锁删不掉/建不出：没锁也继续下
        except OSError:
            fd = None  # 锁建不出来：没锁也继续下
        if fd is not None:
            try:
                os.write(fd, str(os.getpid()).encode())
            except OSError:
                pass
            os.close(fd)
            have_lock = True
        try:
            self._run_inner_locked()
        finally:
            if have_lock:
                try:
                    os.remove(lock)
                except OSError:
                    pass

    def _run_inner_locked(self):
        self.status = "downloading"
        urls = [u for u in (self.model.get("url"), self.model.get("mirror_url")) if u]
        if not urls:
            self.status = "error"
            self.error = "这个模型没有可用的下载链接，请手动下载后放到 models/%s/ 里。" % self.model["module"]
            self._report()
            return
        last_error = ""
        for url in urls:
            if self._stop.is_set():
                self.status = "cancelled"
                self._report()
                return
            try:
                if self._download_from(url):
                    # 大小对不上目录里写的：很可能下错了文件（比如 404 页面），
                    # 别等 SHA256 才发现，先拦下来。
                    expected = self.model.get("size_mb")
                    if expected:
                        got = os.path.getsize(self.part) if os.path.exists(self.part) else 0
                        # R23：同上，size_mb 是十进制 MB，别按 MiB 算。
                        want = expected * 1000 * 1000
                        # B11：以前容差 max(5MB, 10%) 太松——SAM3 下到
                        # 3.1GB（短了 345MB）照样算“下完”，截断文件还
                        # 会被 os.replace 成正式权重。收紧到 max(1MB, 2%)：
                        # 目录里的 size_mb 是四舍五入的 MB 数，真实文件
                        # 差几百 KB 正常，差 2% 以上一定是下错/下断了。
                        # 第 27 轮（C-S2）：容差从 max(1MB, 2%) 收紧到
                        # max(256KB, 1%)——1MB 下限会让小文件（比如 16MB 的
                        # RVM，下到 15MB 也算过）蒙混过关。
                        if abs(got - want) > max(256 * 1000, want * 0.01):
                            last_error = (
                                "下载的大小和目录里写的不一样：下了 %.1f MB，"
                                "目录里写的是 %.1f MB，可能下错了文件，"
                                "已删除，请重试或手动下载。" % (got / 1000000, want / 1000000))
                            if os.path.exists(self.part):
                                os.remove(self.part)
                            self.downloaded = 0
                            continue
                    if self._verify():
                        # B11：没 SHA 的模型不要谎称“已校验”——
                        # sha256_verified 只在真的对上 SHA 时才 True，
                        # 界面和状态里要写明“大小对上了，SHA 没法验”。
                        self.sha256_verified = bool(self.model.get("sha256"))
                        os.replace(self.part, self.dest)
                        self.status = "done"
                        self._report()
                        return
                    last_error = "下载完了但 SHA256 对不上，文件可能下坏了，已删除，请重试。"
                    if os.path.exists(self.part):
                        os.remove(self.part)
                    self.downloaded = 0
                else:
                    self.status = "cancelled"
                    self._report()
                    return
            except DownloadError as e:
                # 下到网页、链接是目录页这种：换镜像也没用，直接报错，
                # 别拿第二个链接再下一遍网页。
                last_error = str(e)
                break
            except (urllib.error.URLError, TimeoutError, OSError) as e:
                # R14-5：磁盘满了换镜像也没用，别再拿第二个链接
                # 白下一遍，直接讲清楚要腾地方（.part 留着，腾完能续传）。
                if isinstance(e, OSError) and e.errno == errno.ENOSPC:
                    last_error = (
                        "磁盘满了：%s 所在的磁盘没空间了（这个模型要 %.1f MB）。"
                        "腾点地方再点下载，已下的部分还在，能断点续传。"
                        % (self.dest_dir,
                           (self.model.get("size_mb") or 0)))
                    break
                last_error = "下载失败：%s，正在换下一个下载源试。" % e
                continue
        self.status = "error"
        self.error = last_error or "下载失败，请检查网络后重试。"
        self._report()


class DownloadManager:
    """并行下载管理器：同时跑 N 个任务（默认 3，1-5）。"""

    def __init__(self, models_dir, max_parallel=3, on_progress=None):
        self.models_dir = models_dir
        self.max_parallel = max(1, min(5, max_parallel))
        self.on_progress = on_progress
        self._tasks = {}
        self._queue = []  # 排队等空位的任务 id（按点下载的顺序）
        self._lock = threading.Lock()

    def start(self, model):
        """开始（或继续）下载一个模型。返回任务。
        并行数到了上限时新任务先排队，等有空位再自动启动，
        不会一下子起几十个线程抢带宽、抢磁盘。"""
        with self._lock:
            task = self._tasks.get(model["id"])
            if task is not None and task.status == "done" \
                    and os.path.isfile(task.dest):
                # B9：已经下完了就别重下——以前 done 状态会新建任务
                # 完整重下 141MB（SAM3 是 3.45GB）。
                return task
            if task is not None and task.status in ("downloading", "queued"):
                return task
            if task is not None and task.status == "paused":
                if task._thread is not None and task._thread.is_alive():
                    task.resume()
                    return task
                # 线程已经没了（排队时被暂停，还没起过线程；或者线程
                # 在暂停中跑完了）：只清标志位没用，没有线程在等它，
                # 必须重新排队/启动，否则永远卡在 downloading。
                task._pause.clear()
                task._stop.clear()
                self._maybe_start(task)
                return task
            dest_dir = os.path.join(self.models_dir, model["module"])
            os.makedirs(dest_dir, exist_ok=True)
            if task is None or task.status in ("done", "error", "cancelled"):
                task = DownloadTask(model, dest_dir, on_progress=self.on_progress,
                                    on_done=self._task_finished)
                self._tasks[model["id"]] = task
            self._maybe_start(task)
            return task

    def _running_count(self):
        return sum(1 for t in self._tasks.values()
                   if t.status == "downloading")

    def _maybe_start(self, task):
        """有空位就启动，没空位就排队。调用时必须已持有 _lock。
        注意：启动前先把状态同步改成 downloading 再起线程，否则
        连续点几个下载时 _running_count 还没看到新线程，会多启动。"""
        if self._running_count() < self.max_parallel:
            task.status = "downloading"
            task.start()
        elif task.model["id"] not in self._queue:
            task.status = "queued"
            self._queue.append(task.model["id"])

    def _task_finished(self, task):
        """一个任务结束（成功/失败/取消）时腾出空位，启动排队的下一个。
        只认当前任务对象：取消后立刻重下，_tasks[模型] 已经是新对象，
        旧线程收尾时不能把新对象从队列里踢掉——以前按 id 踢，
        新任务永远卡在 queued，界面看着在排队其实永远轮不到它。"""
        with self._lock:
            if self._tasks.get(task.model["id"]) is task:
                if task.model["id"] in self._queue:
                    self._queue.remove(task.model["id"])
            while self._queue and self._running_count() < self.max_parallel:
                next_id = self._queue.pop(0)
                nxt = self._tasks.get(next_id)
                if nxt is not None and nxt.status == "queued":
                    # 先同步把状态改成 downloading 再起线程，否则连续启动时
                    # _running_count 还没看到新线程，会多启动（和 _maybe_start
                    # 同一个道理）。
                    nxt.status = "downloading"
                    nxt.start()

    def pause(self, model_id):
        task = self._tasks.get(model_id)
        if task:
            # 还在排队、线程还没起：先从队列里拿掉再暂停。
            # 以前只改状态不拿出队列，_task_finished 弹出它时见状态不是
            # queued 就直接丢掉——它既没进过下载、也不在队列里；
            # 再点继续时 resume() 只清标志位、没有线程在等它，
            # 状态永远卡在 downloading，还白占一个并行名额。
            with self._lock:
                if task.status == "queued" and task.model["id"] in self._queue:
                    self._queue.remove(task.model["id"])
            task.pause()
        return task

    def cancel(self, model_id):
        task = self._tasks.get(model_id)
        if task:
            # 还在排队、线程还没起：直接从队列里拿掉，否则空位永远等不到它。
            with self._lock:
                if task.status == "queued" and task.model["id"] in self._queue:
                    self._queue.remove(task.model["id"])
            task.cancel()
        return task

    def status(self, model_id):
        task = self._tasks.get(model_id)
        if task is None:
            return {"status": "idle", "downloaded": 0, "total": 0, "speed_bps": 0}
        return {
            "status": task.status,
            "downloaded": task.downloaded,
            "total": task.total,
            "speed_bps": task.speed_bps,
            "error": task.error,
            "sha256_verified": bool(task.sha256_verified),
            "sha256_available": bool(task.model.get("sha256")),
        }

    def all_status(self):
        return {mid: self.status(mid) for mid in self._tasks}
