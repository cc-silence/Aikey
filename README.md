# MatteBox

**影视抠像软件：一句话，SAM2 粗选跟踪 + MatAnyone 2 时间抠像 + ViTMatte 精修，出前景和 alpha，进 Resolve / Nuke / AE 合成。**

- 离线用：模型下载一次，之后全程离线。
- 显卡：RTX 5060 Ti（16GB 推荐，8GB 把分辨率降一档）。
- 非商业：MatAnyone 2 是 NTU S-Lab 1.0 协议，只能公益、YouTube 不开广告用（见下面“协议警告”）。

> 当前版本：**0.1.0（Phase 1）**。Windows C++ 编译、Qt 6.11 MSVC 2022 构建、
> 5060 Ti 真实推理、真实素材抠像质量，**均未在本机验证**，需在 Windows 上按
> [docs/TESTING.md](docs/TESTING.md) 实测。README 里写“待 Windows 实测”的地方，都是还没测过的，
> 不是已经测过的。

## 界面

> 截图：待 Windows 实测后补（这里不放假截图）。

左导航 6 页：

| 页 | 干嘛的 |
|---|---|
| 导入 | 拖入视频，看第一帧和基本信息（分辨率、帧率、时长、帧数、编码） |
| 粗选 | SAM2 点选 + 跟踪：左键前景点，右键背景点，也可拖框；跟丢了补关键帧 |
| 抠像 | MatAnyone 2 时间抠像：warmup / erode / dilate / max-size 等全能调 |
| 精修 | ViTMatte，只修有问题的关键帧：trimap、去溢色、羽化、模糊、收缩/扩张 |
| 导出 | PNG 序列 / EXR 序列 / ProRes 4444 / MP4 预览 |
| 模板演示 | 模板原样的文件浏览器，不改功能、不改样式 |

界面全部中文。参数名用中文做主标签，英文放括号里小字（例如“预热帧数（warmup）”）；
每个参数都有提示，写清是干嘛的、调大调小会怎样、范围是多少。
默认值按 5060 Ti 推荐值选好，不改也能跑出能用的结果；所有参数都能调，
预设套完还能再单项改。快捷键：Ctrl+O 选择视频，Ctrl+R 开始跟踪/抠像。

## 特性

- **C++ 界面 + Python 后台**：界面用 C++（CRoundedFrame 模板，已有的效果和共享控件），
  业务用 Python，QProcess + NDJSON 桥接。Python 崩了界面不跟着闪退。
- **模块化**：每个模型的环境和权重各放一个文件夹，公用环境另放一个文件夹；
  缺哪个只灰掉那一页，软件照常打开。
- **模型管理**：列表显示全部 17 个模型，每个名字带一行备注（大小 + 速度/画质），
  版本在各页的模型下拉里选；下载有进度条、速度、百分比，支持同时下多个，
  断点续传，下完校验（只有 EfficientTAM 有 SHA256，其余按大小校验）；
  先走国外直链，不通自动换国内镜像。
- **导出全**：EXR 10 种压缩全有（ZIP/ZIPS/PIZ/RLE/PXR24/DWAA/DWAB/B44/B44A/None），
  默认 ZIP；有颗粒用 PIZ；DWAA/DWAB 有质量滑杆（默认 45）。
- **不造假**：模型没装、显存不够、下载失败，都报中文人话，写清怎么修；
  没接通的按钮置灰并写清为什么，不做点了没反应的假按钮。

## 快速开始

1. 装好 Windows 构建环境（见下面“安装步骤”），编出 MatteBox.exe。
2. 打开软件，点左下角设置按钮 → 模型管理，下载模型（默认推荐：SAM2 base_plus + MatAnyone 2 + ViTMatte 大版）。
3. 导入页拖入一段 5-10 秒的视频。
4. 粗选页在第一帧点一下人，点“开始跟踪”。
5. 抠像页点“开始抠像”。
6. 精修页只修有问题的帧。
7. 导出页选格式导出，进 Resolve / Nuke / AE 合成。

详细用法见 [docs/USAGE.md](docs/USAGE.md)，每页参数见 [docs/SPEC-界面与模型.md](docs/SPEC-界面与模型.md)。

## 安装步骤

