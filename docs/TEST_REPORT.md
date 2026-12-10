# 测试报告（Phase 1）

最后更新：2026-12-10（第 4-6 轮人工复查后）。跑测试：`python3 tests/run_tests.py`（52 个测试）。

> 读法：自动测试只是参考。CC 在第 4-6 轮明确要求以**人工检查**为主：
> 逐文件读代码找逻辑 bug，测试只作辅助。下面分开写——自动测试过了多少、
> 人工检查看了多少文件、发现了几个 bug、修了几个、还有几个没修。

## 环境

- Linux 本机：Python 3.12.3，Pillow 已装，numpy 已装，ffmpeg 已装，
  cv2 **没装**，OpenEXR **系统 Python 没装**。
- 为了测 EXR，另建了一个 venv（`/tmp/mattebox-test-venv3`，不进仓库）：
  `pip install OpenEXR Pillow numpy`，OpenEXR 3.5.5。
- 本机没有 Qt6 开发包：C++ 没编译过，CMake 没配置过，界面没跑过。
  下面 C++ 部分的“修好”都是人工复查代码逻辑，编译和运行待 Windows 实测。

## 自动测试结果（参考）

| 环境 | 结果 |
|---|---|
| 系统 Python | 52 个测试，49 通过，3 跳过（没装 OpenEXR，跳过 EXR 相关 3 个） |
| 全新 venv（OpenEXR 3.5.5） | 52 个测试，52 通过，0 跳过 |

| 测试 | 数量 | 说明 |
|---|---|---|
| 桥协议往返 | 19 | ping、listModules、getModelStatus、getDefaults、listExrCompressions、未知方法、文件不存在、导出帧数不一致、导出没输入、导出参数校验（fps/dwa/前缀/目录/格式/位深共 10 例）、PNG 端到端 + 单导 alpha、ProRes 回包形状、三个模块缺失报错、SAM2 缺帧文件夹、RVM 桥上拦截、MatAnyone2 参数校验、导入解帧（ffmpeg 现场造 2 秒视频，50 帧） |
| 模型目录 | 12 | 17 个模型、字段、SAM2 大小（tiny 156MB / small 184MB / base_plus 324MB / large 898MB）、MatAnyone2 141MB、协议、推荐模型、分模块数量、门控标记、镜像地址、目录唯一事实来源、URL 必须指向文件不是仓库主页（回归测试） |
| trimap | 6 | 默认值、未知带宽、外扩越宽带越宽、阈值、cv2 缺失时的 numpy 兜底、erode/dilate 为 0 表示不做（回归测试） |
| 导出 | 9 | EXR 压缩列表、PNG 序列、PNG 尺寸不一致报错、EXR 10 种压缩全过、EXR 32f、EXR 坏位深报错、坏压缩名报错、ProRes 命令形状、ProRes 序列不存在时先报错 |
| 下载器 | 6 | 本地小文件下载 + SHA256、断点续传、坏 SHA256 报错、国外直链失败自动换镜像、并行上限排队（回归测试）、下到 HTML 网页直接报错（回归测试） |
| EXR 回读 | 额外手动验证 | ZIP / PIZ / DWAA / None 写出的文件能用 OpenEXR 读回，通道 R/G/B/A 齐全，压缩名对得上 |

## 人工检查（第 4-6 轮主角）

逐文件读完（不只跑测试）：

- Python：`bridge/mattebox_bridge.py`（739 行）、`bridge/models_catalog.py`、
  `bridge/download_manager.py`、`bridge/trimap.py`、`bridge/exporters.py`、
  `modules/sam2/runner.py`、`modules/matanyone2/runner.py`、
  `modules/vitmatte/runner.py`、`modules/rvm/runner.py`。
- C++：`ui_runtime/cpp/ui/windows/mattebox_main_window.cpp/.h`、
  `ui_runtime/cpp/ui/pages/mattebox_pages.cpp`、
  `ui_runtime/cpp/ui/pages/mattebox_pages_matte.cpp`、
  `ui_runtime/cpp/ui/pages/mattebox_pages.h`、
  `ui_runtime/cpp/runtime/mattebox_bridge_client.cpp/.h`、
  `ui_runtime/cpp/ui/controls/side_navigation.h`（导航本身是模板共享控件，
  只核对了 MatteBox 的 6 页枚举和 setPageAvailable）。
