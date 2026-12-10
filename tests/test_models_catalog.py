# -*- coding: utf-8 -*-
"""模型目录测试：17 个模型都在，字段齐全，URL 不是空的，没写错的大小。

注意：id 用的是仓库里的真实 id（sam2.1_hiera_tiny，不是 sam2_tiny）；
mematte_vitb 只有 Google Drive 手动下载，没有 URL，是设计如此，不是缺失。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bridge"))
from models_catalog import MODELS, by_id, by_module, recommended_id


class TestCatalog(unittest.TestCase):
    def test_count(self):
        self.assertEqual(len(MODELS), 17)

    def test_fields(self):
        for m in MODELS:
            for f in ("id", "module", "name", "file", "remark", "license"):
                self.assertTrue(m.get(f), f"{m.get('id')} 缺字段 {f}")
            # 除了手动放置的 mematte_vitb，其他都要有下载地址
            if m["id"] != "mematte_vitb":
                self.assertTrue(m.get("url"), f"{m['id']} 缺下载地址")
                self.assertTrue(m["url"].startswith("http"),
                                f"{m['id']} 的下载地址不是 http(s)：{m['url']}")

    def test_size_corrections(self):
        # SAM2 tiny：约 156MB（38.9M 参数），不是约 40MB
        self.assertEqual(by_id("sam2.1_hiera_tiny")["size_mb"], 156)
        self.assertEqual(by_id("sam2.1_hiera_small")["size_mb"], 184)
        self.assertEqual(by_id("sam2.1_hiera_base_plus")["size_mb"], 324)
        self.assertEqual(by_id("sam2.1_hiera_large")["size_mb"], 898)
        self.assertEqual(by_id("rvm_mobilenetv3")["size_mb"], 14)
        self.assertEqual(by_id("matanyone2")["size_mb"], 141)

    def test_licenses(self):
        self.assertEqual(by_id("matanyone2")["license"], "NTU S-Lab 1.0（非商业）")
        self.assertEqual(by_id("sam2.1_hiera_base_plus")["license"], "Apache-2.0")
        self.assertEqual(by_id("rvm_mobilenetv3")["license"], "GPL-3.0")
        self.assertEqual(by_id("vitmatte_base")["license"], "MIT（模型卡 Apache-2.0）")

    def test_recommended(self):
        self.assertEqual(recommended_id("sam2"), "sam2.1_hiera_base_plus")
        self.assertEqual(recommended_id("matanyone2"), "matanyone2")
        self.assertEqual(recommended_id("vitmatte"), "vitmatte_base")
        self.assertEqual(recommended_id("rvm"), "rvm_mobilenetv3")

    def test_by_module(self):
        self.assertEqual(len(by_module("sam2")), 7)
        self.assertEqual(len(by_module("matanyone2")), 3)
        self.assertEqual(len(by_module("vitmatte")), 5)
        self.assertEqual(len(by_module("rvm")), 2)

    def test_gated_models_have_flag(self):
        self.assertTrue(by_id("sam3")["gated"])
        self.assertTrue(by_id("sam3.1")["gated"])
        self.assertFalse(by_id("sam2.1_hiera_base_plus")["gated"])

    def test_mirror_url_pattern(self):
        for m in MODELS:
            if m.get("mirror_url"):
                self.assertIn("hf-mirror.com", m["mirror_url"])

    def test_unknown_id_returns_none(self):
        self.assertIsNone(by_id("not_a_model"))

    def test_matanyone2_url_is_github_release(self):
        # MatAnyone2 的 .pth 在 GitHub release v1.0.0，约 141MB；
        # HF 官方仓库只有 model.safetensors（格式不同），不能当 .pth 下。
        m = by_id("matanyone2")
        self.assertEqual(
            m["url"],
            "https://github.com/pq-yang/MatAnyone2/releases/download/v1.0.0/matanyone2.pth")

    def test_config_json_matches_catalog(self):
        # config/models.json 是目录的副本，必须和 models_catalog.py 一致，
        # 否则界面和桥会用两套不同的大小/地址。
        import json
        root = os.path.join(os.path.dirname(__file__), "..")
        with open(os.path.join(root, "config", "models.json"),
                  encoding="utf-8") as f:
            data = json.load(f)
        by_json_id = {m["id"]: m for m in data["models"]}
        self.assertEqual(set(by_json_id), {m["id"] for m in MODELS})
        for m in MODELS:
            j = by_json_id[m["id"]]
            for f in ("size_mb", "url", "mirror_url", "remark", "license"):
                self.assertEqual(j[f], m[f], f"{m['id']} 的 {f} 在 json 和目录里不一致")


if __name__ == "__main__":
    unittest.main()
