# -*- coding: utf-8 -*-
"""下载器测试：对本地 HTTP 服务器下小文件，测断点续传、SHA256 校验、
国外直链失败自动换镜像。

注意：DownloadTask 没有 wait()，要轮询 task.status；
已下载字节数在 task.downloaded 里（不是 task.done）。
"""
import hashlib
import http.server
import os
import socketserver
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bridge"))
from download_manager import DownloadManager
from models_catalog import MODELS

PAYLOAD = b"MatteBox-download-test" * 1000  # 约 22KB


class Handler(http.server.BaseHTTPRequestHandler):
    def do_HEAD(self):
        self.send_response(200)
        self.send_header("Content-Length", str(len(PAYLOAD)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()

    def do_GET(self):
        start = 0
        range_hdr = self.headers.get("Range")
        if range_hdr:
            start = int(range_hdr.split("=")[1].split("-")[0])
        body = PAYLOAD[start:]
        self.send_response(206 if range_hdr else 200)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def wait_for(task, timeout=30):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if task.status in ("done", "error", "cancelled"):
            return task.status
        time.sleep(0.05)
    return task.status


class TestDownloadManager(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.httpd = socketserver.TCPServer(("127.0.0.1", 0), Handler)
        cls.port = cls.httpd.server_address[1]
        cls.thread = threading.Thread(target=cls.httpd.serve_forever, daemon=True)
        cls.thread.start()

    @classmethod
    def tearDownClass(cls):
        cls.httpd.shutdown()

    def _model(self, url):
        m = dict(MODELS[0])
        m["id"] = "test_model"
        m["file"] = "test.bin"
        m["url"] = url
        m["mirror_url"] = None
        m["sha256"] = hashlib.sha256(PAYLOAD).hexdigest()
        return m

    def test_download_and_sha256(self):
        with tempfile.TemporaryDirectory() as d:
            mgr = DownloadManager(d, max_parallel=1)
            url = f"http://127.0.0.1:{self.port}/test.bin"
            task = mgr.start(self._model(url))
            self.assertEqual(wait_for(task), "done")
            self.assertEqual(task.downloaded, len(PAYLOAD))
            # 文件落在 models_dir/<模块>/test.bin
            path = os.path.join(d, "sam2", "test.bin")
            self.assertTrue(os.path.exists(path))
            self.assertEqual(hashlib.sha256(open(path, "rb").read()).hexdigest(),
                             hashlib.sha256(PAYLOAD).hexdigest())

    def test_resume(self):
        with tempfile.TemporaryDirectory() as d:
            # 先写一半的 .part 文件，模拟断点
            dest_dir = os.path.join(d, "sam2")
            os.makedirs(dest_dir, exist_ok=True)
            part = os.path.join(dest_dir, "test.bin.part")
            open(part, "wb").write(PAYLOAD[:10000])
            mgr = DownloadManager(d, max_parallel=1)
            url = f"http://127.0.0.1:{self.port}/test.bin"
            task = mgr.start(self._model(url))
            self.assertEqual(wait_for(task), "done")
            self.assertEqual(task.downloaded, len(PAYLOAD))

    def test_bad_sha256_fails(self):
        with tempfile.TemporaryDirectory() as d:
            mgr = DownloadManager(d, max_parallel=1)
            url = f"http://127.0.0.1:{self.port}/test.bin"
            m = self._model(url)
            m["sha256"] = "0" * 64
            task = mgr.start(m)
            self.assertEqual(wait_for(task), "error")
            self.assertIn("SHA256", task.error or "")

    def test_mirror_fallback(self):
        with tempfile.TemporaryDirectory() as d:
            mgr = DownloadManager(d, max_parallel=1)
            m = self._model("http://127.0.0.1:1/unreachable.bin")
            m["mirror_url"] = f"http://127.0.0.1:{self.port}/test.bin"
            task = mgr.start(m)
            self.assertEqual(wait_for(task), "done", f"镜像兜底失败：{task.error}")


if __name__ == "__main__":
    unittest.main()
