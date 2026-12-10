# 测试报告（Phase 1）

最后更新：2026-12-10（第 16-18 轮人工复查后：停止按钮 + 按窗口分错误日志）。
跑测试：`python3 tests/run_tests.py`（68 个测试）。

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
| 系统 Python | 68 个测试，68 通过，3 跳过（没装 OpenEXR，跳过 EXR 相关 3 个） |
| 系统 Python（第 19-21 轮） | 74 个测试，74 通过，3 跳过（没装 OpenEXR，跳过 EXR 相关 3 个） |
| 全新 venv（OpenEXR 3.5.5，`/tmp/mb_venv`，不进仓库） | 57 个测试，57 通过，0 跳过（第 16-18 轮只在系统 Python 跑了，venv 没重跑；第 19-21 轮也在系统 Python 跑，venv 没重跑） |

第 16-18 轮新增 11 个测试：停止（没任务时 idle、导出一半停、停两次、
跑完再停、忙时第二个长任务被拦、停完马上重开、连点两次停止）7 个、
按窗口分错误日志 2 个、导出器 stop_event 1 个、下载一半取消 1 个。
第 10-15 轮新增 5 个测试：打点帧越界（R13-1）、只有音频的文件（R14-1）、
glob 带 `[ ]` 的路径（R14-4）、PNG 中途尺寸不对不写半截文件（R15-2）、
MP4 预览真实尺寸（R14-3，奇数边 63x47 → 64x48）。另有 1 个旧测试因
R13-1 改了行为而同步改了（`test_module_missing_is_clear_error`：
帧文件夹里先放一帧假帧，空文件夹现在先报 NO_FRAME_DIR）。

| 测试 | 数量 | 说明 |
|---|---|---|
| 桥协议往返 | 19 | ping、listModules、getModelStatus、getDefaults、listExrCompressions、未知方法、文件不存在、导出帧数不一致、导出没输入、导出参数校验（fps/dwa/前缀/目录/格式/位深共 10 例）、PNG 端到端 + 单导 alpha、ProRes 回包形状、三个模块缺失报错、SAM2 缺帧文件夹、RVM 桥上拦截、MatAnyone2 参数校验、导入解帧（ffmpeg 现场造 2 秒视频，50 帧） |
| 模型目录 | 12 | 17 个模型、字段、SAM2 大小（tiny 156MB / small 184MB / base_plus 324MB / large 898MB）、MatAnyone2 141MB、协议、推荐模型、分模块数量、门控标记、镜像地址、目录唯一事实来源、URL 必须指向文件不是仓库主页（回归测试） |
| trimap | 6 | 默认值、未知带宽、外扩越宽带越宽、阈值、cv2 缺失时的 numpy 兜底、erode/dilate 为 0 表示不做（回归测试） |
| 导出 | 9 | EXR 压缩列表、PNG 序列、PNG 尺寸不一致报错、EXR 10 种压缩全过、EXR 32f、EXR 坏位深报错、坏压缩名报错、ProRes 命令形状、ProRes 序列不存在时先报错 |
| 下载器 | 9 | 本地小文件下载 + SHA256、断点续传、坏 SHA256 报错、国外直链失败自动换镜像、并行上限排队（回归测试）、下到 HTML 网页直接报错（回归测试）、下到一半取消（.part 留着、正式文件不出现）、取消后立刻重下同一个模型（回归测试，第 19-21 轮）、旧线程收尾不踢掉队列里的新任务（回归测试，第 19-21 轮） |
| 停止 + 错误日志 | 11 | 没任务时 stopTask 回 idle、导出一半停（TASK_STOPPED + 半成品比总数少）、停两次、跑完再停、忙时第二个长任务被拦 TASK_ALREADY_RUNNING、停完马上重开能跑完、连点两次停止（第一次真停、第二次 idle）、失败请求按 window 记进对应窗口日志、日志文件格式（时间/窗口/操作/错码/原因单行）、导出器 stop_event 置位立刻停 |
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

## 人工检查（第 7-9 轮，2026-12-10）

CC 的要求：人工读代码找 bug 为主，自动测试只是辅助，不要只跑测试就说没问题。
WiKey Mint 版本就是自动测试过了、实际还是一堆 bug，所以这三轮更慢、更细。

### 第 7 轮：回归复查第 4-6 轮的 28 处修复

逐个打开上一轮修过的文件和行，人工复查每处修复：修对了吗？修出新 bug 了吗？
还有边界情况没考虑到吗？结论：27 处修对了，1 处修出了新问题，另发现 15 个新问题。

修出新问题的是第 28 项（trimap 的 Pillow 兜底）：上一轮把“erode/dilate 为 0
强制改成 1”改成 0 表示不做，同时把 cv2 缺失时的逐像素循环改成 Pillow
Min/Max 滤波——但滤波核半径写错了，erode k=10 实测每边腐蚀 10px，
应该是 5px（核半径是 k//2）。修法：`bridge/trimap.py` 新增
`_pillow_morph_filter`，核半径按 k//2 算，k=10 时每边 5px。

第 7 轮另外修的 14 个问题：

1. `_extract_frames` 换视频后旧帧不清：50 帧的片子换成 10 帧，帧文件夹里还剩
   40 帧旧帧。现在导入前先清空帧文件夹；0 帧视频报 `VIDEO_EXTRACT_FAILED`。
2. SAM2 tiny 的 config 猜成 `"s"`：现在 tiny 对应 `"t"`。
3. MatAnyone2 的 `_temporal_smooth` 把全片读进内存（10 秒 1080p 约 2GB）：
   改成 3 帧滑动窗口，数值验证过和原来一模一样。
4. DownloadManager 暂停后排队死锁：pause 把任务从队列里踢掉，resume 时
   线程已死就不再启动。现在 resume 发现线程死了就重新入队。
5. ExportPage 切格式时把用户存好的“只导前景”清掉：现在只有切到 EXR/ProRes
   时才强制两路都勾。
6. 模型管理进度条总大小未知时一直转圈：总大小一知道就恢复 0-100 的范围。
7. `run_runner` 在 runner 返回 `ok:false` 但 exit code 0 时当成功：
   现在按 `ok` 字段判，exit code 0 但 `ok:false` 也报 `RUNNER_FAILED`。
8. ProRes 导出不校验帧数：现在导出前 `_check_sequences` 先数帧。
9. PNG/EXR 导出回包里没 `out_path`：补上；删了没用的 `_count_pattern`。
10. ViTMatte 的 `load_state_dict` 没包 try：加载失败会抛 traceback，
    现在包进 `fail()`。
11. 目录里还有旧字符串：SVD “2.5GB”、SAM2 small “180MB”→184MB。
12. RefinePage 的撤销状态切页就丢：`lastAlphaPath`/`undoAlphaPath` 移进共享的
    `MatteBoxProject`。
13. `refreshModels`/`refreshCompressions` 在桥忙时没有重试：现在
    `sendWithRetry`/`sendWithRetry2`（500ms × 最多 10 次），lambda 自引用
    用 weak_ptr 断开。
14. MatAnyone2 旧输出文件没清：重新跑之前先清掉上次的输出 glob。

第 7 轮复查后仍留下的残留（未修，原因写在第 8 轮里）：
MEMatte / BiRefNet 在 ViTMatte 下拉里但 runner 拒收；取消后立刻重下可能
两个线程写同一个 `.part`；`_temporal_smooth` 就地写文件，中途崩了会留
半平滑的序列；SelectPage 的阈值 spinbox 范围 0-1 而桥允许 -10 到 10；
`fps` 25.9 会被静默截成 25；MatAnyone2 输出文件名格式假设
`fg_%04d.png` 平铺在 out_dir，要真跑一次才确认。

### 第 8 轮：新一轮人工找 bug（换角度，重点查之前没重点查的地方）

第 8 轮只找、不修，共 23 个（B1-B23）。其中 13 个在复查时发现第 7 轮
已经修过（trimap Pillow 大核失控、`_temporal_smooth` 全片内存、MatAnyone2
旧输出、换视频旧帧不清、ProRes 不校验帧数、SAM2 tiny config、runner
ok:false 透传、下载排队暂停死锁、导出切格式清掉单导、模型管理进度条转圈、
精修撤销切页丢失、目录旧字符串、SAM2 out_dir 晚建 / ViTMatte
load_state_dict 抛 traceback / `_morph_alpha` 大核 Pillow 报错），
其余 10 个是新发现的。第 9 轮全部修了（见下）。

1. **B1 精修结果到不了导出**：精修出的 alpha 只在 `<outDir>/refined/` 里，
   导出页读的是抠像出的 alpha，精修白做还不提示。
2. **B2 换视频后旧工程状态不清**：maskPath / fgPattern / alphaPattern 和
   settings 里的打点还留着上一个片子的，抠像页直接点“开始抠像”会拿 A 的
   mask 抠 B 的片。
3. **B3 导入超时只有 30 秒**：桥的解帧超时是 3600 秒，界面默认 30 秒，
   长片 / 4K 导入“假失败”，桥还在后台解，重导一次等于解两遍。
4. **B4 单请求槽 + 启动 `listModules` 失败静默**：主窗口启动问桥失败就
   return，缺模块的页照常能进，到跑的时候才报错。
5. **B5 导出帧率写死默认 25**：30/60fps 的片子导出会变慢速，
   SPEC 写的是“帧率跟原片”。
6. **B6 代理模式尺寸对不上**：SAM2 跟的是半分辨率帧，半分辨率 mask 喂给
   MatAnyone2 时桥/runner 只查文件在不在，不查尺寸。
7. **B7 预设“存档”什么都不干**：只是注释；`getDefaults`/`ping` 从没在
   C++ 里调过，桥的 PRESETS（4k_proxy 是 EXR+ZIP，archive 是 EXR 16f+PIZ）
   到不了界面，C++ 预设是另写的一份硬编码，预设选择也不保存/还原。
8. **B8 抠像进度条是假的**：全程 0%，跑完跳 100%；`taskProgress` 事件只在
   桥的 docstring 里，没人发也没人接。
9. **B9 下载完成不刷新行状态**：label 永远停在“未安装”，已装好的模型再点
   一次就完整重下（SAM3 是 3.45GB）。
10. **B10 门控模型应用内永远下不了**：下载器没有 Authorization/token 逻辑，
    裸 urllib 拿 401，但界面文案说“hf auth login 登录一次再回来下载”，
    是假承诺。
11. **B11 下载校验是空的**：17 个模型只有 1 个有 SHA256，`_verify()` 没 SHA
    就返回 True；大小误差 max(5MB, 10%)，3.1GB 的 SAM3 下到一半也能当成下完了；
    416 分支 + 没 SHA 时截断文件会变成“官方权重”。
12. **B12 取消后立刻重下可能两个线程写同一个 `.part`**：旧线程卡在
    `resp.read()` 里，socket 超时 60 秒才出来。
13. **B13 下载进度事件太多**：每 256KB 一个 NDJSON 事件，3.45GB 的 SAM3
    约 13,800 个事件，刷界面。
14. **B14 关窗口留孤儿 runner 进程**：桥客户端 stop() 只杀桥的 Python 进程，
    不杀它 `subprocess.run` 起的 runner 子进程（还占着 GPU）。
15. **B15 C++ 超时后桥还在跑**：重发一次等于排队跑第二个 60 分钟任务，
    第一个的结果回来时 id 对不上就丢了。