- 文档：`README.md`、`docs/USAGE.md`、`docs/EXPORT.md`、
  `docs/MODEL_MANAGER.md`、`docs/ARCHITECTURE.md`、`docs/SPEC-界面与模型.md`。

### 第 4 轮：独立资料复核（模型大小/地址、参数默认值、文档与代码一致）

逐个模型按官方源头（HF 文件页 / GitHub releases / 官方仓库）重新核对，
第 3 轮的数字全部独立复核过一遍：SAM2.1 large 898MB / base_plus 324MB /
small 184MB / tiny 156MB、MatAnyone2 141MB（GitHub release 的 .pth）、
MatAnyone v1 141MB、ViTMatte S 103MB / B 387MB、EfficientTAM 136.4MB、
SAM3 3.45GB、SAM3.1 约 3.5GB、MEMatte 111MB，均与目录一致。
参数默认值与官方 CLI/文档核对过：warmup 10、erode 10、dilate 10、
max-size 1080（产品默认，官方默认是 -1）、trimap 阈值 0.5、DWAA 质量 45，
均一致。EXR 10 种压缩与 OpenEXR 标准一致。

第 4 轮新发现 2 个问题，已修：

1. **VideoMaMa 的 SVD 大小写错**：目录备注写“另需 SVD 基础模型约 2.5GB”。
   实际 SVD 基础模型 `stabilityai/stable-video-diffusion-img2vid-xt` 约 20GB，
   VideoMaMa UNet 约 3GB，合计约 23GB，下载要预留 25GB 磁盘。
   改了 `bridge/models_catalog.py`、`docs/MODEL_MANAGER.md`、
   `docs/SPEC-界面与模型.md` 三处的备注。
2. **BiRefNet / VideoMaMa 的下载地址是仓库主页，不是文件**：
   `https://huggingface.co/ZhengPeng7/BiRefNet`、
   `https://huggingface.co/SammyLim/VideoMaMa` 下到的是 HTML 网页。
   两处 URL 改成 `None`（照 `mematte_vitb` 的做法，手动下载），
   测试豁免名单同步加了这两个 id，并新增回归测试
   `test_urls_point_at_files_not_repo_pages`。

### 第 5 轮：人工找 bug（下面是全部清单，共 30 个，已修 28 个）

#### A. 流程断掉的（不修就跑不通）：4 个，全修了

1. **导入不解帧，导入→跟踪全程走不通**：`do_import_video` 只读视频信息，
   从不解帧；SAM2 runner 又必须传 `frame_dir`。现在导入时就用 ffmpeg
   （没有就用 cv2）把视频解成 `<视频名>_frames/frame_%04d.png`，
   返回 `frame_dir` + `frame_count`；帧范围和代理一起发过去。
   （`bridge/mattebox_bridge.py` 新增 `_extract_frames`）
2. **粗选页不发 `frame_dir`**：`SelectPage::onTrackClicked` 没发这个字段，
   导入修好后也一样跟踪不了。现在发 `frame_dir` + `frame_idx` + `obj_id`，
   缺 `frame_dir` 时界面先拦下来。
   （`ui_runtime/cpp/ui/pages/mattebox_pages.cpp`）
3. **粗选页把 `frameDir` 写成 mask 目录**：跟踪成功后
   `m_project->frameDir = mask 文件所在目录`，之后精修页拿到的
   `frame_dir` 是错的。现在不改 `frameDir`，它只在导入时定。
4. **精修页发错参数名**：发的是 `frame` / `frame_dir` / `alpha_pattern`，
   runner 要的是 `image` / `mask` / `out`，必报“找不到关键帧图片或粗 mask”。
   现在按帧号拼出 `image`（帧文件夹里的 `frame_%04d.png`）和 `mask`
   （mask 目录里的 `mask_%04d.png`），先检查两个文件存在才发。

#### B. 假成功 / 吞报错：6 个，全修了

5. **runner 返回空列表也算成功**：MatAnyone2 runner 没找到 PNG 时返回
   `{"ok": true, "fg": [], "alpha": []}`，桥原样当成功。现在桥在
   `run_runner` 里验：sam2 看 `masks`、matanyone2 看 `fg`/`alpha`、
   vitmatte 看 `alpha`，空的就报 `RUNNER_EMPTY_RESULT`。
