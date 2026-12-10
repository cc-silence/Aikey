# MatteBox 规格书（写代码之前，先查资料定下来的）

来源：Sammie-Roto 2、MatteDesk、Videomatte-HQ、ComfyUI MatAnyone2 节点、
DaVinci Resolve Magic Mask / 3D Keyer、SAM2 / MatAnyone2 / ViTMatte 官方文档。
写代码时按这份来，不凭空发明参数。

> Phase 1 实现状态（2026-12-10 第 4-6 轮人工复查后更新）：
> 这份规格书是设计目标，不是实现清单。下面这些 Phase 1 还没接通，
> 界面已置灰 + tooltip 写清原因，文档 [USAGE.md](USAGE.md) 里也标了：
> 粗选的跟踪方向 / 多目标不重叠、抠像的短期记忆帧数 / 长期记忆 /
> 锚点间隔 / 去闪烁半径 / 预览模式、暂停/取消按钮、下载的暂停/取消按钮、
> 并行数设置（现在写死 3 个）、下载源手动切换、剩余时间显示。
> 模型大小以 `bridge/models_catalog.py` 为准（第 4 轮按官方源头逐个核对过）。

## 0. 总结构（已定）

- C++ 界面 + Python 后台，像 Win_box，QProcess + NDJSON 桥
- UI 模板：cc-silence/CRoundedFrame-cc，用它已经有的效果，不新设计
- 左导航 6 个：导入 / 粗选 / 抠像 / 精修 / 导出 / 模板演示（最后是模板原样）
- 模块化：MatteBox.exe + core/ + runtime/common/ + modules/<模型>/ + models/<模型>/
- 缺哪个文件夹，只灰掉那一页，软件照常打开
- 非商业：MatAnyone 2 是 NTU S-Lab 1.0，只能公益、YouTube 不开广告用

## 实现状态（2026-12-10 第 9 轮人工核对后更正）

这份 SPEC 是目标清单，不是现状。下面这些写了但 Phase 1 还没做，别当成已实现：

- 模型管理列表每行只显示名字 / 备注 / 状态（已安装 / 未安装）/ 进度条，
  不显示大小 / 版本 / 来源 / 协议；版本是在各页的模型下拉里选的，
  不是在列表里下拉选版本。
- 下载：并行 3 个写死在桥里，设置里改不了并行数；没有“下载源下拉”，
  只走“国外直链不通自动换国内镜像”；SHA256 只有 EfficientTAM 有校验值，
  其他模型下完只按大小校验（误差 max(1MB, 2%)），没 SHA 不等于没校验错。
- 暂停 / 继续 / 取消：桥里有方法，界面上的按钮是 Phase 2
  （抠像页“取消”按钮已置灰并写明 Phase 2；模型管理里只有“下载选中模型”）。
- 粗选页：没有多目标管理（目标 1 / 目标 2……改名 / 删除 / 隐藏）；
  没有“导出第一帧 mask / 导出全片 mask 序列”按钮；预览只有第一帧图，
  没有原片 / mask 叠加 / mask 黑白三种切换；补点帧是单个“打点帧”输入框，
  不是关键帧列表。
- 抠像页：mask 不能换（只能用粗选页带过来的）；预览模式下拉已置灰
  （Phase 2 接入预览图）；没有“暂停”按钮。
- 精修页：没有 trimap 橙色 overlay 预览、没有笔刷（垃圾 mask / 核心 mask）、
  没有精修前 / 后对比；“应用回全片”已实现（精修页“应用到导出”按钮，
  2026-12-10 第 9 轮接通）。
- 导入页：没有“重新导入 / 清除”按钮（换视频直接再拖一个进来，旧状态会清掉）；
  超过 10 秒会提示先切段（桥在导入结果里回 warning，导入页显示在视频信息下面）。