16. **B16 `docs/ARCHITECTURE.md` 错码表对不上桥**：`EXPORT_NO_PILLOW` 从没发过；
    缺 `VIDEO_UNREADABLE`、`NO_PROBE_TOOL`；`listModules` 只查模块文件夹，
    不查权重；“置灰”但 `setPageAvailable` 实际是隐藏。
17. **B17 trimap 带宽夸大 ~2 倍**：`trimap_band_width(10,10)=20`，实测
    Pillow 约 6px/边、cv2 约 5px/边，真实带宽约 10-12px。
18. **B18 文档与代码多处不一致**：README/TESTING 写模型管理“下拉选版本”
    但没有下拉；EXPORT.md 写 DWAA 滑杆“选了之后才显示”但它一直可见，
    只是启用/禁用；SPEC 1.1 写行上显示大小/版本/来源/协议但只显示
    名字/备注/状态/进度；SPEC 2.1 “重新导入、清除”按钮、2.2 预览三模式切换/
    多目标管理/锚点帧列表、2.4 trimap 橙色 overlay/笔刷/前后对比、2.5
    “按镜头名建子文件夹”和“帧率跟原片”、§3“每次跑任务记一条日志存 logs/”
    全都没实现且没单独标注；USAGE.md “跟丢了在丢的那帧补一个点”但
    SelectPage 没有帧选择器，`frame_idx` 写死 0；SPEC 2.3 “mask 可换”没有 UI；
    USAGE.md 精修“重置这帧”只重置 spin 值，不删文件；`config.yaml:14`
    “1080p 用 1024”与桥默认 max-size 1080 和 runner 注释“1080p 建议 1024”
    对不上；抠像 max-size 提示“最大边（max-size）：短边超过就降采样”自相矛盾。
19. **B19 ViTMatte 下拉里有跑不了的模型**：MEMatte ViT-S/ViT-B、BiRefNet，
    runner 的 `_PTH_TO_CONFIG` 只认 `ViTMatte_S_DIS.pth`/`ViTMatte_B_DIS.pth`
    或目录，下拉里却没有“Phase 2 未接通”的标记（RVM 有，ViTMatte 没有）。
20. **B20 PNG 单边导出还读另一边**：`write_png_sequence` 两边都读，
    桥的 `_check_sequences` 要求两边文件都在。
21. **B21 ffprobe 异常分支漏 `KeyError`**：`data["streams"]`/`stream["width"]`
    缺失时会冒泡成含糊的 `INTERNAL_ERROR`；fps=0 的视频（avg_frame_rate 0/0，
    部分手机 VFR）会被误判成没工具，报 `NO_EXTRACT_TOOL`。
22. **B22 重置不重置模型下拉、框坐标，点 X/Y 输入框从不保存**，
    却提示“已重置为默认值”。
23. **B23 拖放没扩展名检查**：文件对话框有过滤，拖放没有，拖个音频/图片
    进来也要等桥走完 ffprobe 才报错。

第 8 轮还复核确认没问题的（写下来，免得下轮重复查）：py_compile 全过；
协议字段基本对得上（B6/B7 除外）；参数保存/还原有保护；桥的校验顺序和
错码基本与 ARCHITECTURE.md 对得上（B16 除外）；导出逐帧流式读写带尺寸校验；
下载有 HTML 检查、镜像回退、Range 续传、真排队（B12 除外）；模型管理
`bars->clear()` 在 `list->clear()` 之前；桥客户端超时报错用实际 timeoutMs，
忙时返回 -1 弹提示，最多重启一次，stop() 关 stdin 后 2 秒→terminate→kill；
精修撤销是精修前备份旧 alpha、经临时文件还原；导入 ffprobe 优先、cv2 兜底，
`frameDir` 只在导入时定；新 C++ 文件里没有直接 `new QPushButton/QTextEdit/QMenu`，
模型管理用 ChildWindowHost。

### 第 9 轮：修第 8 轮的 B1-B23（本轮主角）

23 个全部修了。文件+行号见 git diff（本地提交，未推）。

**Python 桥（`bridge/mattebox_bridge.py`）**

- B1：新增 `do_apply_refined`：把抠像 alpha 全拷一份到 `refined_merged/`，
  再按帧号用 refined/ 里的精修版覆盖，返回合并后的 `alpha_pattern`；
  方法加进方法一览。
- B6：`sam2Track` 收 `video_width`/`video_height`，mask 尺寸和原片不一致时
  用 Pillow/cv2 放大回原片尺寸；再加 `_check_mask_video_size` 兜底，
  尺寸对不上报 `MASK_VIDEO_SIZE_MISMATCH`。
- B8：`run_runner` 改成 Popen 流式读，runner 的 `PROGRESS` 行（stderr）
  实时转成 `taskProgress` 事件；`_emit` 加锁；`_current_runner` 跟踪当前
  runner，SIGTERM/SIGINT 处理器 + atexit 杀掉它（B14 的桥侧部分）。
- B15 相关：桥超时后重发的问题在 C++ 侧修（见下）。
- B10：门控模型报错文案改成“应用内下不了，HF 申请权限后在浏览器里手动下载，
  放到 `models/sam2/`（或 `models/sam3/`）”。
- B21：ffprobe 解析补 `KeyError` 捕获；fps=0 的视频不走 cv2 兜底误判，
  直接用 ffmpeg 解帧，`-ss` 参数加保护。
- B5 相关：`_validate_export_params` 拒绝非整数 fps（25.9 不再静默截成 25）。
- B19/B7 相关：`MODEL_UNSUPPORTED` 提前拦截 + `model_supported()` +
  `getModelStatus` 回包加 `supported` 字段；PRESETS 里 “1080p 快速”的备注
  删掉“ViTMatte 只修关键帧”（没有这个动作）。
- B20：PNG 单边导出用 `_check_one_side`，只查要导的那边。
- 方法一览补上 `applyRefined`。

**`bridge/exporters.py`**：B20 单边 PNG 只读要导的那边；“两边都导”时仍校验
尺寸一致。

**`bridge/trimap.py`**：B17 `trimap_band_width` 改成 `core//2 + outer//2`；
测试 `tests/test_trimap.py::test_band_width` 同步改过来（旧测试断言的 20
就是错的那个数）。

**`bridge/download_manager.py`**

- B12：取消加代号计数器 `_gen`，旧线程写完一块发现代号变了就停，
  不再和新线程同时写同一个 `.part`。
- B13：进度事件节流到 0.5 秒一发（3.45GB 的 SAM3 从约 13,800 个事件
  降到约几百个）。
- B11：大小误差从 max(5MB, 10%) 收紧到 max(1MB, 2%)；`sha256_verified`
  只有真对上 SHA 才置 True。
- B9：`start()` 对“已完成且文件在”幂等，不再完整重下。

**`modules/matanyone2/runner.py`**：B8 每跑完一帧发 `PROGRESS` 到 stderr；
B14 相关：`_temporal_smooth` 先写临时文件再 rename，中途崩了不留半平滑序列。

**`modules/sam2/runner.py`**：B8 每传播一帧发 `PROGRESS` 到 stderr。

**C++ 桥客户端（`ui_runtime/cpp/runtime/mattebox_bridge_client.h/.cpp`）**

- B15：加 `m_timedOutId`：超时的任务 id 记下来，重发时先拒绝（“上一个任务
  还在桥里跑，等它回包或关窗口”），等它的回包到了或 stop() 时清掉。
  B14 的 C++ 侧：stop() 时桥进程被杀，桥的 atexit/SIGTERM 处理器杀 runner 子进程。

**导入页（`ui_runtime/cpp/ui/pages/mattebox_pages.cpp`）**

- B23：拖放加扩展名检查（MP4/MOV/AVI/MKV），不是视频先拦下来。
- B3：importVideo 传 timeout 3600000（跟桥的解帧超时对齐）。
- B2：导入成功时清掉旧工程状态（maskPath/fgPattern/alphaPattern、
  lastAlphaPath/undoAlphaPath、settings 里的打点）。

**粗选页（同上）**

- B18：新增“打点帧”输入框 + `onFrameChanged`：改帧号切预览到那帧；
  跟踪发 `frame_idx`（以前写死 0）和 `video_width`/`video_height`（B6）。
- 阈值 spinbox 范围 0-1 改成 -10 到 10（跟桥对齐，B17 残留）。
- B22：点 X/Y 输入框现在保存/还原；重置时连模型下拉（回 base_plus）、
  框坐标、点 X/Y、打点帧一起重置。
- B19：模型下拉跳过 `supported=false` 的模型（EfficientTAM/SAM3 不再出现）。

**抠像页（`ui_runtime/cpp/ui/pages/mattebox_pages_matte.cpp`）**

- B7：预设从桥的 `getDefaults` 读（`loadPresets`，模型读回来后接着问），
  不再用界面里的硬编码；“存档”预设按桥的版本套用（EXR 16f + PIZ，
  写进 settings 给导出页读）；预设选择保存/还原。
- B8：接 `bridgeEvent` 的 `taskProgress`，进度条和状态实时更新
  （SAM2 逐帧报，MatAnyone2 只报开始/结束——黑盒，只能这样）。
- B18：max-size 标签“最大边”改成“处理尺寸（max-size）”，提示改成
  “短边超过这个值就降采样”。

**精修页（同上）**

- B1：新增“应用到导出”按钮，调桥的 `applyRefined`，导出页改用合并后的
  `alpha_pattern`；精修完成提示加一句“修完点‘应用到导出’”。
- B18：重置这帧现在真删这帧的精修 alpha 和它的备份（以前只重置 spin 值）。
- B19：ViTMatte 下拉跳过 `supported=false`（MEMatte/BiRefNet 不再出现）。

**导出页（同上）**

- B5：帧率跟原片走——用户没改过就用导入时读到的原片 fps，没读到才默认 25；
  用户改过就用改过的值。
- B18：没选输出目录时默认按镜头名建子文件夹 `<outDir>/<视频文件名>/`。

**主窗口（`ui_runtime/cpp/ui/windows/mattebox_main_window.cpp`）**

- B9：模型管理每行状态 label 按 id 存一份，下载完成事件把“未安装”改成
  “已安装”；已装好的模型再点下载先提示，不重下。
- B4：启动 `listModules` 失败弹 toast，不再静默 return。

**文档（B16/B18/B10/B17）**

- `docs/ARCHITECTURE.md`：方法一览补 `applyRefined` 和事件一览
  （downloadProgress/taskProgress）；错码表删掉不存在的 `EXPORT_NO_PILLOW`，
  补 `VIDEO_UNREADABLE`、`NO_PROBE_TOOL`、`MASK_VIDEO_SIZE_MISMATCH`、
  `MODEL_UNSUPPORTED`；`listModules` 只查模块文件夹不查权重（权重是
  `getModelStatus` 的事）；缺模块时页面是“藏起来”不是“置灰”，并标注
  AGENTS.md 里“灰掉那一页”的措辞和代码行为不一致，待 CC 定。
