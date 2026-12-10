# -*- coding: utf-8 -*-
"""桥协议测试：起一个真实的 mattebox_bridge.py 子进程，用 NDJSON 对话。

注意：这里的期望值以 bridge/mattebox_bridge.py 的实际实现为准，
不是凭印象猜的（比如错误码是 METHOD_UNKNOWN、FILE_NOT_FOUND、
EXPORT_FRAME_MISMATCH；默认参数键名是 erode/dilate，不是 erode_kernel）。
"""
import json
import os
import subprocess
import sys
import tempfile
import unittest

BRIDGE = os.path.join(os.path.dirname(__file__), "..", "bridge", "mattebox_bridge.py")


class Bridge:
    """最小 NDJSON 客户端：发一行，读一行。"""

    def __init__(self):
        self.proc = subprocess.Popen(
            [sys.executable, BRIDGE],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, bufsize=1,
        )
        self._next = 1

    def call(self, method, params=None):
        req = {"id": self._next, "method": method, "params": params or {}}
        self._next += 1
        self.proc.stdin.write(json.dumps(req) + "\n")
        self.proc.stdin.flush()
        line = self.proc.stdout.readline()
        assert line, "桥没有回包（可能崩了）"
        resp = json.loads(line)
        assert resp.get("id") == req["id"], f"回包 id 对不上：{resp}"
        return resp

    def close(self):
        try:
            self.proc.stdin.close()
        except BrokenPipeError:
            pass
        self.proc.wait(timeout=10)