6. **ViTMatte 拿 `.pth` 文件调 `from_pretrained`**：`from_pretrained` 只认
   目录或仓库 id，拿 `.pth` 文件路径传进去真实跑起来必炸。现在按文件名
   查配置 id（S→`hustvl/vitmatte-small-composition-1k`，
   B→`hustvl/vitmatte-base-composition-1k`）建结构，再装 `.pth` 的
   state dict；目录方式照常直接加载。
   （`modules/vitmatte/runner.py` 新增 `_load_model`）
7. **ViTMatte 的 alpha 没限幅就转 uint8**：模型输出越界（比如 1.01）时
   `*255` 转 uint8 会溢出回绕，边缘全错。现在 `np.clip(alpha, 0, 1)`。
8. **ViTMatte 的 `out` 在推理完才校验**：没给 `out` 要白烧一次推理才报错。
   现在参数校验和建输出目录都放推理之前。
9. **SAM2 提示校验在加载模型之后**：没给点/框要先加载 torch、建好 predictor
   才报错，白等几十秒。现在校验放最前面；`out_dir` 为空、数字写错也先拦。
10. **SAM2 把 EfficientTAM / SAM3 当 SAM2 猜 config**：未知名字默认当成
    `"s"`，`build_sam2_video_predictor` 里才炸。现在名字里有
    `efficienttam` / `sam3` 就直接拦下来讲清楚。

#### C. 假控件（界面看着能调，实际没用）：9 个，全修了

11. **导入页的帧范围和代理收了不发**：现在一起发给桥（见 A1）。
12. **粗选页的跟踪方向 / 多目标不重叠没接进 runner**：控件置灰 +
    tooltip 写“Phase 2 接入”。（`mattebox_pages.cpp`）
13. **抠像页的短期记忆帧数 / 长期记忆 / 锚点间隔 / 去闪烁半径没接进 runner**：
    控件置灰 + tooltip 写“Phase 2 接入”，`onMatteClicked` 也不再发这 4 个参数。
14. **抠像页的预览模式选择器是摆设**：本版抠像页没有预览图，只有文字结果。
    控件置灰 + tooltip 写清原因。
15. **精修页的 despill / 羽化 / 模糊 / 收缩扩张全被 runner 忽略**：
    现在 runner 里真实实现：收缩/扩张改 alpha 边界、羽化/模糊柔化边缘、
    去溢色单独写一张 `<alpha 文件名>_despilled.png`（去溢色改的是前景 RGB，
    只改 RGB 不写文件等于没做）。
    （`modules/vitmatte/runner.py` 新增 `_post_process` / `_despill_image`）
16. **导出页的前景/alpha 勾选和 MP4 预览收了不发**：桥永远两路都导、预览永远不出。
    现在发 `export_fg` / `export_alpha` / `preview_mp4`；PNG 序列可以单导一边，
    EXR/ProRes 必须两路（勾选框在切到这两种格式时锁死）；
    MP4 预览真实实现：ffmpeg 黑底合成 `<前缀>_preview.mp4`。
    （`bridge/exporters.py` 新增 `export_mp4_preview`）
17. **导出页 ProRes 回包形状不一样**：以前只回 `{"out_path": ...}`，
    界面读 `frames` 读到 0，显示“导出完成：0 帧”。现在桥统一回
    `{"files": [...], "frames": n, "out_path": ...}`。
18. **粗选页跟踪失败不显示原因**：只写“跟踪失败”，桥给的原因全吞了。
    现在显示桥的错误文本。
19. **模型管理下载失败没人接**：`downloadModel` 的回包（比如 SAM3 没过门控）
    和下载事件里的 error 状态都没人显示，点了下载没反应。现在状态栏显示失败原因；
    没直接下载链接的模型点下载前就讲清楚。

#### D. 内存 / 并发 / 状态：7 个，全修了

20. **导出把全片读进内存**：`do_export` 先把所有帧读成 `frames`/`alphas`
    两个列表再写，10 秒 1080p 就要 1.4GB 以上，4K/长片会爆内存。
    现在 `write_png_sequence` / `write_exr_sequence` 改成传文件列表，
    一帧一帧读、写、释放；每帧校验前景/alpha 尺寸一致。
    （`bridge/exporters.py`、`bridge/mattebox_bridge.py`）
