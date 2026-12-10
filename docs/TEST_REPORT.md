# 测试报告（Phase 1）

最后更新：2026-12-10（三轮核对后）。跑测试：`python3 tests/run_tests.py`（38 个测试，新增 MatAnyone2 地址、无重复目录文件两项）。

## 三轮核对（2026-12-10 12:36）

- 第 1 轮（代码 + 规格核对）：查官方资料发现 3 处模型大小/地址错误并修好：
  SAM2.1 large 856MB→898MB、base_plus 316MB→324MB、tiny 150MB→156MB
  （HF 文件页实测）；MatAnyone2 400MB→141MB，下载地址改成 GitHub release
  v1.0.0（HF 上的 model.safetensors 同样 141MB、35.3M 参数，Videomatte-HQ
  INSTALL 也写 ~135MB；之前 400MB 是错的）；MatAnyone v1 下载地址改成
  not-lain/matanyone-files 的 matanyone.pth（HF 官方仓库只有 safetensors）。
  config/models.json 是重复副本且被 .gitignore 的 /config/ 忽略（新克隆拿不到），
  已删除，models_catalog.py 是唯一事实来源。
  规格书两份（docs/ 和 mattebox-spec/）同步更正。

## 环境

- Linux 本机：Python 3.12.3，Pillow 已装，numpy 已装，ffmpeg 已装，
  cv2 **没装**，OpenEXR **系统 Python 没装**。
- 为了测 EXR，另建了一个 venv（`/tmp/mattebox-test-venv`，不进仓库）：
  `pip install OpenEXR Pillow numpy`，OpenEXR 3.5.5。
- 本机没有 Qt6 开发包：C++ 没编译过，CMake 没配置过，界面没跑过。

## 通过（38/38，venv 里 0 跳过；系统 Python 里 2 跳过）

| 测试 | 数量 | 说明 |
|---|---|---|
| 桥协议往返 | 12 | ping、listModules、getModelStatus、getDefaults、listExrCompressions、未知方法、文件不存在、导出帧数不一致、导出没输入、三个模块缺失报错 |
| 模型目录 | 10 | 17 个模型、字段、SAM2 大小（tiny 156MB / small 184MB / base_plus 324MB / large 898MB）、MatAnyone2 141MB、协议、推荐模型、分模块数量、门控标记、镜像地址、目录唯一事实来源 |
| trimap | 5 | 默认值、未知带宽、外扩越宽带越宽、阈值、cv2 缺失时的 numpy 兜底 |
| 导出 | 6 | EXR 压缩列表、PNG 序列、EXR 10 种压缩全过、EXR 32f、坏压缩名报错、ProRes 命令形状 |
| 下载器 | 4 | 本地小文件下载 + SHA256、断点续传、坏 SHA256 报错、国外直链失败自动换镜像 |
| EXR 回读 | 额外手动验证 | ZIP / PIZ / DWAA / None 写出的文件能用 OpenEXR 读回，通道 R/G/B/A 齐全，压缩名对得上 |

## 测试中发现并修好的真问题（2 个）

1. **EXR 写出 `OpenEXR.Header()` 报错**：OpenEXR 3.x 的 Header 必须传宽高，
   改成 `OpenEXR.Header(w, h)`。
2. **EXR 通道 `Imath.PixelType.HALF` 报错**：OpenEXR 3.x 里它是 int 常量，
   Channel 要求 PixelType 实例，改成 `Imath.PixelType(Imath.PixelType.HALF)`。
   这两个问题只在真装 OpenEXR 跑 EXR 导出时才暴露，系统 Python 上测试跳过就看不见。

## 跳过（系统 Python 上，2 个）

- `test_exr_all_compressions`、`test_exr_32f`：系统 Python 没装 OpenEXR。
  在 venv 里已跑过，全部通过。

## 没测过的（只能在 Windows 上测）

- C++ 编译（Qt 6.11 MSVC 2022）、CMake 配置、界面打开、导航切换、
  模型管理下载真实模型、5060 Ti 推理、真实素材抠像质量。
- RVM 分支的视频读写、取消正在跑的抠像：Phase 2，未接通。
- cv2 装了之后 trimap 的 cv2 路径：本机没装 cv2，只测了 numpy 兜底路径。
- SAM3 / SAM3.1 下载：门控仓库，没批权限下不了。
- VideoMaMa 在 5060 Ti 上能不能跑：显存要求很高，未验证。

## Windows 测试清单

见 [TESTING.md](TESTING.md)。