- 通用：没有 logs/ 任务日志（每次跑任务记一条日志是 Phase 2）；
  设置窗口里没有语言 / 缓存上限 / 代理分辨率默认 / models 路径 / 下载源 /
  并行数 / 超时 / 重试次数这些项。
- 缺模块时对应页在启动时置灰（不是藏起来，CC 2026-12-10 决定）：
  导航项一直可见，点不了，tooltip 写清缺什么、去模型管理下载。
  模板共享控件原来的行为是藏起来，已在 MatteBox 这份拷贝里改成置灰，
  见 docs/ARCHITECTURE.md。
- 阈值范围是 -10 到 10（桥的范围），不是 0-1；trimap 未知带宽实测约
  core//2 + outer//2（默认 10/10 时约 10px），不是 SPEC 原写的“20px 起”；
  max-size 是“短边超过就降采样”，标签已改成“处理尺寸（max-size）”。

## 1. 模型管理窗口（单独一个窗口，左下角设置按钮旁边进，或菜单进）

### 1.1 列表：所有支持的模型都带上

每个模型一行，右边有备注，格式就按 CC 说的：
`名字：大小，特点`（版本在各页的模型下拉里选，不在列表里下拉选）

| 模块 | 下拉里的模型 | 备注（写在界面上） |
|---|---|---|
| SAM2 粗选 | sam2.1_hiera_tiny | 约 156MB，超轻，速度最快，画质最差，只适合快速试 |
|  | sam2.1_hiera_small | 约 184MB，轻，速度快，日常够用 |
|  | sam2.1_hiera_base_plus | 约 324MB，平衡，画质和速度都好，5060 Ti 推荐 |
|  | sam2.1_hiera_large | 约 898MB，最重，画质最好，慢很多 |
|  | EfficientTAM_s_512 | 轻量跟踪备选，速度快，边缘差一点 |
|  | SAM3 / SAM3.1 | 门控：先在 Hugging Face 申请权限，批了之后在浏览器里手动下载，应用内下不了，画质新 |
| MatAnyone 抠像 | matanyone | 141MB，老版，速度快一点，复杂背景容易认错 |
|  | matanyone2 | 约 141MB，新版，头发和复杂背景稳很多，5060 Ti 推荐 |
|  | VideoMaMa | 扩散模型，另需 SVD 基础模型约 20GB，UNet 约 3GB，合计约 23GB，显存要求很高，5060 Ti 未验证，备选 |
|  | RVM mobilenetv3 | 14MB，超轻，速度最快，画质差一点 |
|  | RVM resnet50 | 约 100MB，比 mobilenet 画质好，备选 |
| ViTMatte 精修 | vitmatte-small-composition-1k | 小版，快，修一般边缘够用 |
|  | vitmatte-base-composition-1k | 大版，慢一点，头发丝更细，推荐 |
|  | vitmatte_b_dis | DIS 高清版，文件更大，不常用 |
|  | MEMatte ViT-S / ViT-B | 备选，S 快 B 细 |
|  | BiRefNet / BiRefNet-HR-matting | 图片抠像备选，2048 高清，MIT 协议 |

每个模型显示：已安装 / 未安装 / 备注 / 进度条。大小 / 版本 / 来源 / 协议
这四列 Phase 1 没有（见上面“实现状态”）。
没装模块的，页面在启动时就置灰（不是藏起来，CC 2026-12-10 决定）；
只缺权重的页面照常开，模型显示“未安装”。

### 1.2 下载：进度条 + 速度 + 同时下多个

- 每个模型一行独立下载任务：进度条、百分比、已下 / 总大小、当前速度（MB/s）、剩余时间
- 支持同时下载多个模型，并行数默认 3，写死在桥里，界面上改不了
  （Phase 2 再加设置；见上面“实现状态”）
- 支持断点续传、取消、失败重试（暂停/继续桥里有方法，界面按钮是 Phase 2）
- 下完校验：有 SHA256 的按 SHA 校验（目前只有 EfficientTAM 有），
  没有的按大小校验（误差 max(1MB, 2%)），对不上就标红、不直接用坏文件