### Windows（正式用）

1. 装 Qt 6.11 + MSVC 2022（模板要求，见模板 README 的构建说明）。
2. 装 Python 3.10/3.12（64 位）。
3. 克隆本仓库：`git clone https://github.com/cc-silence/Aikey.git`，进目录。
4. 从本地模板仓库复制 `dev/third_party` 的二进制（7zip 的 7z.dll/7z.exe）和
   `ui_runtime/resources` 的图标，否则 CMake 配置会失败。
5. 构建：`dev\tools\build_windows.cmd`（不要直接调 `cmake --build`，会跳过
   MSVC 环境初始化和编译器依赖检查）。
6. 打包：`dev\tools\package_windows.cmd`，最终包在 `dist/`，解压后只有两项：
   启动器 + `runtime/` 目录。

### Linux（只能跑 Python 桥和测试，C++ 界面编不了）

本机无 Qt6 开发包，C++ 没编译过。Linux 上只能做：
`python3 tests/run_tests.py`（桥协议、trimap、导出、下载器测试）。

### Python 环境（公用 + 各模块）

```bat
pip install -r runtime/common/requirements-common.txt
pip install -r modules/sam2/requirements.txt
pip install -r modules/matanyone2/requirements.txt
pip install -r modules/vitmatte/requirements.txt
```

SAM2 另需：`pip install git+https://github.com/facebookresearch/sam2.git`
MatAnyone2 另需：`git clone https://github.com/pq-yang/MatAnyone2` 后 `pip install -e .`

## 模块化下载流程（离线用户必读）

```
MatteBox.exe                    启动器
core/                           基础内核（小，可拷去联网电脑）
runtime/common/                 公用环境：Python、PyTorch、CUDA、OpenCV、ffmpeg
modules/sam2/                   粗选模块的环境和代码
modules/matanyone2/             抠像模块的环境和代码
modules/vitmatte/               精修模块的环境和代码
modules/rvm/                    备用抠像模块（RVM）
models/                         下载的模型，单独一个文件夹
  sam2/                           sam2.1_hiera_*.pt
  matanyone2/                     matanyone2.pth
  vitmatte/                       ViTMatte_*.pth
  rvm/                            rvm_*.torchscript
```

去联网电脑下载时，只拷 `MatteBox.exe` + `core/`，打开软件 → 模型管理，
每个模型一行，点下载。下载先走国外直链（GitHub / Hugging Face 官方），
不通自动换国内镜像（HF Mirror）。下完把 `models/` 文件夹拷回离线电脑，
软件一扫就认出来。缺 `modules/<模块>/`（模块代码）时，对应页面在启动时就
置灰（不是藏起来，CC 2026-12-10 决定），不影响其他页；只缺权重时页面照常开，模型显示“未下载”。

模型清单、大小、备注、下载地址、协议，见 [docs/MODEL_MANAGER.md](docs/MODEL_MANAGER.md)
和 `bridge/models_catalog.py`（目录的数据来源）。

## 模型管理用法

- 打开：左下角设置按钮 → 模型管理窗口。
- 列表：全部 17 个模型，每个名字后面有备注，例如：
  `mobilenetv3：16MB，超轻，速度最快，画质差一点`。
  注意：每页的模型下拉选的是该页能用的模型，不是“每个模型行里下拉选版本”
  （SPEC 里“下拉选版本”的写法不准确，见 docs/SPEC-界面与模型.md 的更正）。
- 状态：每行显示名字、备注、已安装 / 未安装（没直接下载链接的会写“需手动下载”）。
- 下载：每行一个进度条，显示百分比和速度（MB/s）；总大小未知时显示已下多少 MB。
  默认并行 3 个（写死在桥里，界面上改不了）；断点续传，下完校验
  （只有 EfficientTAM 有 SHA256，其余按大小校验）
  （有校验值才校验，没有就跳过）。“停止下载”按钮已接通（调桥的
  `cancelDownload`，.part 留着能断点续传）；暂停/继续的按钮还是 Phase 2。
- SAM3 / SAM3.1 是门控仓库，应用内下不了：先在 Hugging Face 网页上申请权限，
  批了之后在浏览器里手动下载权重文件，都放到 `models/sam2/` 里（SAM3 和 SAM3.1 都放 sam2 模块目录）。