- `docs/SPEC-界面与模型.md`：顶部加“实现状态”一节，逐条列出 SPEC 写了但
  Phase 1 没做的（模型管理行上不显示大小/版本/来源/协议、并行数改不了、
  没有下载源下拉、SHA256 只有 EfficientTAM 有、暂停/继续/取消是 Phase 2、
  多目标管理/导出 mask 按钮/预览三模式/关键帧列表/mask 可换/trimap overlay/
  笔刷/前后对比/重新导入清除按钮/10 秒提示/logs 日志/设置窗口里的项）；
  1.1 “下拉选版本”改成版本在各页下拉里选；SAM3 门控改成手动下载；
  1.2 SHA/并行数/下载源按实际改；阈值范围改成 -10 到 10；max-size 标签改成
  “处理尺寸”；trimap 带宽改成实测约 core//2 + outer//2。
- `docs/MODEL_MANAGER.md`、`README.md`：SAM3 门控改成手动下载；
  “下拉选版本”改成版本在各页下拉里选。
- `docs/EXPORT.md`：DWAA 滑杆“选了之后才显示”改成“一直在界面上，
  只有选 DWAA/DWAB 时才启用”。
- `docs/USAGE.md`：“重置这帧”补一句会删除这帧的精修结果；加一句
  “修完点‘应用到导出’”。
- `config.yaml:14`：“1080p 用 1024”改成“1080p 用 1080”；
  `modules/matanyone2/runner.py` 注释“1080p 建议 1024”同步改成 1080。

### 第 9 轮自动测试（参考，不作为“没 bug”的证据）

| 环境 | 结果 |
|---|---|
| 系统 Python | 52 个测试，52 通过，0 失败，3 跳过（没装 OpenEXR，跳过 EXR 相关 3 个） |
| 全新 venv（OpenEXR 3.5.5） | 没重跑（第 4-6 轮已在 venv 里 52/52；本轮只改了 trimap 带宽断言和导出单边逻辑，系统 Python 的 52 个已全过） |

注意：本轮修 B17 时 `tests/test_trimap.py::test_band_width` 一度失败
（旧测试断言带宽 20，新实现返回 10）。旧测试断言的就是错的那个数，
不是实现写错了——实测 Pillow 约 6px/边、cv2 约 5px/边，带宽约 10px。
测试已同步改成断言 10（和 10/32 时的 21）。

### 第 9 轮没修的（写清原因和位置）

1. **切页丢弃进行中的请求回包**（第 4-6 轮遗留，仍未修）：同前，需要取消协议，
   Phase 2。B15 只修了“超时后重发排队跑第二个任务”这一半——超时任务的回包
   现在会被接住并清掉 `m_timedOutId`，但切页销毁旧页时回包还是没人收。
2. **C++ 没编译过**（仍未修）：本机没有 Qt6 开发包，本轮所有 C++ 改动只做了
   人工复查（括号平衡、符号、Qt 信号槽写法逐项对过），没编过、没跑过。
   Windows 上按 `docs/TESTING.md` 先编译再测。
3. **AGENTS.md “缺模块只灰掉那一页” vs 代码“藏起来”**（B16 残留）：
   `setPageAvailable` 是模板共享控件的行为（隐藏导航项），改它会影响模板
   其他页；是改模板行为还是改 AGENTS.md 的措辞，待 CC 定。
   （`docs/ARCHITECTURE.md` 已标注，`ui_runtime/cpp/ui/controls/side_navigation.cpp:169`）
4. **B6 的真实行为没验证**：桥现在会把代理 mask 放大回原片尺寸，但真实
   MatAnyone2 拿到尺寸不一致的 mask 时是报错、对齐还是自动缩放，
   只能在 Windows 上真跑一次才知道。
5. **B13 节流后的进度粒度**：0.5 秒一发是经验值，没在真实大文件下载上测过。
6. **runner 的 stdout 干净程度没验证**：`run_runner` 取 stdout 最后一行当 JSON，
   如果某个库把进度打到 stdout，成功任务也可能报 `RUNNER_BAD_OUTPUT`。
   只能在 Windows 上真跑模型时看。
7. **MatAnyone2 输出文件名格式假设**：桥假设 runner 在 out_dir 平铺写
   `fg_%04d.png` / `alpha_%04d.png`，要真跑一次才确认。

## 第 10-12 轮：CC 的两个决定 + 回归复查（2026-12-10）

CC 2026-12-10 14:25 定的两件事，第 9 轮“没修的”里第 1、3 项就此结案：

1. **切页丢回包**：不做取消协议，改为任务进行中锁住左导航。
   锁的状态唯一来源是桥的 `taskRunningChanged` 信号；长任务 6 种
   （importVideo / sam2Track / matanyone2Matte / vitmatteRefine /
   applyRefined / export）发出请求时置 true，回包 / 超时 / 桥退出 /
   stop() 时置 false。主窗口 `navigateToPage` 和 `showPage` 各有一道拦，
   快捷键也绕不开。实现位置：
   `ui_runtime/cpp/runtime/mattebox_bridge_client.{h,cpp}`、
   `ui_runtime/cpp/ui/windows/mattebox_main_window.{h,cpp}`、
   `ui_runtime/cpp/ui/controls/side_navigation.{h,cpp}`。
   实话写进 `docs/ARCHITECTURE.md` 和 `docs/USAGE.md`：Phase 1 没有
   中途停止的按钮（抠像页“取消”按钮还是置灰的 Phase 2），锁是靠任务
   跑完 / 失败 / 超时自动解开，想中途停只能关窗口。
2. **缺模块的页置灰不隐藏**：改的是 MatteBox 这份拷贝里的
   `SideNavigation::setPageAvailable`，不动上游 CRoundedFrame-cc 仓库，
   也不改 `~/workspace/winbox_new/`。导航项一直可见、按钮禁用、模板主题
   画成 0.42 透明度、tooltip 写清缺什么去哪下；`hideEvent` 也不再藏项。

### 第 10 轮：两处改动的回归复查

- 锁不会永久卡死：回包、超时（`failPending`）、桥退出、stop() 四条路
  都清任务状态，超时定时器一定会到（最长 60 分钟）。
- `showPage` 的置灰页回退最多递归一层（导入页永远可用，不会递归到底）。
- 修了一个回归：锁的拦只加在 `navigateToPage` 不够，`showPage` 才是
  唯一的切页入口，也加了拦。
- `QSignalBlocker` 的 include 随删掉的隐藏动画一起去掉了，
  文件里已无使用。

### 第 11 轮：新角度 bug 猎取（导航锁 + 桥客户端 + 下载 + 导出）

修了 5 个（R11-1 ~ R11-5）：

- **R11-1** `bridge/download_manager.py`：取消的下载线程可能在
  `read()` 返回后、`write()` 之前多写一块 256KB，断点续传后文件
  中间多一块垃圾，1MB 容差还发现不了。写之前再查一次停止标志。
- **R11-2** `bridge/exporters.py`：ffmpeg 不在 PATH 里时，
  `export_mp4_preview` / `export_prores4444` 报含糊的 INTERNAL_ERROR，
  改成“没找到 ffmpeg”的清楚报错。
- **R11-3** `bridge/exporters.py`：`write_exr_sequence` 写一半出错
  （如磁盘满了）不关文件，加 `try/finally` 关掉。
- **R11-4** `bridge/mattebox_bridge.py`：`run_runner` 的 stdout 全留
  着不封顶（stderr 只留 200 行），库打几小时日志会吃光内存；
  只留最后 500 行，结果 JSON 是最后一行，够找。
- **R11-5** `bridge/mattebox_bridge.py`：runner 启动就炸
  （如没装 torch）时 `stdin.write` 报 BrokenPipeError，盖住了 runner
  真正的 stderr；接住它，让下面按退出码报 runner 的原错。

### 第 12 轮：文档和代码一致性收尾

- 三处写“藏起来”的旧文案改成“置灰”：`docs/SPEC-界面与模型.md`、
  `docs/MODEL_MANAGER.md`、`README.md`。
- `docs/TEST_REPORT.md` 里第 9 轮“没修的”第 1、3 项已结案（见本节开头），
  第 2 项（C++ 没编译过）仍未修，第 4-7 项仍待 Windows 真跑验证。

### 第 10-12 轮自动测试（参考）

| 环境 | 结果 |
|---|---|
| 系统 Python | 52 个测试，52 通过，3 跳过（没装 OpenEXR） |
| venv（OpenEXR 3.5.5） | 52 个测试，52 通过，0 跳过 |

## 第 13 轮：按大师级用户完整流程追数据流（2026-12-10）

导入 10 秒复杂背景视频 → 粗选点一个人 → 跟踪 → 抠像 → 精修一帧头发 →
应用到导出 → 导出 PNG / EXR / ProRes，每一步在代码里追了一遍数据流向
（视频信息、帧文件夹、mask、alpha、精修 alpha、合并 alpha、导出文件）。

修了 2 个（R13-1、R13-2）：

- **R13-1** 打点帧越界 + 帧号偏移没人讲：
  `ui_runtime/cpp/ui/pages/mattebox_pages.{h,cpp}`、
  `mattebox_pages_matte.cpp`、`bridge/mattebox_bridge.py`。
  粗选页“打点帧”旋钮能上到 1000000，输一个不存在的帧号会一路发到
  SAM2 里才炸英文 traceback（精修页早就拦了，粗选页一直漏着）。
  现在三道拦：粗选页点跟踪前拦、切回页面时按工程帧数 clamp 上限、
  桥里按帧文件夹实际帧数再拦（`do_sam2_track` 报 PARAM_INVALID）。
  另外帧号是截取段里的相对帧号（0 = 截取段第一帧），以前界面没讲：
  工程里记了 `startFrame` / `endFrame`，导入时锁住范围旋钮防着
  途中改值，两个页的 tooltip 写清偏移；导入页结束帧上限也修了
  （以前直接用帧数-1，从 50 帧起截 101 帧时上限该是 150 不是 100）。
- **R13-2** 截取段抠像喂错视频：
  `bridge/mattebox_bridge.py`（`_synth_matte_input_video`）、
  `ui_runtime/cpp/ui/pages/mattebox_pages_matte.cpp`。
  导入截了范围后，抠像页仍把整段原片视频 + 截取段第一帧 mask 喂给
  MatAnyone2，mask 对的是原片第 N 帧，抠出来全程错位还不报错。
  现在桥在截取段时用解出的帧拼一段临时视频
  （`<视频名>_matte_input.mp4`，libx264 CRF 16 + yuv444p，接近无损），
  帧没变过就不重拼；整段导入仍用原片，不多一次转码。
  用真实 ffmpeg 验过：5 帧 64x48 的临时视频拼出来是 5 帧 25fps，
  帧数尺寸都对；mtime 缓存复用也验过。

追完确认没问题的：跟踪完 `maskPath` 取第一帧 mask 是对的
（MatAnyone2 要的就是视频第一帧的 mask）；精修“应用到导出”正确
改了工程的 `alphaPattern`；导出页帧率跟原片走（B5 已修）；
`fg_%04d.png` 模式重建是安全的——桥展开模式时 `%04d` 换成 `*` 做
glob，数字几位都找得到，MattePage 按首文件目录拼模式不会丢帧。

## 第 14 轮：坏情况（2026-12-10）

修了 8 组（R14-1 ~ R14-8），每组都用真实文件/进程验过：

- **R14-1** 只有音频 / 损坏的视频：`bridge/mattebox_bridge.py`。
  只有音频的文件以前吞掉 StopIteration 走 cv2 兜底，没装 cv2 时报
  含糊的 NO_PROBE_TOOL；现在 ffprobe 读到文件但没视频流就直接报
  NO_VIDEO_STREAM。损坏文件也修了：记 `ffprobe_ran`，ffprobe 跑过
  但读不出就是文件坏了，报 VIDEO_UNREADABLE，别让用户白去装 ffmpeg。
  用真实音频文件和损坏文件验过。