- 下载源：国外直链（GitHub Releases / Hugging Face 官方）优先，
  不通自动换国内镜像（HF Mirror / ModelScope），没有手动切源的下拉
- 下载只进 models/<模块>/ 子文件夹，环境和代码不混进去
- 拷去联网电脑时，只拷 MatteBox.exe + core/，打开模型管理就能下，
  下完把 models/ 文件夹拷回离线电脑，软件一扫就认出来

参考：Sammie-Roto 2 是第一次用哪个模型才下哪个，缺哪个下哪个，下之前先问一声；
MatAnyone2 官方也是第一次推理自动下载 matanyone2.pth。

## 2. 每个页面要有哪些参数和功能（对照已有软件定的）

### 2.1 导入页

参考：Sammie-Roto 2、MatteDesk、Videomatte-HQ
- 拖入 / 选择视频：MP4 / MOV / AVI，显示分辨率、帧率、时长、帧数、编码
- 代理模式开关：原片 / 1/2 / 1/4 分辨率预览，4K 先用代理，导出再用原片
- 帧范围：开始帧 / 结束帧，超过 10 秒提示先切段
- 第一帧预览 + 时间线缩略图
- 按钮：导入、重新导入、清除

### 2.2 粗选页（SAM2）

参考：Sammie-Roto 2（点选+跟踪）、DaVinci Magic Mask（加笔/减笔）
- 模型下拉：见 1.1 SAM2 那组，默认 base_plus
- 提示方式：左键前景点（+）、右键背景点（-）、框选（拖一个框）
- 目标管理：目标 1 / 目标 2……，一次一个目标，多人一个一个跑，
  每个目标可改名、删除、隐藏（Phase 1 没做：现在一次只跟一个目标，
  obj_id 写死 1，多人要一个一个跑完再跑下一个）
- 关键帧：补点帧列表，点一下加一个关键帧，跟丢了在丢的那帧补点
  （Phase 1 没做列表：现在是“打点帧”一个数字，改它预览切到那帧再补点）
- 跟踪方向：向前 / 向后 / 双向，默认双向（Phase 1 没做：下拉已置灰，
  现在只向前跟踪）
- 阈值：mask 阈值 -10 到 10，默认 0.0（SAM2 logits >0 即前景）
- 填洞：fill_hole_area 开关，默认开，小洞自动填
- 多目标不重叠：non_overlap_masks 开关，默认开（Phase 1 没做：已置灰）
- 预览：原片 / mask 叠加（红） / mask 黑白，三种切换
  （Phase 1 没做：现在只有第一帧/打点帧预览 + 打的点，没有切换）
- 按钮：开始跟踪、停止、重置、导出第一帧 mask、导出全片 mask 序列
  （Phase 1 没做“停止”和两个“导出 mask”按钮：现在只有开始跟踪、
  重置、加前景点、清空点；跟踪完第一帧 mask 自动交给抠像页，
  全片 mask 在输出目录的 masks/ 里）

SAM2 官方就是：给一帧一个点/框/ mask，就能把分割传遍全片，不用每帧标。

### 2.3 抠像页（MatAnyone 2）

参考：MatAnyone2 官方 CLI、ComfyUI MatAnyone2 节点、Videomatte-HQ v2
- 模型下拉：见 1.1，默认 matanyone2
- 输入：视频 + 第一帧 mask（从粗选页自动带过来，Phase 1 不可换；
  导入时截了范围的话，桥会用解出的帧拼一段临时视频喂抠像，
  不会拿错帧的 mask 去抠原片，见 docs/ARCHITECTURE.md）
