# 粗选模块（SAM2 / SAM3 / EfficientTAM）

- 环境：Python 3.10+，torch（CUDA 12.8+，5060 Ti 需新版 torch），
  `pip install git+https://github.com/facebookresearch/sam2.git`
- 权重：放 `models/sam2/` 里，不放这里。文件名见 `bridge/models_catalog.py`。
- 入口：`runner.py`（桥用子进程调它，stdin 传 JSON，stdout 最后一行回 JSON）。
- 缺这个文件夹：粗选页置灰，软件照常打开，不影响其他页。
