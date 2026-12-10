# 导出

## 格式

| 格式 | 文件 | 给谁用 |
|---|---|---|
| PNG 序列 | `<前缀>_fg_%04d.png` + `<前缀>_alpha_%04d.png` | Nuke / AE 通用 |
| EXR 序列 | `<前缀>_%04d.exr`（RGBA，带 alpha） | Nuke 推荐 |
| ProRes 4444 MOV | `<前缀>_prores4444.mov` | Resolve / AE 直接拖 |
| MP4 合成预览 | 只看效果，不当正式输出 | — |

## EXR 压缩（10 种全有）

| 压缩 | 有损/无损 | 备注 |
|---|---|---|
| ZIP | 无损 | 16 行一组，最常用，存档默认，兼容最好 |
| ZIPS | 无损 | 1 行一组，随机读快一点，压缩比略低 |
| PIZ | 无损 | 小波，噪点/胶片颗粒图压得最小，CPU 慢一点 |
| RLE | 无损 | 跑长编码，纯色/alpha 大面积平坦时很好 |
| PXR24 | 半浮点无损 | 32-bit 浮点只留 24 位（微损），文件比 ZIP 小 |
| DWAA | 有损 | DCT，32 行一组，文件最小，质量可调（默认 45，越小越好），只压 RGB、alpha 不损，适合看片/代理 |
| DWAB | 有损 | 同 DWAA，256 行一组，文件更小一点 |
| B44 | 有损 | 固定 2.28:1，实时回放用，不推荐一般导出 |
| B44A | 有损 | 同 B44，平坦区再压一点 |
| None | 不压缩 | 文件最大，读最快，只做中间临时 |

常用默认：ZIP；有颗粒用 PIZ；要小文件看效果用 DWAA（质量 45）。
DWAA/DWAB 选了之后才显示质量滑杆（0-100，默认 45）。

位深：16f（半浮点，生产主力，文件小一半）/ 32f（全浮点，真需要全精度才用）。

实现注意：OpenCV 写 EXR 只有 ZIP 一种压缩，要全套压缩格式必须装
OpenEXR（`pip install OpenEXR`）。没装时 EXR 导出会报清楚错，不静默写坏文件。

## ProRes 4444

用 ffmpeg 的 alphamerge 把前景 + alpha 合成一条带透明通道的 MOV，
命令和 `matting-pipeline/scripts/export_prores.py` 一致：
前景是 RGB，alpha 是灰度，`prores_ks -profile:v 4444 -pix_fmt yuva444p10le`。

## 接合成软件

- Resolve：MOV/序列放 V2，背景放 V1。
- Nuke：Read 前景序列 + Read alpha 序列 → Shuffle → Merge over 背景。
- AE：直接拖 ProRes 4444 或 PNG 序列。

## 帧数不一致

前景和 alpha 帧数不一样时，导出会报错“帧数不一样，先检查抠像输出”，
不会硬转。先检查抠像页的输出，再导出。