class TestBridge(unittest.TestCase):
    def setUp(self):
        self.b = Bridge()

    def tearDown(self):
        self.b.close()

    def test_ping(self):
        r = self.b.call("ping")
        self.assertTrue(r["ok"])
        self.assertTrue(r["result"]["ok"])
        self.assertIn("version", r["result"])

    def test_list_modules(self):
        r = self.b.call("listModules")
        self.assertTrue(r["ok"])
        mods = {m["module"]: m for m in r["result"]["modules"]}
        # 四个模块文件夹都在（只有 runner 文件，没有权重和依赖）
        for mid in ("sam2", "matanyone2", "vitmatte", "rvm"):
            self.assertIn(mid, mods)
        # installed 指模块代码（runner.py）在不在，不是指权重；
        # runner 文件在，所以是 True。权重状态在 getModelStatus 里看。
        self.assertTrue(mods["sam2"]["installed"])
        self.assertEqual(mods["sam2"]["models"],
                         ["sam2.1_hiera_tiny", "sam2.1_hiera_small",
                          "sam2.1_hiera_base_plus", "sam2.1_hiera_large",
                          "efficienttam_s_512", "sam3", "sam3.1"])

    def test_get_model_status(self):
        r = self.b.call("getModelStatus")
        self.assertTrue(r["ok"])
        self.assertEqual(len(r["result"]["models"]), 17)
        by_id = {m["id"]: m for m in r["result"]["models"]}
        # 每个模型都有中文备注
        for m in r["result"]["models"]:
            self.assertTrue(m.get("remark"), f"{m['id']} 没有备注")
        # SAM2 tiny 的大小已更正：约 156MB，不是 40MB
        self.assertEqual(by_id["sam2.1_hiera_tiny"]["size_mb"], 156)
        self.assertEqual(by_id["sam2.1_hiera_base_plus"]["size_mb"], 324)
        # 没下载权重，状态必须是未安装
        self.assertFalse(by_id["matanyone2"]["installed"])
        self.assertTrue(by_id["sam3"]["gated"])

    def test_get_defaults(self):
        r = self.b.call("getDefaults")
        self.assertTrue(r["ok"])
        d = r["result"]["defaults"]
        self.assertEqual(d["matanyone2"]["warmup"], 10)
        self.assertEqual(d["matanyone2"]["erode"], 10)
        self.assertEqual(d["matanyone2"]["dilate"], 10)
        self.assertEqual(d["matanyone2"]["max_size"], 1080)
        self.assertEqual(d["vitmatte"]["threshold"], 0.5)
        self.assertEqual(d["vitmatte"]["core_erode"], 10)
        self.assertEqual(d["vitmatte"]["outer_dilate"], 10)
        self.assertEqual(d["export"]["exr_compression"], "ZIP")
        self.assertEqual(d["export"]["dwa_quality"], 45)
        self.assertEqual(d["export"]["exr_bit_depth"], "16f")
        # 4 个预设都在
        self.assertEqual(len(r["result"]["presets"]), 4)
        preset_ids = [p["id"] for p in r["result"]["presets"]]
        self.assertEqual(preset_ids,
                         ["1080p_fast", "1080p_quality", "4k_proxy", "archive"])

    def test_list_exr_compressions(self):
        r = self.b.call("listExrCompressions")
        self.assertTrue(r["ok"])
        ids = [c["id"] for c in r["result"]["compressions"]]
        for want in ("ZIP", "ZIPS", "PIZ", "RLE", "PXR24", "DWAA", "DWAB",
                     "B44", "B44A", "None"):
            self.assertIn(want, ids)
        self.assertEqual(r["result"]["default"], "ZIP")
        self.assertEqual(r["result"]["default_dwa_quality"], 45)

    def test_module_missing_is_clear_error(self):
        # 没装 sam2 依赖，sam2Track 必须报 MODULE_NOT_INSTALLED，
        # 中文人话，不假成功
        r = self.b.call("sam2Track", {
            "video": "/tmp/does-not-exist.mp4",
            "model_id": "sam2.1_hiera_base_plus",
            "points": [[100, 100]], "labels": [1],
        })
        self.assertFalse(r["ok"])
        self.assertIn(r["error"]["code"],
                      ("MODULE_NOT_INSTALLED", "MODEL_NOT_INSTALLED"))
        self.assertTrue(r["error"]["message"])

    def test_matanyone2_missing_is_clear_error(self):
        r = self.b.call("matanyone2Matte", {
            "video": "/tmp/does-not-exist.mp4",
            "mask": "/tmp/does-not-exist.png",
            "model_id": "matanyone2",
        })
        self.assertFalse(r["ok"])
        self.assertIn(r["error"]["code"],
                      ("MODULE_NOT_INSTALLED", "MODEL_NOT_INSTALLED"))

    def test_vitmatte_missing_is_clear_error(self):
        r = self.b.call("vitmatteRefine", {
            "frame": "/tmp/does-not-exist.png",
            "mask": "/tmp/does-not-exist.png",
            "model_id": "vitmatte_base",
        })
        self.assertFalse(r["ok"])
        self.assertIn(r["error"]["code"],
                      ("MODULE_NOT_INSTALLED", "MODEL_NOT_INSTALLED"))

    def test_unknown_method(self):
        r = self.b.call("notARealMethod")
        self.assertFalse(r["ok"])
        self.assertEqual(r["error"]["code"], "METHOD_UNKNOWN")

    def test_import_video_missing_file(self):
        r = self.b.call("importVideo", {"path": "/tmp/does-not-exist.mp4"})
        self.assertFalse(r["ok"])
        self.assertEqual(r["error"]["code"], "FILE_NOT_FOUND")

    def test_export_frame_count_mismatch(self):
        with tempfile.TemporaryDirectory() as d:
            fg = os.path.join(d, "fg_%04d.png")
            al = os.path.join(d, "alpha_%04d.png")
            open(os.path.join(d, "fg_0001.png"), "wb").write(b"x")
            open(os.path.join(d, "alpha_0001.png"), "wb").write(b"x")
            open(os.path.join(d, "alpha_0002.png"), "wb").write(b"x")
            r = self.b.call("export", {
                "fg_pattern": fg, "alpha_pattern": al,
                "format": "png_sequence", "out_dir": os.path.join(d, "out"),
            })
            self.assertFalse(r["ok"])
            self.assertEqual(r["error"]["code"], "EXPORT_FRAME_MISMATCH")

    def test_export_no_input(self):
        r = self.b.call("export", {"format": "png_sequence"})
        self.assertFalse(r["ok"])
        self.assertEqual(r["error"]["code"], "EXPORT_NO_INPUT")


if __name__ == "__main__":
    unittest.main()