- **R14-2** 帧率 0 + 起始帧 > 0：`bridge/mattebox_bridge.py`。
  以前直接走 cv2 兜底，没装 cv2 就报 NO_EXTRACT_TOOL，尽管 ffmpeg
  明明在。现在 ffmpeg 用 `select='gte(n\,N)'` 按帧号跳
  （`-vsync 0` 别补帧）。用真实视频验过：fps=0、从第 10 帧起，
  50 帧的片子解出 40 帧。
- **R14-3** MP4 预览 320x240 + 奇数分辨率：`bridge/exporters.py`、
  `bridge/mattebox_bridge.py`。黑底 `color=black` 不写尺寸，ffmpeg
  默认 320x240，`overlay` 按背景尺寸出图，1080p 的片子预览出来
  永远是左上角一小块——用真实 ffmpeg 验出 1919x1079 的输入出了
  320x240。现在黑底按第一帧前景的实际尺寸生成，再 pad 到偶数边；
  临时视频改 yuv444p（奇数边也能编）。ProRes 4444 不受影响，
  实测 1919x1079 正常出。预览修后实测 1919x1079 → 1920x1080。
- **R14-4** 路径带 `[ ] * ?` 时 glob 错配：`bridge/mattebox_bridge.py`
  （`_extract_frames`、`do_sam2_track`、`_synth_matte_input_video`、
  `do_apply_refined`、`_expand_pattern`）、`bridge/exporters.py`
  （ProRes、MP4 预览）、`modules/sam2/runner.py`、
  `modules/matanyone2/runner.py`。目录部分一律先 `glob.escape`。
  用 `clip[1]_frames` 真实路径验过。
- **R14-5** 磁盘满了：`bridge/download_manager.py`、
  `bridge/mattebox_bridge.py`。下载时磁盘满了以前会换镜像白下一遍，
  现在直接报“磁盘满了”，.part 留着能续传；桥 main 循环加了
  `DISK_FULL` 分支，导出/解帧/校验的 ENOSPC 都报清楚，不再是
  INTERNAL_ERROR；解帧失败时路径超长（>200 字符）会提示 Windows
  260 字符上限。DISK_FULL 分支用伪造 ENOSPC 走了一遍 main 循环验过。
- **R14-6** 权重文件是网页/空文件：`bridge/mattebox_bridge.py`
  （`require_model`）。文件在不等于文件对，手动拷错了要等进 runner
  才炸 torch 英文错；现在先闻文件头：空文件、`<` 开头的网页直接报
  MODEL_CORRUPT。用真实 HTML 文件和空文件验过。
- **R14-7** 两个 MatteBox 抢同一份东西：`bridge/download_manager.py`
  （`<模型>.lock`）、`bridge/mattebox_bridge.py`
  （`<视频名>_frames/.lock`）。锁里写 PID，死了的进程留下的锁算陈旧锁
  删掉接着用；锁是尽力而为的，建锁失败不卡任务（下载自己写 .part 时
  会报真正的错）。两个管理器同时下同一模型验过：第二个明确报错，
  第一个继续下；导入锁的活锁/陈旧锁也验过。
- **R14-8** 桥被杀后孤儿 runner：`bridge/mattebox_bridge.py`
  （`run_runner`）。runner 在输出目录留 `.runner.pid`，上一个还活着
  就拦下来（RUNNER_STILL_RUNNING），死了的算陈旧锁覆盖接着跑；
  跑完（成功/失败/超时都算）清掉自己的锁。用活 pid / 死 pid 验过。

没修、只记下来了的：

- **电脑休眠再醒**：Linux 上没法验。最坏情况是超时定时器醒来就到，
  任务算失败、导航解开，runner 在桥里继续跑或随关窗口停掉，
  不丢数据，只浪费一次运行。待 CC 在 Windows 上睡一次看看。
- **文件名超长（Windows 260 字符上限）**：Linux 上没法验全套，
  只在解帧失败时加了路径超长的提示。待 CC 在 Windows 上试深路径。

## 第 15 轮：文档和界面反向核对（2026-12-10）

把 README / docs / SPEC 里每句话、每个默认值、每个按钮、每个 tooltip
逐条去代码里找对应实现，找不到的补实现或改文档写“Phase 1 没做”。

修了 2 个（R15-1、R15-2），改了 3 处旧文案：

- **R15-1** SPEC 2.2-2.5 把设计目标写成了已实现的样子：
  `docs/SPEC-界面与模型.md`。目标管理（多人改名/删除/隐藏）、关键帧列表、
  跟踪方向、非重叠、粗选预览切换、停止/导出 mask 按钮、抠像预览、
  暂停、精修 trimap 预览/笔刷/帧间平滑/前后对比、导出取消按钮，
  逐条标了“Phase 1 没做”；2.3 “mask 可换”改成“不可换”，和实现状态
  的说法统一；1.2 “并行数可在设置里改 1-5”改成写死在桥里
  （和 MODEL_MANAGER.md 的说法统一）。
- **R15-2** 导出“尺寸不一样也不写半截文件”是假话：
  `bridge/exporters.py`。以前边写边验，第 5 帧才发现尺寸不对时前面
  4 帧已经写出去了。现在写之前先把所有帧的尺寸对一遍（只读文件头，
  不解像素），PNG 和 EXR 两路都改了。实测：第 2 帧尺寸不对时，
  输出目录里一个文件都没有。
- 旧文案改了 3 处：SPEC 实现状态里“超过 10 秒提示先切段没有提示”
  是错的——桥回 warning、导入页会显示，改成已实现；
  `docs/ARCHITECTURE.md` 补了截取段临时视频、错误码新码、
  三种锁文件的说明；`docs/USAGE.md` 补了帧号相对截取段、截取段抠像
  用临时视频的说明；`docs/TESTING.md` 的 Windows 清单加了导航锁、
  截范围、打点帧越界、MP4 预览尺寸、坏文件名 5 项。
- 回归复读（第 15 轮最后一项）：`git diff` 全读了一遍，修了 3 个新问题——
  下载锁改成尽力而为（建锁失败不再让任务卡在 downloading）；
  `export_mp4_preview` 找第一帧的 glob 漏了 R14-4 的 escape，补上；
  `_synth_matte_input_video` 的 cv2 兜底读不出帧时不再悄悄跳过
  （少一帧后面全错位），直接报错；`getmtime` 加了防并发重导的保护。
- 新增 5 个自动化测试（R13-1 打点帧越界、R14-1 只有音频、
  R14-4 带 `[ ]` 的路径、R15-2 中途尺寸不对不写半截文件、
  R14-3 MP4 预览真实尺寸），57 个测试在系统 Python 和
  OpenEXR 3.5.5 venv 里都全过（系统 Python 跳过 3 个 EXR 相关）。

## 第 16-18 轮：停止按钮 + 按窗口分错误日志 + 三轮人工复查（2026-12-10）

CC 2026-12-10 15:02 决定加真实的“停止”按钮（之前的“不做取消协议”
是同一天 14:25 的决定，15:02 已改成“加”），15:03 又决定每个窗口
都要有“导出日志”按钮（只导出错的，没有就提示、不导空文件）。
做完之后再查三轮：人工检查为主，自动测试只是辅助。

### 第 16 轮：停止按钮 + 导出日志的实现

改了什么（实现位置）：

- 桥 `bridge/mattebox_bridge.py`：长任务（importVideo / sam2Track /
  matanyone2Matte / vitmatteRefine / applyRefined / export）改在
  工作线程里跑，主循环继续读 stdin，`stopTask` 才能在任务跑着的
  时候进来；新方法 `stopTask`（置停止标志 → 杀 runner/ffmpeg →
  等工作线程收尾最多 10 秒）和 `getErrorLog`；新错码 TASK_STOPPED /
  TASK_ALREADY_RUNNING；`_run_interruptible`（ffmpeg 可打断）、
  runner 轮询等（0.2 秒一看停止标志）；`_check_stop` 散在解帧
  cv2 循环、mask 放大循环、应用精修循环、临时视频合成里。
- 桥 `bridge/exporters.py`：新异常 `ExportStopped`，PNG/EXR 逐帧
  查 stop_event，ProRes/MP4 的 ffmpeg 走 `_run_ffmpeg`（有 stop_event
  才用 Popen 轮询，没有就走原来的 `subprocess.run`，旧测试不用改），
  停了删掉半截 MOV/MP4。
- C++ `ui_runtime/cpp/runtime/mattebox_bridge_client.{h,cpp}`：
  新方法 `stopCurrentTask()`（插队发，不占 m_pendingId，15 秒超时）
  和信号 `stopFinished`；回包、超时、桥退出三处 failsafe 解锁
  （停止超时时把任务 id 记成 m_timedOutId，晚到的回包丢掉）。
- C++ 新文件 `ui_runtime/cpp/runtime/mattebox_error_log.{h,cpp}`：
  按窗口记错、导出错；新文件 `ui/pages/mattebox_task_bar.{h,cpp}`：
  停止 + 导出日志两个按钮，五个页共用，不复制五份。
- 五个页：工具栏里加任务栏；长任务请求带 `params["window"]`；
  桥回 TASK_STOPPED 时显示“已停止：……没跑完”，不写“失败”；
  失败时记一条出错日志。抠像页原来置灰的“取消”按钮已删掉，由
  任务栏的“停止”接替。模型管理窗口加“停止下载”（调 cancelDownload）
  和“导出日志”；模板演示页外面包一层工具栏，只放“导出日志”
  （FilesPage 本身一个字没改）。
- 文档：`docs/ARCHITECTURE.md`（停止协议 + 错误日志一节）、
  `docs/USAGE.md`（“中途停止”“导出错误日志”两节）、
  `docs/TESTING.md`（Windows 清单加停止、停止下载、导出日志 3 项）、
  `docs/SPEC-界面与模型.md`（实现状态里的“取消按钮没做”改成已接通）、
  `AGENTS.md`（“没有中途停止的按钮”已过期，改掉）。

人工检查（第 16 轮，桥侧实跑 + C++ 逐行读）：

- NDJSON 实跑：没任务时 stop → idle；导出 120 帧 PNG 跑一半停 →
  TASK_STOPPED、停止回 stopped:true、写出 66 帧（比总数少）；
  停两次 → 第二次 idle；跑完再停 → idle/finished；导入 60 秒
  720p 视频解帧一半停 → TASK_STOPPED、解出 29 帧（共 1500 帧）、
  2 秒后帧数不动、ffmpeg 进程没了；ProRes 导出一半停 →
  TASK_STOPPED、半截 .mov 已删；cancelDownload 空闲时回 ok。
- C++ 逐行读了 `mattebox_bridge_client.{h,cpp}`、
  `mattebox_error_log.{h,cpp}`、`mattebox_task_bar.{h,cpp}`、
  五个页和主窗口的全部改动行：信号槽、QAction 启用/禁用、
  stop 回包先于/晚于任务回包的顺序、failsafe 解锁都对过。