21. **下载并行上限是空 `pass`**：`_enforce_parallel_limit` 什么都不干，
    点几个就同时跑几个。现在管理器里做真排队：超了就进队列，等有空位
    自动启动；启动前先同步把状态改成 downloading，避免连续点时多启动。
22. **下载 resume 会起两个线程写同一个 .part**：`resume()` 清了暂停标志
    又新起一个线程，旧线程还在 pause 循环里等着。现在只清标志位，
    让旧线程自己继续。
23. **下载到 HTML 不检查**：见第 4 轮第 2 条。现在下载器检查
    `Content-Type` 含 `text/html` 就直接报错；下完还按目录大小校验
    （差 10% 以上就报错删掉），`416` 当成“可能已下完”交给校验判断。
24. **模型管理进度条悬空指针**：`list->clear()` 只清列表，`bars` 里留的是
    已删 `QProgressBar` 的指针，进度事件一来就解引用，随机崩溃。
    现在重建列表前先 `bars->clear()`；每行改成名字 + 备注 + 状态 +
    进度条的小 widget（以前 `setItemWidget(row, bar)` 整行只剩进度条，
    名字备注全看不见）；总大小未知时显示“已下 X MB（总大小未知）”。
25. **切页丢打点和参数**：页面切换销毁旧页，粗选的点、改了没点的参数全丢。
    现在打点存 settings（切页回来还原）、各页参数改了就存；
    模型下拉是异步加载的，`saveParams` 里空 `currentData` 不覆盖上次选的模型。
26. **撤销是假的，还会丢文件**：精修完把**新** alpha 拷成 `.bak`，
    撤销等于把新 alpha 拷回新 alpha；而且先删原文件再拷，拷失败原文件就没了。
    现在备份在精修**前**拷旧 alpha；撤销先拷到临时文件、确认好再替换原文件，
    每步失败都有提示。
    （`ui_runtime/cpp/ui/pages/mattebox_pages_matte.cpp`）

#### E. 参数校验 / 小问题：4 个，全修了

27. **导出参数没校验**：`fps` / `dwa_quality` 用裸 `int()`，写错就变成含糊的
    `INTERNAL_ERROR`；`fps` ≤ 0、`dwa_quality` 超 0-100 没人管；
    `out_dir` 为空会写到相对路径、`prefix` 带 `..` 或 `/` 能写到别处去；
    `exr_bit_depth` 写错静默当成 32f。现在桥里集中校验
    （`_validate_export_params`），格式/目录/前缀/帧率/DWAA/位深/压缩全查，
    并新增 `EXPORT_NO_OUT_DIR` / `EXPORT_BAD_PREFIX` /
    `EXPORT_NOTHING_SELECTED` / `EXPORT_NEEDS_BOTH` 四个错码。
28. **trimap 的 erode/dilate 为 0 被强制改成 1**：`max(1, ...)` 让“不腐蚀”
    做不到。现在 0 表示不做这一步；没 cv2 的兜底从逐像素循环改成
    Pillow Min/Max 滤波（C 实现，1080p/4K 上不再慢到没法用）。
29. **桥客户端超时报错写死“30 秒”**：跟踪/抠像的超时是 60 分钟、精修/导出
    是 10 分钟，报错却写 30 秒。现在按这次实际的 `timeoutMs` 写秒数；
    桥忙时 `sendRequest` 返回 -1 也会弹提示，不再静默丢请求。
30. **主窗口的设置窗口是死代码**：`openSettingsWindow()` 从没被调用过，
    已删除（设置按钮开的是模型管理窗口）。

### 第 5 轮其他检查

- **模块化模拟**（临时拷一份树到 `/tmp`，删模块/权重再跑桥）：
  缺 `modules/sam2` → `MODULE_NOT_INSTALLED`；
  缺 `modules/matanyone2` → `MODULE_NOT_INSTALLED`；
  缺 `modules/vitmatte/runner.py` → `MODULE_NOT_INSTALLED`；
  模块在、权重不在 → `MODEL_NOT_INSTALLED`；
  RVM 模型 → `RVM_NOT_IMPLEMENTED`（桥上直接拦，不进 runner）。
  没出现过一次假成功。