- warmup（预热帧数）：默认 10，范围 0-30，首帧不稳就调大
- erode（腐蚀）：默认 10，范围 0-30，把 mask 往里缩，头发在里面就调大
- dilate（膨胀）：默认 10，范围 0-30，把 mask 往外扩，边缘丢了就调大
- max-size（处理尺寸）：短边超过就降采样，默认 1080（1080p），4K 用 1280，下拉：720 / 1080 / 1280 / 原片
- memory frames（短期记忆帧数）：默认看模型，越多时间越稳、显存越大
  （Phase 1 没做：已置灰）
- long-term memory（长期记忆）：开关，长镜头开，短镜头可关
  （Phase 1 没做：已置灰）
- anchor frames（锚点帧）：默认只第 0 帧，长镜头每 48 / 96 帧加一个，
  前后双向传，交界处距离加权融合，不留接缝（Phase 1 没做：已置灰）
- 后处理：时间平滑开关 + 强度 0-1，默认 0.55；去闪烁半径 0 / 1 / 2
  （去闪烁 Phase 1 没做：已置灰；时间平滑已接通）
- 预览：前景 / alpha（黑白） / 合成（换纯色 / 棋盘格 / 自定义背景图），
  播放、逐帧、放大看头发（Phase 1 没做：预览模式下拉已置灰，
  现在只有文字结果“抠像完成：前景 N 帧，alpha M 帧”）
- 按钮：开始抠像、暂停、取消、导出前景 + alpha
  （Phase 1 没做“暂停”；“取消”按钮在但置灰，见上；
  “导出前景 + alpha”不在抠像页，在导出页做）

官方 CLI 参数就是 warmup / erode / dilate / max-size / save-image，
ComfyUI 节点还多了 memory frames / long-term memory / anchor frames。

### 2.4 精修页（ViTMatte）

参考：ComfyUI Pertineo Trimap、ViTMatte 官方、DaVinci Matte Finesse
- 模型下拉：见 1.1，默认 vitmatte-base
- 只对关键帧用，不要全片跑：帧选择器，选有问题的帧，列表显示
- trimap 生成：
  - threshold（切分阈值）：默认 0.5，粗 mask 太胖就调高
  - core_erode（核心腐蚀）：默认 10-16，头发在粗 mask 里面就调大
  - outer_dilate（外扩）：默认 10-20，头发松就调到 32
  - 未知带预览：橙色 overlay 显示，背景压暗 35%（Phase 1 没做）
- 垃圾 mask / 核心 mask：笔刷，强制变背景 / 强制变前景，垃圾优先
  （Phase 1 没做）
- 去溢色 despill：开关 + 强度 0-100，绿边 / 蓝边明显才开
- 边缘：羽化 0-5px、模糊半径 0-5px、收缩 / 扩张 -5 到 +5px
- 时间平滑：只对精修过的帧做前后 1-2 帧中值，别全片糊掉
  （Phase 1 没做：精修只修单帧，不做帧间平滑）
- 对比：精修前 / 精修后，并排或切换看（Phase 1 没做：
  现在精修完只显示结果路径，撤销靠精修前备份的 .bak）
- 按钮：对选中帧精修、应用回全片、撤销、重置这帧

Trimap 原理：白是一定前景，黑是一定背景，灰是不确定带，ViTMatte 只算灰带。
带宽实测约 core//2 + outer//2（默认 10/10 时约 10px），不是 20px；
松头发把 core_erode / outer_dilate 调大。

### 2.5 导出页