- 发现 2 个 bug，修了 2 个：
  1. `main()` 里给 `_current_task` 赋值，Python 把它当局部变量，
     长任务一接就报 UnboundLocalError、桥崩了（15 个测试全挂）。
     修：`main()` 开头加 `global _current_task`。
     （`bridge/mattebox_bridge.py` 的 main()。）
  2. `_run_ffmpeg` 改成 Popen 后，ProRes 命令形状测试挂了：它 mock
     的是 `exporters.subprocess.run`。修：stop_event 是 None 时
     走原来的 `subprocess.run`，有 stop_event 才用 Popen 轮询。
     （`bridge/exporters.py` 的 `_run_ffmpeg`。）
- 误报 1 个（不是 bug）：停导入后 pgrep 报“ffmpeg 还在跑”，
  查了是 pgrep 把查自己的 shell 算进去了（shell 命令行里有
  `ffmpeg_alive` 和 `long.mp4` 两个词，正则跨行匹配上了）。
  换成匹配 `ffmpeg -y -v error -i /tmp/.../long.mp4` 完整参数后
  再查：没有 ffmpeg 进程，帧数 2 秒不动。已在测试里避开这个坑。

### 第 17 轮：换角度找新 bug（停止 × 导出日志 × 旧功能的交叉点）

- 停在下载一半：加了自动化测试（慢速本地服务器，2MB 文件下到
  一半取消）——状态变 cancelled，.part 留着能续传，正式文件不出现。
  C++ 的“停止下载”按钮调的就是这个 `cancelDownload`。
- 停了马上再开始：加了自动化测试——停完马上重开导出能跑完，
  不会被 TASK_ALREADY_RUNNING 拦下来，半成品被新导出覆盖。
- 停了马上切页：C++ 代码复查——导航锁的解开只认 `taskRunningChanged`，
  任务回包（TASK_STOPPED）里先 `clearTaskRunning()` 再发
  `requestFinished`，停止回包后到，所以点完停止、导航解开、再切页
  的顺序是对的；停止超时 / 桥退出时 failsafe 也解开。Windows 上
  按 TESTING.md 清单实测。
- 导出日志的同时任务还在跑：C++ 读日志文件、桥往里追加，Python
  一次写一行（单次 write），读到的最坏情况是最后一行截断，下次
  导出再读就是整行。没加文件锁：Windows 上记事本打开日志文件
  不锁文件，加锁反而可能把导出卡住。记为已知限制，见下面。
- 日志文件被别的程序占住了导不出来：发现 1 个 bug，修了——
  以前文件在但打不开时 `errorLines` 回空列表，导出会说“这个窗口
  没有出错日志”，是假话。现在先查文件在不在：在就直说“打不开，
  可能被别的程序占住了”；桥的 `getErrorLog` 也一样，回
  `unreadable:true`，不回 `count:0` 骗人。
  （`ui_runtime/cpp/runtime/mattebox_error_log.cpp` 的 `exportLog`、
  `bridge/mattebox_bridge.py` 的 `do_get_error_log`。）
- 关窗口中途留孤儿：代码复查——`closeEvent` 调桥的 `stop()`，
  关 stdin → 桥主循环结束 → 进程退出 → `atexit` 的
  `_kill_current_runner` 杀 runner（现在连 `_current_proc`
  一起杀）。桥被任务管理器强杀时 atexit 不跑，靠 `.runner.pid`
  锁文件在下次跑之前拦下来（R14-8 的老机制，没动）。
- 连点两次停止：加了自动化测试——第一次真停、第二次回 idle，
  不会两次都报 stopped。

### 第 18 轮：文档和代码一致性收尾

- 全仓库 grep “没有中途停止的按钮 / 取消协议 / 取消按钮 Phase 2”：
  剩下的都是历史记录（TEST_REPORT.md 旧轮次的原文、代码注释里
  “以前是置灰的取消按钮”这种说明），正文里的都改掉了：
  `docs/ARCHITECTURE.md`、`docs/USAGE.md`、`docs/TESTING.md`、
  `docs/SPEC-界面与模型.md`、`README.md`、`docs/MODEL_MANAGER.md`、
  `AGENTS.md`、`ui_runtime/cpp/runtime/mattebox_bridge_client.h`、
  `ui_runtime/cpp/ui/controls/side_navigation.h`。
- 对过：停止按钮在 5 个页 + 模型管理（停止下载）+ 模板演示
  （只有导出日志，没有停止按钮，因为没有 AI 任务）；
  导出日志按钮在 7 个窗口都有，位置都在工具栏明面上；
  `stopTask` / `getErrorLog` / TASK_STOPPED / TASK_ALREADY_RUNNING
  在桥、C++、文档三处写法一致；“停止也记一条 TASK_STOPPED 日志”
  在 ARCHITECTURE.md 和 USAGE.md 里都写清了。
- 自动测试：68 个全过（系统 Python，3 个 EXR 跳过）；venv 没重跑
  （只加了停止/日志/下载取消测试，不碰 EXR）。
- 人工复查了本轮全部改动行（`git diff` 全读）：C++ 新文件
  `mattebox_error_log.{h,cpp}`、`mattebox_task_bar.{h,cpp}`、
  桥的 `_run_interruptible` / 工作线程分发 / `do_stop_task` /
  `do_get_error_log`、五个页的接线、主窗口的模型管理和模板演示包装。

### 第 16-18 轮没修的（写清原因和位置）

1. **C++ 没编译过**（第 9 轮遗留，仍未修）：本机没有 Qt6 开发包，
   第 16-18 轮所有 C++ 改动只做了人工复查（逐行读 diff、括号平衡、
   信号槽、Qt 写法对过），没编过、没跑过。
   Windows 上按 `docs/TESTING.md` 先编译再测。停止按钮和导出日志
   按钮的界面行为（亮不亮、点下去状态栏写什么、保存框弹不弹）都在
   这一项里，桥侧的停止/日志已实跑验证，界面侧只剩 Windows 实测。
2. **导出日志的同时任务还在跑，最后一行可能截断**（第 17 轮发现，
   没修）：C++ 读日志文件时桥可能正在追加一行，读到的最后一行
   可能是不完整的，下次导出再读就是整行。没加文件锁（Windows 上
   记事本打开不锁文件，加锁反而可能卡住导出）。影响很小：导出的
   文件里最多最后一行少几个字。
3. **B6 / B13 / runner stdout / MatAnyone2 文件名 / 休眠 / 文件名超长**
   （第 10-15 轮遗留，仍未修）：见下面“第 10-15 轮没修的”第 3-8 项。
4. **停止时 runner 忽略 SIGTERM 要等 3 秒才 SIGKILL**：
   `bridge/mattebox_bridge.py` 的 `_kill_current_proc` 先 terminate
   等 3 秒，不死再 kill。torch 的 runner 一般收到 SIGTERM 就退，
   3 秒是上限不是每次都要等。没改成更短：杀太急可能留半写文件，
   3 秒是稳妥值。
5. **超时后桥里还在跑的旧任务，界面上停不掉**（第 18 轮复查发现，
   第 19 轮已修，不再是遗留）：长任务超时（10-60 分钟）后导航已解开、
   停止按钮也灰了，但桥还在跑那个旧任务，`stopCurrentTask` 要求
   `m_pendingId != -1` 所以发不出去。修法：`stopCurrentTask` 改成
   `m_pendingId == -1 && m_timedOutId == -1` 才返回 false，超时后
   也能对着还在跑的旧任务发 stopTask。
   （`ui_runtime/cpp/runtime/mattebox_bridge_client.cpp`）

### 第 10-15 轮没修的（写清原因和位置）

1. **C++ 没编译过**（第 9 轮遗留，仍未修）：本机没有 Qt6 开发包，
   第 10-15 轮所有 C++ 改动只做了人工复查（逐行读 diff、括号平衡、
   信号槽、Qt 写法对过），没编过、没跑过。
   Windows 上按 `docs/TESTING.md` 先编译再测。
2. **Phase 1 没有中途停止的按钮**（第 16-18 轮已解决，不再是遗留）：
   CC 2026-12-10 15:02 决定加真实的“停止”按钮，见上面第 16 轮。
   抠像页原来置灰的“取消”按钮已删掉，由工具栏的“停止”接替。
3. **B6 的真实行为没验证**（第 9 轮遗留）：桥会把代理 mask 放大回
   原片尺寸，但真实 MatAnyone2 拿到尺寸不一致的 mask 时是报错、
   对齐还是自动缩放，只能在 Windows 上真跑一次才知道。
4. **B13 节流后的进度粒度**（第 9 轮遗留）：0.5 秒一发是经验值，
   没在真实大文件下载上测过。
5. **runner 的 stdout 干净程度没验证**（第 9 轮遗留）：`run_runner`
   取 stdout 最后一行当 JSON，如果某个库把进度打到 stdout，成功任务
   也可能报 `RUNNER_BAD_OUTPUT`。只能在 Windows 上真跑模型时看。
   （R11-4 只修了 stdout 无限增长，没修这个假设。）
6. **MatAnyone2 输出文件名格式假设**（第 9 轮遗留）：桥假设 runner
   在 out_dir 平铺写 `fg_%04d.png` / `alpha_%04d.png`，要真跑一次才确认。
   （第 13 轮确认了：即使数字位数不一样，`_expand_pattern` 的 glob
   也找得到，不会丢帧；但文件是不是平铺、是不是这两个前缀，
   仍要真跑确认。）
7. **电脑休眠再醒**（第 14 轮遗留）：见第 14 轮“没修”一节。
8. **文件名超长（Windows 260 字符上限）**（第 14 轮遗留）：
   见第 14 轮“没修”一节。

## 第 19-21 轮（2026-12-10，CC 要求继续人工检查）

人工读代码找 bug 为主，自动测试只是辅助。`py_compile` 全过；
测试重跑一遍作参考：系统 Python 74 个测试，74 通过，3 跳过
（没装 OpenEXR，跳过 EXR 相关 3 个；第 16-18 轮是 68 个，
本轮新增 6 个回归测试，见下面）。

第 19-21 轮新增 6 个测试：半截临时视频不复用（`_synth` 帧数校验，
`test_synth_matte_input_rejects_partial_tmp`）、换短片再合并时
清掉旧帧（`test_apply_refined_clears_stale_merged`）、空日志文件
不算“打不开”（`test_get_error_log_empty_file_not_unreadable`）、
取消下载后立刻重下（`test_cancel_then_restart_same_model`）、
旧线程收尾不踢掉队列里的新任务
（`test_old_thread_finish_does_not_kick_new_task`）、混进的文件
不被数成帧（`test_expand_pattern_ignores_stray_files`，第 21 轮
核对时发现的 R20-7）。

### 第 19 轮：回归复查停止按钮 + 导出日志（刚加的功能）

逐个复查了每个页面的停止按钮、桥的 `stopTask`、工作线程、
failsafe 解锁、半成品处理（PNG/EXR 留不完整帧、ProRes/MP4 删半截文件、
原片不删），和每个窗口的导出日志（按窗口分开记、只记出错的、文件名、
空日志提示、文件打不开时直说、用户点的停止也记一条）。还逐行复查了
第 16-18 轮的 3 个修复（UnboundLocalError、ProRes mock、日志打不开），
3 个修复本身没错，但复查挖出下面 8 个新 bug（R19-1 ~ R19-8），全修了：