- **静态检查**：`py_compile` 全过；Python 里没有写死的 `/home/hatch` 或
  Windows 用户路径；没有非 UTF-8 文件，没有软链接；手写文件都在 1500 行以内
  （最大 `mattebox_pages_matte.cpp` 943 行，`mattebox_bridge.py` 739 行）；
  新写的 C++ 文件里没有直接 `new QPushButton / QTextEdit / QMenu`、
  没有私有 QSS、没有第二个窗口壳（模型管理走 `ChildWindowHost`）；
  模板自己的 `QMenu` 用法只在模板的 `app_menu.cpp` 里，不动。
  模板拥有的超 1500 行文件（dev/tests、导入的模板代码）不是 MatteBox
  手写代码，不改。
- **缺模块的导航置灰现在是真接通的**：主窗口启动时发 `listModules`，
  缺 sam2 藏“粗选”页、缺 matanyone2 藏“抠像”页、缺 vitmatte 藏“精修”页。
  以前 `setPageAvailable` 存在但没人调。
- **文档与代码一致性**：修了 README / USAGE / EXPORT / MODEL_MANAGER /
  ARCHITECTURE / SPEC 里的 8 处假话：并行数“可改 1-5”（界面上改不了）、
  暂停/继续/取消按钮（界面上没有，只有桥方法）、剩余时间显示（没有）、
  每行显示大小/版本/来源/协议（行上只显示名字/备注/安装状态）、
  下载源手动切换（没有）、“导航切换逻辑已测”（C++ 没编过，删掉）、
  VideoMaMa 2.5GB、sam2 small 180MB（应为 184MB）。
  另外 `docs/ARCHITECTURE.md` 的事件示例字段是错的（`done`/`speed`），
  按实际的 `downloaded`/`total`/`speed_bps` 更正；错误码表补到与桥一致。

### 没修完的（2 个，写清原因和位置）

1. **切页会丢弃进行中的请求回包**：页面销毁时，正在跑的跟踪/抠像/导出
   回包没人收（桥继续跑完，但界面收不到结果）。要真修需要取消协议
   （桥方法 + 界面取消按钮），是 Phase 2 的活；本轮已在
   `docs/ARCHITECTURE.md` 里写明“切页前等跑完”。
2. **C++ 没编译过**：本机没有 Qt6 开发包，上面所有 C++ 改动只做了人工复查
   （括号平衡、符号、Qt 信号槽写法逐项对过），没编过、没跑过。
   Windows 上按 `docs/TESTING.md` 先编译再测。

## 之前三轮（2026-12-10 12:36，摘要）

- 第 1 轮：查官方资料发现 3 处模型大小/地址错误并修好：
  SAM2.1 large 856MB→898MB、base_plus 316MB→324MB、tiny 150MB→156MB
  （HF 文件页实测）；MatAnyone2 400MB→141MB，下载地址改成 GitHub release
  v1.0.0；MatAnyone v1 下载地址改成 not-lain/matanyone-files 的 matanyone.pth。
  config/models.json 是重复副本且被 .gitignore 的 /config/ 忽略（新克隆拿不到），
  已删除，models_catalog.py 是唯一事实来源。
- 测试中发现并修好的真问题（2 个）：EXR 写出 `OpenEXR.Header()` 必须传宽高；
  EXR 通道 `Imath.PixelType.HALF` 是 int 常量，要包一层 `Imath.PixelType(...)`。

## 没测过的（只能在 Windows 上测）

- C++ 编译（Qt 6.11 MSVC 2022）、CMake 配置、界面打开、导航切换、
  模型管理下载真实模型、5060 Ti 推理、真实素材抠像质量。
- RVM 分支的视频读写、取消正在跑的抠像：Phase 2，未接通。
- cv2 装了之后 trimap 的 cv2 路径：本机没装 cv2，只测了 Pillow 兜底和 numpy 兜底。
- SAM3 / SAM3.1 下载：门控仓库，没批权限下不了。
- VideoMaMa 在 5060 Ti 上能不能跑：显存要求很高，未验证。
- ViTMatte 的 `.pth` state dict 加载：本机没装 transformers/torch，
  只做了代码复查，没真跑过。

## Windows 测试清单

见 [TESTING.md](TESTING.md)。