## 每个页面怎么用

见 [docs/USAGE.md](docs/USAGE.md)。一句话流程：

导入（拖视频）→ 粗选（点人、跟踪）→ 抠像（开始抠像）→ 精修（只修坏帧）→ 导出（选格式）。

## 导出格式

| 格式 | 给谁用 |
|---|---|
| PNG 序列（前景 + alpha） | Nuke / AE 通用 |
| EXR 序列（16f/32f，10 种压缩） | Nuke 推荐；默认 ZIP，有颗粒用 PIZ，小文件看效果用 DWAA（质量 45） |
| ProRes 4444 MOV（带 alpha） | Resolve / AE 直接拖 |
| MP4 合成预览 | 只看效果，不当正式输出 |

Resolve 里：MOV/序列放 V2，背景放 V1。Nuke 里：Read 前景 + Read alpha → Shuffle → Merge over 背景。

## 测试清单

能测的都测了，见 [docs/TESTING.md](docs/TESTING.md) 和 `tests/`：

- 通过（Linux 本机）：Python 语法、NDJSON 桥往返、模块/模型缺失时桥报
  MODULE_NOT_INSTALLED / MODEL_NOT_INSTALLED、下载器（小文件）、
  trimap、PNG/EXR 导出、导入解帧。C++ 页面置灰（缺模块的页置灰、
  不是藏起来）是 Windows 上才跑得到的逻辑，本机没编过 C++，
  待 Windows 实测。
- 待 Windows 实测：C++ 编译、Qt 6.11 MSVC 构建、界面、5060 Ti 推理、真实素材质量。
- 测试报告：`docs/TEST_REPORT.md`（每次跑完测试更新）。

## 协议警告（重要）

- **MatteBox 自己的代码：MIT 协议**（见 LICENSE）。
- **模板部分（CRoundedFrame）**：沿用模板原仓库的协议；本仓库的模板文件里没有附带
  LICENSE 文件，模板部分的协议以原仓库 `cc-silence/CRoundedFrame-cc` 为准。
- **模型权重：各自有协议，不跟代码一起发布，模型权重不进仓库。**
  - MatAnyone / MatAnyone 2：**NTU S-Lab 1.0，非商业才能用**。公益、YouTube 不开广告符合；
    一旦开广告、接单、接赞助，就不能用，要换商用安全组合（RVM + SAM2 + ViTMatte + BiRefNet）。
  - SAM2：Apache-2.0；ViTMatte：MIT；BiRefNet：MIT；RVM：GPL-3.0；
    SAM3：SAM License（门控）；VideoMaMa：Stability AI Community License。
- 本软件不做任何商业担保；用之前看一眼你要用的那个模型的协议。

## 目录结构

```
Aikey/
  README.md  LICENSE  CONTRIBUTING.md  CODE_OF_CONDUCT.md  CHANGELOG.md
  AGENTS.md  config.yaml
  bridge/              Python 桥（NDJSON）+ 模型目录 + 下载器 + trimap + 导出
  core/                基础内核说明（小，可拷去联网电脑）
  runtime/common/      公用环境说明 + requirements
  modules/             各模型的环境、代码、runner
  models/              权重（不进仓库，.gitkeep 占位）
  ui_runtime/          C++ 界面（CRoundedFrame 模板 + MatteBox 页/窗口/桥客户端）
  dev/                 模板工具、测试、配置
  docs/                规格、安装、模型管理、用法、导出、测试、架构
  tests/               Python 测试
```

## 贡献方式

见 [CONTRIBUTING.md](CONTRIBUTING.md)。提 Issue 先写清楚：哪一步、什么视频、
什么报错（贴中文报错全文）、显卡和驱动版本。提 PR 前先读 `AGENTS.md` 的代码规矩。

## 致谢

- 模板：CRoundedFrame（`cc-silence/CRoundedFrame-cc`）
- 桥接思路：Win_box 混合版（C++ 界面 + Python 业务，QProcess + NDJSON）
- 模型：SAM2（Meta）、MatAnyone 2（NTU S-Lab）、ViTMatte（HUST-VL）、RVM、BiRefNet