1. **R19-1 桥崩溃重启后发不出任何请求**（最严重）：
   `MatteboxBridgeClient::onProcessFinished` 没清 `m_timedOutId`，
   桥重启后 `sendRequest` 还以为旧任务在跑，永远拒掉新请求
   （“上一个任务超时了，等它跑完再点”），只能重启软件。
   修：`onProcessFinished` 里 `m_timedOutId = -1`（旧任务跟着桥一起
   死了，再也不会回包）。
   （`ui_runtime/cpp/runtime/mattebox_bridge_client.cpp`）
2. **R19-2 超时后桥里还在跑的旧任务停不掉**（第 16-18 轮“没修的”第 5 项，
   本轮修掉）：`stopCurrentTask` 要求 `m_pendingId != -1`，超时后它
   已经是 -1，发不出去。修：`m_pendingId == -1 && m_timedOutId == -1`
   才返回 false，超时后也能停旧任务。
   （`ui_runtime/cpp/runtime/mattebox_bridge_client.cpp`）
3. **R19-3 没带 id 的回包被当成停止回包**：`handleLine` 里
   `id = obj["id"].toInt(-1)`，桥回 `{"id": null, ...}`（它自己收到坏
   JSON 时就这么回）时 id=-1，正好撞上“没在停”的 `m_stopId=-1`，
   白白发一个 `stopFinished`，页面以为用户点了停止。修：id < 0 的行
   直接忽略并报桥错；`m_stopId` / `m_timedOutId` 的比较都先判 `!= -1`。
   （`ui_runtime/cpp/runtime/mattebox_bridge_client.cpp`，
   头文件里 `m_timedOutId` 的注释同步写清“桥退出时清掉”。）
4. **R19-4 半截临时视频被复用**：`_synth_matte_input_video` 只比
   mtime，上次拼到一半被停掉的半截文件 mtime 比帧还新，直接复用，
   抠出来是坏片还不报错。修：复用前用 ffprobe 数帧数，对不上就重拼；
   拼失败/被停掉时把半截文件删掉（ffmpeg 路和 OpenCV 兜底路都删）。
   回归测试 `test_synth_matte_input_rejects_partial_tmp`。
   （`bridge/mattebox_bridge.py`，`_matte_input_valid` / `_remove_quiet`）
5. **R19-5 合并目录里留旧帧**：`do_apply_refined` 换个更短的片子再点
   “应用到导出”，上次合并的多余帧还留在 `refined_merged/` 里，导出
   按 pattern 展开时会把它们也算进去，帧数对不上。修：合并前先清掉
   目录里已有的 `alpha_*.png`。回归测试
   `test_apply_refined_clears_stale_merged`。
   （`bridge/mattebox_bridge.py`，`do_apply_refined`）
6. **R19-6 空日志文件误报“打不开”**：桥的 `do_get_error_log` 只要文件在
   就报 `unreadable`，空文件（真没出过错）导出时会说“打不开”；
   C++ 的 `exportLog` 也一样（文件在就报打不开）。修：两边都改成
   “能打开但没行 = 真没出过错”，只有打开真的失败才报打不开
   （文件正好在两次检查之间被删掉不算打不开）。
   回归测试 `test_get_error_log_empty_file_not_unreadable`。
   （`bridge/mattebox_bridge.py`，`do_get_error_log`；
   `ui_runtime/cpp/runtime/mattebox_error_log.cpp`，`exportLog`）
7. **R19-7 导出写失败不检查**：C++ 的 `exportLog` 写文件不查返回值，
   磁盘满了写到一半断了，还会回“已导出 N 条”，用户拿着半截文件
   以为全导出来了。修：每行查返回值，写完再 flush + 查 error()，
   失败就直说文件不完整、腾地方再试。
   （`ui_runtime/cpp/runtime/mattebox_error_log.cpp`，`exportLog`）
8. **R19-8 导航锁的提示没提停止按钮**：锁住时 tooltip 和 toast 只写
   “跑完才能切页”，用户不知道点“停止”能主动解开，会干等最长 60 分钟。
   修：导航按钮 tooltip、设置按钮 tooltip、主窗口两处 toast 都改成
   “任务进行中：点“停止”停掉它再切页，或等它跑完。”；
   `docs/ARCHITECTURE.md` 和 `docs/USAGE.md` 里的旧文案同步改掉。
   （`ui_runtime/cpp/ui/controls/side_navigation.cpp/.h`、
   `ui_runtime/cpp/ui/windows/mattebox_main_window.cpp`、
   `docs/ARCHITECTURE.md`、`docs/USAGE.md`）

### 第 20 轮：换新角度找 bug（多任务并发 / 文件系统 / 用户误操作）

1. **R20-1 取消下载后立刻重下，报错“另一个 MatteBox 正在下”**：
   旧线程还没退出（卡在读数据上，最长 60 秒），锁还在自己进程手里，
   以前直接把自己当成别人报错。修：锁里是自己进程的 PID 时，等旧线程
   收尾放锁，最长 65 秒；等的时候用户又点了取消就直接停，别傻等。
   回归测试 `test_cancel_then_restart_same_model`（本地慢速服务器实测，
   取消后立刻重下能下完）。
   （`bridge/download_manager.py`，`_run_inner`）
2. **R20-2 旧线程收尾把队列里的新任务踢掉**：`_task_finished` 按 id
   从队列里删，取消后立刻重下、新任务排了队，旧线程收尾时把新任务
   踢出队列，新任务永远卡在 queued，界面看着在排队其实永远轮不到它。
   修：只认当前任务对象（`_tasks[id] is task`）才从队列里删。
   回归测试 `test_old_thread_finish_does_not_kick_new_task`。
   （`bridge/download_manager.py`，`_task_finished`）
3. **R20-3 日志文件不设上限**：跑得久的任务会把 `logs/<窗口>.log`
   一直写大，撑满日志目录。修：单个窗口的日志超过 1MB 时截到最后
   1000 行（写临时文件再换名，换名是原子的；C++ 界面也往同一个文件
   里追加，换名那一瞬间它可能追加到旧文件上丢一行——丢的是日志行，
   不是业务数据，可以接受）。
   （`bridge/mattebox_bridge.py`，`_log_error`；
   `docs/ARCHITECTURE.md` 同步写清 1MB 上限。）
4. **R20-4 没写入权限报含糊的 INTERNAL_ERROR**：输出目录只读/没权限
   时，以前报 `INTERNAL_ERROR`，用户不知道是权限问题。修：长任务和
   短请求两处 `OSError` 处理都加 `EACCES` 分支，报 `NO_WRITE_PERMISSION`，
   讲清“换个能写的地方，或者右键文件夹看一下是不是只读/被占住了”。
   （`bridge/mattebox_bridge.py`，`_run_task` 和 `main()`）
5. **R20-5 导出目录填成了一个已有的文件**：比如误选了视频文件当输出目录，
   以前要等写文件时才炸成含糊的错。修：`_validate_export_params` 里
   `os.path.isfile(out_dir)` 直接报“导出目录不是文件夹，是一个文件”。
   （`bridge/mattebox_bridge.py`，`_validate_export_params`）
6. **R20-6 停止按钮连点提示写错**：已经在停了、第 2 下点进来时显示
   “没有正在跑的任务，不用停。”，是错的：任务还在停，只是还没停下来。
   修：`onStopClicked` 先判 `isStopInProgress()`，显示“正在停止，
   请稍等…”。（平时点过一次按钮就禁用了，这里是防键盘/重复事件钻进来。）
   `docs/USAGE.md` 里“连点两次提示没有正在跑的任务”的旧写法同步改掉。
   （`ui_runtime/cpp/ui/pages/mattebox_task_bar.cpp`、`docs/USAGE.md`）
7. **R20-7 帧文件夹里混进的文件被数成一帧**（第 21 轮核对时发现，
   当时报告里写的“不影响”是错的）：`_expand_pattern` 把 `%04d` 换成
   `*`，`frame_0005_backup.png` 也会被 `frame_*.png` 匹配进来，多算一帧，
   导出报帧数对不上；`_extract_frames_inner` 清旧帧时还会把用户的
   备份文件删掉。修：`_expand_pattern` 只认纯数字帧号（`%04d` 还原成
   `\d+` 的正则再过一遍，位数不限）；`_synth` 计数、
   `_extract_frames_inner` 清旧帧、`do_apply_refined` 读精修帧和清合并
   目录都改成走 `_expand_pattern`；MatAnyone2 runner 数 fg/alpha 时也
   只认 `^(fg|alpha)_\d+\.png$`。回归测试
   `test_expand_pattern_ignores_stray_files`。
   （`bridge/mattebox_bridge.py`，`_expand_pattern` / `_synth_matte_input_video` /
   `_extract_frames_inner` / `do_apply_refined`；
   `modules/matanyone2/runner.py`）

第 20 轮还逐项核对过、没发现问题的（写下来，免得下次又查一遍）：

- 同时跑抠像又点导出：桥一次只接一个长任务，第二个回
  `TASK_ALREADY_RUNNING`；导航锁住也点不了别的页。没问题。
- 同时下两个模型又点停止下载：下载走后台线程，不占长任务名额；
  `cancel` 只停指定的模型，另一个继续下。没问题。
- 停止一个任务马上开始另一个：`_run_task` 的 finally 里清 `_current_task`，
  停完再发新任务能跑（测试 `test_stop_then_restart_immediately` 覆盖）。
  没问题。
- 两个窗口同时导出日志：桥和 C++ 各自按窗口分文件读，读的是不同文件；
  同一个窗口连点两次导出：第二次读到的还是同一份内容，不会写坏。
  没问题（只剩第 16-18 轮遗留的“最后一行可能截断”，见下）。
- 输出目录不存在：导出参数校验里 `os.makedirs(out_dir, exist_ok=True)`，
  不存在就建；建不出来（比如父目录是文件）会报 OSError，现在按
  R20-4 报 `NO_WRITE_PERMISSION` 或 `DISK_FULL`，不再是含糊的错。
  没问题。
- 模型文件夹是快捷方式/符号链接：`listModules` 用 `os.path.isdir`，
  符号链接指向的目录算在内，能正常用；断掉的链接算不在，报
  `MODULE_NOT_INSTALLED`，不假装能用。没问题。
- 临时视频文件删不掉：`_remove_quiet` 删不掉就算了，不盖掉真正的错；
  删不掉时下次复用前有 ffprobe 帧数校验（R19-4），不会复用坏文件。
  没问题。
- 帧文件夹里混进别的文件：开始以为没问题，核对时发现是真 bug——
  `_expand_pattern` 把 `%04d` 换成 `*`，`frame_0005_backup.png`
  也会被数成一帧，导出报帧数对不上。已修（见下面 R20-7）：
  `_expand_pattern` 只认纯数字帧号；`_synth` 计数、
  `_extract_frames_inner` 清旧帧、`do_apply_refined` 读精修帧和清合并
  目录、MatAnyone2 runner 数 fg/alpha 都改成走这条路。
  回归测试 `test_expand_pattern_ignores_stray_files`。
- 导入同一个视频两次：第二次导入重建帧文件夹，覆盖旧帧；`_synth`
  的复用判断按最新帧 mtime + 帧数校验，旧临时视频对不上就重拼。
  没问题。
- 粗选点了背景当前景：界面上是用户自己的选择，桥不拦；跟踪会按那个
  点去跟，结果不对用户自己能看出来重选。没问题（不替用户判断对错）。
