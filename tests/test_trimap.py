# -*- coding: utf-8 -*-
"""trimap 测试：阈值/腐蚀/扩张、未知带宽、cv2 缺失时的 numpy 兜底。"""
import os
import sys
import unittest

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "bridge"))
from trimap import make_trimap, trimap_band_width


class TestTrimap(unittest.TestCase):
    def _mask(self, size=64, fg=24):
        m = np.zeros((size, size), dtype=np.uint8)
        m[fg:-fg, fg:-fg] = 255
        return m

    def test_defaults(self):
        t = make_trimap(self._mask())
        vals = set(np.unique(t).tolist())
        self.assertTrue(vals <= {0, 128, 255}, f"trimap 只能有 0/128/255，实际 {vals}")
        self.assertIn(128, vals, "未知带（灰色）必须存在")

    def test_band_width(self):
        # B17：第 9 轮实测：腐蚀/膨胀的核半径是 k//2，不是 k，
        # 所以未知带宽是 core//2 + outer//2，不是 core + outer。
        # 10/10 时实测约 10px（Pillow 约 6px/边，cv2 约 5px/边），
        # 不是以前写的 20px。
        self.assertEqual(trimap_band_width(10, 10), 10)
        self.assertEqual(trimap_band_width(10, 32), 21)

    def test_wider_dilation_wider_band(self):
        t1 = make_trimap(self._mask(), core_erode=10, outer_dilate=10)
        t2 = make_trimap(self._mask(), core_erode=10, outer_dilate=32)
        grey1 = int((t1 == 128).sum())
        grey2 = int((t2 == 128).sum())
        self.assertGreater(grey2, grey1, "外扩越大，未知带应该越宽")

    def test_threshold(self):
        # 概率图 0.5 附近：阈值 0.5 时前景是 >0.5 的部分
        prob = np.zeros((32, 32), dtype=np.float32)
        prob[8:24, 8:24] = 0.9
        t = make_trimap(prob, threshold=0.5, core_erode=0, outer_dilate=0)
        self.assertEqual(int((t == 255).sum()), 16 * 16)

    def test_zero_erode_dilate_means_no_op(self):
        # 回归测试：core_erode / outer_dilate 为 0 必须表示“不做这一步”，
        # 以前被 max(1, ...) 强制改成 1，“不腐蚀”根本做不到。
        # 全白 mask：erode=0 时核心还是全白；dilate=0 时外面还是全黑。
        m = np.zeros((32, 32), dtype=np.uint8)
        m[8:24, 8:24] = 255
        t = make_trimap(m, threshold=0.5, core_erode=0, outer_dilate=0)
        self.assertEqual(int((t == 255).sum()), 16 * 16)
        self.assertEqual(int((t == 0).sum()), 32 * 32 - 16 * 16)
        self.assertEqual(int((t == 128).sum()), 0)

    def test_numpy_fallback(self):
        # trimap.py 里 cv2 是在 _morph 里现场 import 的；
        # 把 sys.modules 里的 cv2 换成 None 就能模拟“没装 cv2”。
        import trimap as tm
        real = sys.modules.get("cv2")
        sys.modules["cv2"] = None
        try:
            t = tm.make_trimap(self._mask())
            vals = set(np.unique(t).tolist())
            self.assertTrue(vals <= {0, 128, 255})
            self.assertIn(128, vals)
        finally:
            if real is None:
                sys.modules.pop("cv2", None)
            else:
                sys.modules["cv2"] = real


if __name__ == "__main__":
    unittest.main()