参考：Sammie-Roto 2、DaVinci Resolve、Nuke
- 输出内容勾选：前景序列 / alpha 序列 / 合成预览视频 / ProRes 4444 MOV
- 格式下拉：
  - PNG 序列（前景 + alpha 分开，Nuke / AE 通用）
  - EXR 序列（16-bit half / 32-bit float，Nuke 推荐），压缩下拉见下：
    - ZIP：无损，16 行一组，最常用，存档默认，兼容最好
    - ZIPS：无损，1 行一组，随机读快一点，压缩比略低
    - PIZ：无损，小波，噪点 / 胶片颗粒图压得最小，CPU 慢一点
    - RLE：无损，跑长编码，纯色 / alpha 大面积平坦时很好
    - PXR24：半浮点无损，32-bit 浮点只留 24 位（微损），文件比 ZIP 小
    - DWAA：有损，DCT，32 行一组，文件最小，质量可调（默认 45，越小越好），只压 RGB、alpha 不损，适合看片 / 代理
    - DWAB：有损，同 DWAA，256 行一组，文件更小一点
    - B44：有损，固定 2.28:1，实时回放用，不推荐一般导出
    - B44A：有损，同 B44，平坦区再压一点
    - None：不压缩，文件最大，读最快，只做中间临时
    - 常用默认：ZIP；有颗粒用 PIZ；要小文件看效果用 DWAA（质量 45）
    - DWAA / DWAB 要多一个质量滑杆 0-100（OpenEXR dwaCompressionLevel，默认 45）
  - ProRes 4444 MOV（带 alpha，Resolve / AE 直接拖）
  - MP4 合成预览（只看效果，不当正式输出）
- 分辨率：原片 / 代理同尺寸，帧率跟原片
- 文件夹：输出目录选择，自动按镜头名建子文件夹
- 命名：镜头名_前景_%04d.png 这种，可改前缀
- 导出后：打开文件夹、在 Resolve / Nuke 里怎么接的提示（各一句话）
- 按钮：开始导出、取消、打开输出文件夹（Phase 1 没做“取消”按钮：
  导出进行中只能等跑完；开始导出、打开输出文件夹已接通）

### 2.6 模板演示页（第 6 个导航）

- 模板原样，不改功能、不改样式，点开就是原来的文件浏览器演示
- 懒加载，平时不占内存

### 2.7 设置 / 模型管理（独立窗口，左下角按钮进）

- 模型管理：见 1.2
- 通用：语言、主题（跟模板走）、缓存上限、代理分辨率默认
- 路径：models/ 文件夹位置、输出文件夹默认位置，可改
- 网络：下载源（国外 / 国内镜像 / 自动）、并行数、超时、重试次数
- 关于：版本、协议清单（MatAnyone 2 非商业那行要写清楚）

## 3. 通用要求（每个页面都要有）

- 没装模型 / 没导入视频时，按钮置灰 + tooltip 写清原因，不做点了没反应的假按钮
- 跑任务时有进度条、当前帧 / 总帧数、速度、取消按钮，界面不卡死
- 出错时写清错在哪、怎么修（比如“显存不够，把 max-size 降到 720 再试”），不只写“失败”
- 所有参数改了要能保存，下次打开还是上次的值
- 日志：每次跑任务记一条，时间、模型、参数、结果，存在 logs/ 里，方便查

## 4. 参考过的已有软件

- Sammie-Roto 2：SAM2 点选跟踪 + MatAnyone / MatAnyone2 / VideoMaMa 抠像，
  导出 PNG / EXR / matte / alpha，Windows 是解压后 install.bat + run_sammie.bat
- MatteDesk：SAM3 + CoTracker3 + MatAnyone2 + VideoMaMa + ViTMatte，
  流程是修底板 → 选目标 → 修边 → 导出 Nuke / AE
- Videomatte-HQ v2：MatAnyone2 时间抠像 + MEMatte 只修 1080p 以上，
  参数有 matanyone2_max_size / warmup / trimap / 时间平滑
- ComfyUI MatAnyone2 节点：InteractiveSAM 点选第一帧 → MatAnyone2 Matte，
  参数有 warmup / erode / dilate / max-size / memory frames
- DaVinci Resolve：Magic Mask 加笔/减笔 + 跟踪 + Matte Finesse（收缩/扩张、
  平滑/降噪/模糊半径、一致性防抖），3D Keyer 取色 + despill + Clean Black/White