- 精修选了没有 alpha 的帧：`modules/vitmatte/runner.py` 入口先查
  image/mask 文件在不在，缺了直接报错退出，桥回 `RUNNER_FAILED`，
  不静默跑。没问题（错码是通用的 `RUNNER_FAILED`，没有专门的
  `NO_ALPHA`——第 21 轮核对时发现之前记的 `NO_ALPHA` 不存在，
  已按实际改过来）。
- 导出选了空目录：空目录不是错，导出往里写文件；选成文件才报错
  （R20-5）。没问题。
- 模型管理里重复点下载：`start` 里已有任务时返回旧任务对象，不会
  起两个线程下同一个模型。没问题。

### 第 21 轮：最终核对（文档与代码逐条对）

核对了 `README.md`、`docs/USAGE.md`、`docs/EXPORT.md`、
`docs/MODEL_MANAGER.md`、`docs/ARCHITECTURE.md`、
`docs/SPEC-界面与模型.md` 里停止按钮、导出日志、导航锁、置灰的写法，
改掉 4 处假话/旧文案：

1. `docs/ARCHITECTURE.md`：导航锁 tooltip 旧文案“跑完才能切页”→
   新文案；停止协议补“超时后点停止也能发”和“桥退出时清 `m_timedOutId`”；
   错误日志补“空文件算没有出错日志”和“写失败直说不完整”和“1MB 截断”。
2. `docs/USAGE.md`：导航锁 tooltip 旧文案→新文案；“连点两次提示没有正在跑
   的任务”→新行为（按钮已禁用，万一点上提示“正在停止，请稍等…”）。
3. `README.md`：测试清单里“C++ 页面置灰（缺模块藏起对应页）”→
   “缺模块的页置灰、不是藏起来”（藏是第 10-15 轮之前的旧行为）。
4. 本报告第 16-18 轮“没修的”第 5 项（超时后停不掉）→ 标记为第 19 轮已修。
   第 5 轮“其他检查”里的“手写文件都在 1500 行以内（桥 739 行）”是
   第 5 轮当时的历史记录，不改历史；现状写在这里：桥现在 1809 行，
   超了 1500 行，已按模板规矩在 `dev/config/source_ownership.json`
   里做 hash 钉住的责任审计（sha256 `6bac9860…cd09`，上限 1850 行，
   再长就先把停止/日志 helper 拆到 `bridge/task_control.py`）。
   ——这条在第 22-23 轮已作废：CC 2026-12-10 15:45 指出本来就该
   按职责拆文件，不该往一个文件里堆代码、更不该拿 hash 审计凑数，
   桥已拆开，审计条目已删，见下面“第 22-23 轮”。

### 第 19-21 轮没修的（写清原因和位置）

1. **C++ 没编译过**（第 9 轮遗留，仍未修）：本机没有 Qt6 开发包，
   第 19-21 轮所有 C++ 改动只做了人工复查（逐行读 diff、括号平衡、
   信号槽、Qt 写法对过），没编过、没跑过。
   Windows 上按 `docs/TESTING.md` 先编译再测。停止按钮、导出日志、
   导航锁 tooltip、超时后停止的界面行为都在这一项里，桥侧已实跑验证，
   界面侧只剩 Windows 实测。
2. **导出日志的同时任务还在跑，最后一行可能截断**（第 17 轮遗留，
   仍未修）：C++ 读日志文件时桥可能正在追加一行，读到的最后一行
   可能是不完整的，下次导出再读就是整行。没加文件锁（Windows 上
   记事本打开不锁文件，加锁反而可能卡住导出）。影响很小：导出的
   文件里最多最后一行少几个字。
3. **B6 / B13 / runner stdout / MatAnyone2 文件名 / 休眠 / 文件名超长**
   （第 10-15 轮遗留，仍未修）：见上面“第 10-15 轮没修的”第 3-8 项。
4. **停止时 runner 忽略 SIGTERM 要等 3 秒才 SIGKILL**（第 16-18 轮遗留，
   仍未修）：`bridge/task_control.py` 的 `_kill_current_proc` 先
   terminate 等 3 秒，不死再 kill（第 22 轮拆分后搬了家，逻辑没变）。
   torch 的 runner 一般收到 SIGTERM
   就退，3 秒是上限不是每次都要等。没改成更短：杀太急可能留半写文件，
   3 秒是稳妥值。
5. **日志截断和 C++ 追加的竞态**（第 20 轮新发现，写清了影响，没修）：
   桥把日志截到最后 1000 行时是写临时文件再换名，C++ 界面如果正好
   在换名那一瞬间追加，会追加到旧文件上丢一行。丢的是日志行，
   不是业务数据，影响很小，没加跨进程文件锁（Windows 上记事本打开
   不锁文件，加锁反而可能卡住导出，和第 2 项同一个原因）。

## 第 22-23 轮：按职责拆分（2026-12-10，CC 要求）

起因：CC 2026-12-10 15:45 指出，`bridge/mattebox_bridge.py` 长到
1809 行是本来就该按职责拆文件、不该往一个文件里堆代码；
`dev/config/source_ownership.json` 里 hash 钉住的责任审计
（sha256 `6bac9860…cd09`，上限 1850 行）是 workaround，不是修法。
同日 15:46 又追问：除了桥，还有别的分得不对的文件吗？以后怎么维护？
所以这一轮两件事一起做：拆桥 + 全仓库文件分工审计。

### 拆了什么（接口不变，C++ 不用改）

桥 1809 行 → 10 个文件，最大 567 行（`bridge/` 详见
`docs/ARCHITECTURE.md`“文件分工表”）：`mattebox_bridge.py` 只剩
331 行 NDJSON 协议（读请求、分发、回 JSON）；任务控制
`task_control.py`（423 行）、错误日志 `error_log.py`（88 行）、
视频进出 `video_io.py`（567 行）、导出校验 `export_validation.py`
（269 行）、共用基础 `common.py`（261 行）；`models_catalog.py`、
`download_manager.py`、`trimap.py`、`exporters.py` 本来就是分开的，
没动。NDJSON 方法名、请求/回包形状、错误码全部没变。

C++ 页面 886 + 1287 行 → 一页两个文件（`.h` + `.cpp`），最大
499 行：导入 `mattebox_page_import.*`（263 行）、粗选
`mattebox_page_select.*`（499 行）、抠像 `mattebox_page_matte.*`
（441 行）、精修 `mattebox_page_refine.*`（441 行）、导出
`mattebox_page_export.*`（363 行），共用件
`mattebox_page_shared.*`（157 行）；旧 `mattebox_pages.h` 改成
只 include 五个页头的薄 umbrella，旧代码的 include 不用改；
`CMakeLists.txt` 已更新成 6 个新文件。`mattebox_main_window.cpp`
597 行只管主窗口壳，一件事，没拆。

### 人工检查（本轮主角，测试只做参考）

拆的时候逐段搬、逐段对：每个搬走的函数都读了一遍，查 import、
查循环引用、查漏搬/重搬、查切分边界串位。C++ 侧没编过（本机无 Qt6，
见“没测过的”），所以多做了三道机械检查：新旧文件方法清单 79 个
一个不少、一个不多；13 个新文件括号全部平衡；每个页头用到的成员
类型、每个 cpp 用到的 Qt 类逐个对 include。

### 拆分过程发现并修掉的问题（7 个）

1. **拆分脚本切分边界串位**（3 处）：`task_control.py` 里多了一段
   错误日志的常量（`_run_interruptible` 切片越界）；`common.py`
   末尾多了 `_PREFIX_BAD`（`_as_float` 切片越界，本该只在
   `export_validation.py` 里）；`export_validation.py` 末尾多了
   下载管理器的单例（`_expand_pattern` 切片越界）。都删掉了。
2. **下载单例的两行赋值漏搬**：`_download_manager = None` /
   `_download_lock = threading.Lock()` 因为行号偏移没搬过来，
   `downloadModel` 一调就 `NameError`。补回去了。
3. **漏了 3 个 import**：`BridgeError`、`model_path`（common）、
   `list_exr_compressions`（exporters）。冒烟测试抓到的，补上了。
4. **两个测试直接调搬走的名字**：`b._synth_matte_input_video`、
   `b.LOG_DIR` 在 `mattebox_bridge.py` 里没了。桥里重新导出
   这两个名字做兼容；`LOG_DIR` 的 monkey-patch 改打到新家
   `error_log.LOG_DIR` 上（打到桥上不生效，因为字符串是不可变对象，
   桥里改绑定影响不到 `error_log` 模块）。
5. **`bridgeErrorText` 两份实现行为一样、写法不一样**：A 版先取
   `code` 存变量，B 版直接 `.arg(...)` 里取；都是“有 message 用
   message，没有用 code”。统一留 A 版，行为没变。
6. **头文件缺前置声明**（旧代码就缺，C++ 从没编过，拆的时候顺手补）：
   `mattebox_page_import.h` 缺 `QDragEnterEvent` / `QDropEvent`，
   `mattebox_page_refine.h` / `mattebox_page_select.h` 缺
   `QShowEvent`。都是 override 声明里的指针参数，缺了编不过。
7. **include 剪裁漏了 `QMimeData`**：`importVideo` 里
   `event->mimeData()->urls()` 要 `QMimeData` 的完整定义，但类型名
   没出现在正文里，按 token 剪裁时漏掉了。补回去了；其余按 token
   剪裁漏的（`QKeySequence` / `QList` / `QPoint` / `QSize` /
   `QPen` / `QPaintEvent` / `QColor`）也一并补了。

### 审计结论（全仓库，见 ARCHITECTURE.md 文件分工表）

- MatteBox 自己的文件现在最大 597 行（主窗口），全部在 800 行以内，
  一个文件一件事，不用再拆。
- 模板原样的文件不动：`dev/tests/` 13 个 1500–1718 行的测试文件、
  `window_folder_tabs.cpp`（1539 行）、`file_browser.cpp`（1522 行）、
  `windowing/imported/external_shadow_controller.cpp`（1647 行），
  加 `dev/third_party/` 12 个厂商文件（最大 7094 行）。拆了会跟
  上游模板对不上；`source_ownership.json` 里剩下的 15 条审计全是
  模板的，MatteBox 自己的桥那条已删掉。
- 防复发：`tests/test_bridge.py` 新增
  `test_no_bridge_file_over_1000_lines`，桥里任何文件超 1000 行
  测试就失败；以后加功能先拆文件，别等行数报警。

### 自动测试结果（参考）

- 系统 Python：75 个测试，12.8 秒，OK（3 个 EXR 测试跳过，本机
  没装 OpenEXR，和以前一样）。
- venv（含 OpenEXR 3.5.5）：75 个测试，12.4 秒，OK，0 跳过。
- 冒烟：6 个 NDJSON 方法（ping / listExrCompressions / stopTask /
  getErrorLog / getModelStatus / 未知方法）逐个调过，回包形状和
  拆分前一致，`METHOD_UNKNOWN` 也正常。
- C++ 拆分没编过（本机无 Qt6）：只做了上面的人工 + 机械检查，
  Windows 上按 `docs/TESTING.md` 先编译再测。

## 第 24-26 轮：复查拆分 + 新角度 + 最终核对（2026-12-10）

（CC 2026-12-10 15:59 又叫了三轮；拆分那轮已占 22-23 号，这里顺延为
24-26。人工读代码为主，测试只做参考。）

### 第 24 轮：回归复查拆分后的文件（修 4 个）

