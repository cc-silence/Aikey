#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""MatteBox Phase 1 测试入口：在 Linux 本机跑全部 Python 测试。

用法：python3 tests/run_tests.py
结果写到 docs/TEST_REPORT.md（手动更新，不要自动改文档）。
"""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

if __name__ == "__main__":
    loader = unittest.TestLoader()
    suite = loader.discover(HERE, pattern="test_*.py")
    runner = unittest.TextTestRunner(verbosity=2)
    result = runner.run(suite)
    sys.exit(0 if result.wasSuccessful() else 1)