逐个读了桥 10 个文件和 C++ 五个页面 + shared + 桥客户端 + 主窗口。
拆分过程修的 7 个问题逐个复查过，确认修对了、没修出新问题；
CMakeLists 里 6 个新文件都在，旧 `mattebox_pages.h` 薄 umbrella
的 5 个 include 都在，头文件声明的方法和 cpp 里定义的方法逐个对过，
没有声明了没定义的（`pointClicked` 是 signal，不在 cpp 里，正常）。

1. **R24-1（最严重）`downloadModel` 一调就 NameError**：
   `bridge/mattebox_bridge.py:131` 的 `do_download_model` 用了
   `by_id`，拆分后没把它加进 import 列表（`from common import ...`
   里没有 `by_id`）。任何下载请求都会在 `main()` 里被通用
   `except Exception` 吞成 INTERNAL_ERROR，模型管理里的下载按钮
   实际是坏的。复现确认过（调两次都是 `NameError: name 'by_id'
   is not defined`）。已修：import 里加上 `by_id`；回归测试
   `test_download_model_unknown_and_gated`（不认识的模型报
   MODEL_UNKNOWN，门控模型报 MODEL_GATED，都不再是 INTERNAL_ERROR）。
   为什么 75 个测试一直没露馅：测试只测了 DownloadManager 本身，
   没人调过桥的 `downloadModel` 方法。
2. **R24-2 `METHODS` 字典重复定义了两遍**：`mattebox_bridge.py`
   206 行和 227 行各一份内容一样的 `METHODS = {...}`，第二份
   盖掉第一份，行为没变，但是死代码、以后改一边漏一边一定会出事。
   已修：删掉第二份，只留一份。
3. **R24-3 帧数又被裸 glob 多算**：R20 修 `_expand_pattern` 只认
   纯数字帧号，但 `_extract_frames_inner` 最后数帧（video_io.py:274）
   和 `do_sam2_track` 的范围校验（video_io.py:297）还用裸
   `glob "frame_*.png"`，帧文件夹里混进 `frame_0005_backup.png`
   会被多算一帧：导入页报的帧数比实际多，打点帧本该超范围也被
   放过去。已修：两处都改走 `_expand_pattern`；回归测试
   `test_sam2_track_stray_file_does_not_inflate_frame_count`
   （2 帧真帧 + 1 个备份文件，frame_idx=2 必须还是 PARAM_INVALID）。
4. **R24-4 停止时 `task["thread"]` 可能是 None**：
   `task_control.py` 的 `do_stop_task` 直接 `task["thread"].join()`。
   NDJSON 主循环里这个空档到不了（建记录和起线程在同一次请求处理里），
   但直接调会报 `AttributeError`，停止按钮等于点了个错。已修：
   先取出来判 None，没线程就当已经停了；回归测试
   `test_stop_task_with_thread_not_yet_assigned`。

### 第 25 轮：新角度——模块边界 / 长时间运行 / Windows 差异（修 3 个）

1. **R25-1（最严重）下载的大小校验单位错了，下完的模型会被删掉**：
   目录里 `size_mb` 是十进制 MB（实测：sam2.1_hiera_tiny.pt
   156,008,466 字节 ≈ 156.0 MB，large 898,083,611 字节 ≈ 898.1 MB，
   matanyone2.pth 141,429,115 字节 ≈ 141.4 MB），但
   `download_manager.py` 里 `total` 和大小校验都按
   `size_mb * 1024 * 1024`（MiB）算，预期值比真实文件大 4.6%。
   B11 把容差收紧到 max(1MB, 2%) 之后，每个下完的模型都会被当成
   “大小不对”删掉、报 error——下载功能实际是坏的。测试一直没露馅
   是因为测试里 `size_mb` 是按 MiB 造的假数据（`len/1024/1024`）。
   已修：`total`、预期字节数、报错里的 MB 显示全部改成
   1000*1000；`models_catalog.py` 字段说明写明“十进制 MB，别改成
   1024*1024”；三个测试里的假数据改成 `/1000000`；回归测试
   `test_size_mb_is_decimal_mb`（60MB 真文件 + 十进制 size_mb=60
   必须下完；按旧 MiB 算法差 2.9MB，超过容差，会被删掉）。
2. **R25-2 桥的重启计数永不归零**：`mattebox_bridge_client.cpp`
   的 `m_restarts` 只加不减，一次意外退出+重启之后，整个会话里
   再崩就不会再重启，桥死了 AI 功能一直用不了，只能重启软件。
   已修：记下每次启动的时间，上次启动后活了超过 10 秒才崩，
   计数归零、这次崩还能再重启一次；10 秒内就崩的不归零，最多
   重启一次，防启动就崩时无限起进程（直接在 `start()` 里归零
   是错的，会把死循环的保护也拆掉）。
3. **R25-3 导出器和 SAM2 runner 还在用裸 glob**：`exporters.py`
   的 MP4 预览/ProRes 存在性检查和 `modules/sam2/runner.py`
   的进度总数都用裸 `*.png`，备份文件会被算进去。已修：导出器
   加 `_pattern_files`（和 `common._expand_pattern` 同一条规矩，
   只认纯数字帧号），SAM2 runner 只数 `frame_<纯数字>.png`；
   回归测试 `test_pattern_files_ignores_stray_files`。
   MatAnyone2 runner 早就只认 `^(fg|alpha)_\d+\.png$`，不用改。

本轮逐项核对过、没发现问题的：
- 模块边界：桥 10 个文件互相只调公开名字，没有循环 import
  （common 不依赖任何桥文件；task_control/video_io/export_validation
  只依赖 common + task_control）；错误码仍在各文件就地定义、
  `ARCHITECTURE.md` 里集中列，没散；日志目录只在 `error_log.py`
  里定义（`LOG_DIR`），桥入口只是重新导出它做兼容。
- 长时间运行：runner 的 stdout 只留最后 500 行、stderr 只留最后
  200 行，不会把内存吃光；SAM2 的 PROGRESS 一帧一行（1500 帧
  的片子约 1500 个事件，不会刷爆界面，B13 那种 13800 个事件是
  下载才有的）；停止、导出日志、切页锁、超时在第 16-21 轮已验证过。
- Windows 差异：Python 侧路径全是 `os.path.join`，ffmpeg/ffprobe
  用参数列表调（不用 shell），中文/空格/括号路径不会被拆开；
  C++ 侧找 Python 按 `runtime/common/python.exe` → 系统 python3 →
  python 的顺序（`main.cpp`）；导出前缀校验里 `os.sep` 在 Windows
  上是 `\`，`/` 仍被 `_PREFIX_BAD` 拦住。长文件名超 260 字符
  仍是已知未验证项（见下“没修的”）。

### 第 26 轮：最终核对（文档与代码逐条对）

- `docs/ARCHITECTURE.md` 文件分工表逐项对过实际行数：本轮修完后
  桥入口 331→310 行、task_control 423→430、video_io 567→571、
  exporters 368→374、models_catalog 240→244、download_manager
  467→476，C++ 桥客户端 130/353→136/368，测试文件 test_bridge
  525→556、test_stop 276→291、test_download_manager 328→372、
  test_export 229→243——表里全部按新行数改过来了。MatteBox 自己的
  文件仍最大 597 行（主窗口），全部在 800 行以内；桥里任何文件超
  1000 行测试就失败（`test_no_bridge_file_over_1000_lines` 还在，
  跑过、能拦住）。
- 文档假话改了 2 处：`ARCHITECTURE.md`“桥意外退出：最多重启一次”
  →“一次崩溃最多重启一次，活过 10 秒计数归零”（R25-2 之后旧写法
  是错的）；桥客户端表行里的“重启一次”同步改成新说法。
  README 里“停止下载按钮已接通”在 R24-1 之前实际是假话（桥的
  downloadModel 一调就 NameError），现在修好了，写法不用改。
- `py_compile` 全过（桥、下载器、4 个 runner、trimap、导出器、测试）。

### 自动测试结果（参考）

- 系统 Python：**80 个测试，13.7 秒，OK（3 个 EXR 测试跳过，本机
  没装 OpenEXR，和以前一样）**；之前 75 个，本轮新增 5 个回归测试。
- venv（含 OpenEXR 3.5.5）：**80 个测试，13.4 秒，OK，0 跳过**。
- 4 个 Python bug 先写复现脚本验证确实存在（`by_id` NameError、
  裸 glob 多算一帧、`thread` 为 None 时 AttributeError、
  60MB 文件按 MiB 算差 2.9MB 超容差），修完重跑全部通过。
- C++ 没编过（本机无 Qt6）：`m_restarts` 归零、`QDateTime` include、
  头文件新成员只做了人工复查，Windows 上按 `docs/TESTING.md`
  先编译再测。

### 第 24-26 轮没修的（写清原因和位置）

1. **C++ 没编译过**（第 9 轮遗留，仍未修）：本机没有 Qt6 开发包，
   本轮所有 C++ 改动只做了人工复查，没编过、没跑过。Windows 上
   按 `docs/TESTING.md` 先编译再测。
2. **导出日志的同时任务还在跑，最后一行可能截断**（第 17 轮遗留，
   仍未修）：见上面“第 19-21 轮没修的”第 2 项。
3. **B6 / B13 / runner stdout / MatAnyone2 文件名 / 休眠 / 文件名超长**
   （第 10-15 轮遗留，仍未修）：见上面“第 10-15 轮没修的”第 3-8 项。
   其中文件名超长：解帧失败时只在路径 >200 字符时给提示，帧文件夹
   + `frame_0000.png` 本身超 260 字符的情况没单独拦。
4. **停止时 runner 忽略 SIGTERM 要等 3 秒才 SIGKILL**（第 16-18 轮遗留，
   仍未修）：`bridge/task_control.py` 的 `_kill_current_proc`，
   3 秒是稳妥值。
5. **日志截断和 C++ 追加的竞态**（第 20 轮新发现，写清了影响，没修）：
   见上面“第 19-21 轮没修的”第 5 项。
6. **stopTask 回包本身出错时导航锁的兜底**（第 24 轮新发现，没修）：
   `ui_runtime/cpp/runtime/mattebox_bridge_client.cpp` 的 `handleLine`
   里，stop 回包 `ok:false` 且 state 不是 `stopping` 时，不会把
   挂起的任务记成超时旧任务，导航锁要等它自己的超时定时器到才解开
   （最长 60 分钟）。桥的 `do_stop_task` 正常只回成功字典，走到
   这条路要桥内部先出别的错，概率很低；改它要动停止协议的状态机，
   风险比收益大，留给以后。

## 没测过的（只能在 Windows 上测）

- C++ 编译（Qt 6.11 MSVC 2022）、CMake 配置、界面打开、导航切换、
  模型管理下载真实模型、5060 Ti 推理、真实素材抠像质量。
- RVM 分支的视频读写：Phase 2，未接通。
  （取消正在跑的抠像已经接通了：停止按钮，第 16 轮。）
- cv2 装了之后 trimap 的 cv2 路径：本机没装 cv2，只测了 Pillow 兜底和 numpy 兜底。
- SAM3 / SAM3.1 下载：门控仓库，没批权限下不了。
- VideoMaMa 在 5060 Ti 上能不能跑：显存要求很高，未验证。
- ViTMatte 的 `.pth` state dict 加载：本机没装 transformers/torch，
  只做了代码复查，没真跑过。

## Windows 测试清单

见 [TESTING.md](TESTING.md)。
