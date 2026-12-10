# 架构

## 一句话

C++ 界面（CRoundedFrame 模板）+ Python 业务，QProcess + NDJSON 桥接。
C++ 管窗口、导航、主题、进程生命周期、超时；Python 管全部业务状态。
界面不绕开桥直接碰业务；业务不碰界面。

## 目录

```
MatteBox.exe
core/                    基础内核（小，可拷去联网电脑）
runtime/common/          公用环境：Python、PyTorch、CUDA、OpenCV、ffmpeg
modules/sam2/            粗选模块的环境和代码
modules/matanyone2/      抠像模块的环境和代码
modules/vitmatte/        精修模块的环境和代码
modules/rvm/             备用抠像模块（RVM）
models/                  权重，只放权重，子文件夹按模块分
  sam2/  matanyone2/  vitmatte/  rvm/
bridge/                  桥 + 模型目录 + 下载器 + trimap + 导出（见下“文件分工表”，
                       2026-12-10 已按职责拆开，不再是一个 1809 行的大文件）
ui_runtime/              C++ 界面
  cpp/main.cpp           入口：找 Python、起桥、开主窗口
  cpp/ui/windows/        MatteBoxMainWindow（导航 + 页面 + 模型管理）
  cpp/ui/pages/          5 个抠像页，一页两个文件（.h + .cpp），
                         加共享件 mattebox_page_utils / mattebox_param_card /
                         mattebox_model_select / mattebox_compare_viewer /
                         mattebox_timeline_bar / mattebox_tool_bar /
                         mattebox_page_shell（2026-12-10 拆分后，旧的
                         mattebox_page_shared.* 已删）
  cpp/runtime/           MatteBoxBridgeClient（唯一的桥 owner）
  cpp/ui/controls/       SideNavigation（6 页 + 设置按钮）
docs/  tests/  dev/

## 文件分工表（2026-12-10 拆分后，维护照着这张表找文件）

规矩（CC 2026-12-10 定）：一个文件只干一件事，一个页面一个文件，
一个模型一个 runner。行数超了先拆文件，别等——不要拿
`dev/config/source_ownership.json` 的 hash 审计当凑数的办法：
1809 行的 `bridge/mattebox_bridge.py` 就是这么堆出来的，审计只是
workaround，不是修法。桥的回归测试（`tests/test_bridge.py` 里的
`test_no_bridge_file_over_1000_lines`）钉死了：桥里任何文件超
1000 行测试就失败；模板上限是 1500 行，这里收得更紧。
MatteBox 自己的文件现在最大 961 行（查看器 mattebox_compare_viewer.cpp），
全部在 1000 行以内，模板上限 1500 行。

### Python 桥（bridge/，NDJSON 协议 + 全部业务状态）

| 文件 | 行数 | 只干什么事 | 为什么放这 |
|---|---|---|---|| `mattebox_bridge.py` | 357 | 只做 NDJSON 协议：读请求、按方法名分发、回 JSON、写启动/退出日志到 stderr | 桥的入口，薄薄一层，没业务逻辑；C++ 只认这个文件的方法名 |
| `common.py` | 258 | 桥共用的小东西：版本、默认参数、预设、模型目录、模块检测、日志到 stderr、`_emit`、`_expand_pattern` | 被其他桥文件共用的基础件，不属于任何一个业务 |
| `process_tools.py` | 30 | 进程小工具：进程还活着没、`_remove_quiet` 删文件不报错（第 27 轮从 common.py 拆出） | common.py 不再是杂烩：进程工具单独成文件 |
| `task_control.py` | 459 | 长任务状态机：开始/停止/超时、runner 和 ffmpeg 子进程跟踪、SIGTERM/SIGKILL、导航锁信号 | 任务生命周期是一件事，停止按钮和超时都靠它 |
| `error_log.py` | 99 | 按窗口分的错误日志：记错、读错、截到最后 1000 行、打不开和空文件分开报 | 一个窗口一份日志，导出日志按钮靠它 |
| `video_io.py` | 342 | 视频进出：ffprobe 读信息、抽帧、首帧预览（第 27 轮只留导入/解帧，跟踪/抠像/精修已搬走） | 帧和视频是一类东西，和导出校验分开 |
| `matte_tasks.py` | 456 | 跑模型：SAM2 跟踪、MatAnyone2 抠像、ViTMatte 精修（第 27 轮从 video_io.py 拆出） | 跑模型是另一件事，不和解帧堆在一个文件里 |
| `export_validation.py` | 272 | 导出参数校验 + 错误码（EXPORT_NO_OUT_DIR / EXPORT_BAD_PREFIX / EXPORT_NOTHING_SELECTED / EXPORT_NEEDS_BOTH 等）+ 帧号连续性校验 | 导出前的检查是一件事，错码集中在这里 |
| `apply_refined.py` | 161 | 精修合并：精修 alpha 按帧号盖进导出序列、去溢色前景合并、过期精修判失效（第 27 轮从 export_validation.py 拆出） | 精修结果怎么合并是精修的事，不堆在导出校验里 |
| `exporters.py` | 423 | 真正写文件：PNG/EXR 序列、ProRes、MP4 预览、EXR 压缩列表 | 写文件和“检查能不能写”是两件事 |
| `models_catalog.py` | 246 | 模型目录：17 个模型的大小、地址、门控、能不能跑 | 只是一张表，不下载、不跑模型 |
| `download_manager.py` | 495 | 模型下载：并行、断点续传、进度事件、镜像重试、磁盘满了不重试 | 下载是一件事，跑在后台线程里 |
| `trimap.py` | 100 | trimap 生成：阈值、腐蚀/膨胀、Pillow/numpy 兜底 | 只算 trimap，不碰视频 |

### 模型 runner（modules/，一个模型一个 runner，桥的子进程入口）

| 文件 | 行数 | 只干什么事 |
|---|---|---|
| `modules/sam2/runner.py` | 219 | SAM2 跟踪：打点 → 第一帧 mask |
| `modules/matanyone2/runner.py` | 172 | MatAnyone 2 时间抠像：视频 + 首帧 mask → 前景 + alpha |
| `modules/vitmatte/runner.py` | 273 | ViTMatte 精修：关键帧 + mask → 细 alpha |
| `modules/rvm/runner.py` | 34 | RVM 占位：Phase 2 未接通，直接报 RVM_NOT_IMPLEMENTED |

### C++ 界面（ui_runtime/cpp/，一页两个文件 .h + .cpp）

| 文件 | 行数 | 只干什么事 |
|---|---|---|
| `ui/pages/mattebox_pages.h` | 54 | 薄 umbrella：一次性 include 五个页头，旧代码不用改 include |
| `ui/pages/mattebox_project.h` | 46 | 工程数据：MatteBoxProject（视频/帧/范围/模型/输出目录），只放数据，不放界面 |
| `ui/pages/mattebox_page_utils.h/.cpp` | 45 / 135 | 5 个页共用的纯助手：sendWithRetry / makeButton / settingsValue / labeledRow / bridgeErrorText / exportLogFor / trimap 遮罩存取（只留一份） |
| `ui/pages/mattebox_param_card.h/.cpp` | 53 / 121 | 参数卡片：makeParamCard / makeSliderRow（上面一行标签+数值、下面细滑条）/ makeFullWidthRow / switchRow |
| `ui/pages/mattebox_model_select.h/.cpp` | 31 / 86 | 模型下拉：fillInstalledModels / makeModelHint / applyInstalledModels（只列已下载的模型） |
| `ui/pages/mattebox_preview_label.h/.cpp` | 42 / 79 | 旧版预览标签（没有页在用，只留给 dev/tests 的资源预算证据，别删） |
| `ui/pages/mattebox_compare_viewer.h/.cpp` | 130 / 961 | 大画面查看器：A/B 擦除、预览切换、缩放、竖工具栏挂载点、画布工具模式（点选/画笔/trimap/橡皮/套索/框选/取色/手形/放大镜） |
| `ui/pages/mattebox_timeline_bar.h/.cpp` | 122 / 535 | Fusion 式时间轴：左标尺+范围，右播放控制，入/出点，时间轴行最右的绿色主按钮（开始/暂停/继续/取消，标签按页配） |
| `ui/pages/mattebox_tool_bar.h/.cpp` | 62 / 138 | 竖工具栏（公用组件）：窄竖条一列图标，选中蓝高亮；各页只传工具列表（图标+名称+快捷键+操作），组件按列表渲染 |
| `ui/pages/mattebox_page_shell.h/.cpp` | 36 / 41 | 页面骨架：中间区域 + 右边 280px 参数区，5 个页共用同一套外框 |
| `ui/pages/mattebox_page_import.h/.cpp` | 84 / 610 | 导入页：选视频、图片序列、序列识别、入/出点、代理模式 |
| `ui/pages/mattebox_page_select.h/.cpp` | 93 / 706 | 粗选页：第一帧打点，SAM2 跟踪出 mask |
| `ui/pages/mattebox_page_matte.h/.cpp` | 110 / 822 | 抠像页：MatAnyone2 出前景 + alpha，竖工具栏 8 个工具（画笔默认选中） |
| `ui/pages/mattebox_page_refine.h/.cpp` | 89 / 790 | 精修页：ViTMatte 修 alpha，去溢色、撤销 |
| `ui/pages/mattebox_page_export.h/.cpp` | 88 / 595 | 导出页：PNG/EXR 序列、ProRes、MP4 预览，导出只导时间轴入/出点那段 |
| `ui/pages/mattebox_task_bar.h/.cpp` | 46 / 120 | 每页工具栏：停止 + 导出日志两个按钮 |
| `ui/windows/mattebox_main_window.h/.cpp` | 60 / 519 | 主窗口壳：导航、建页、持有桥、锁导航（第 27 轮模型管理已拆出） |
| `ui/windows/mattebox_model_manager.h/.cpp` | 12 / 468 | 模型管理窗口：列表、大小列、下载、进度、停止下载、重开恢复进行中的下载、导出日志 |
| `runtime/mattebox_bridge_client.h/.cpp` | 139 / 383 | 桥的唯一 owner：起桥进程、发请求、接回包/事件、超时、重启（一次崩溃一次，活过 10 秒计数归零） |
| `runtime/mattebox_error_log.h/.cpp` | 53 / 208 | 界面侧错误日志读写（桥侧对应 bridge/error_log.py） |
| `ui/controls/side_navigation.cpp` | 306 | MatteBox 这份拷贝的导航：缺模块置灰（改的是这份拷贝，不动上游模板，Win_box 不受影响） |

### 测试（tests/）

| 文件 | 行数 | 只干什么事 |
|---|---|---|
| `tests/test_bridge.py` | 556 | 桥的 helper 测试 + 1000 行回归断言 |
| `tests/test_stop.py` | 291 | 停止按钮：停任务、停超时任务、没任务时点停止 |
| `tests/test_download_manager.py` | 372 | 下载：并行、续传、取消、镜像 |
| `tests/test_export.py` | 243 | 导出：格式、EXR 压缩、校验错码 |
| `tests/test_models_catalog.py` | 100 | 模型目录：大小、地址、能不能跑 |
| `tests/test_trimap.py` | 77 | trimap：阈值、带宽、腐蚀/膨胀 |

### 模板原样的文件（列出来，不动它们）

这些是上游 CRoundedFrame 模板原样带过来的，拆了会跟模板对不上，
所以只列、不拆。超 1500 行的模板文件由模板自己的
`dev/config/source_ownership.json` 钉住（15 条，都是模板的，
MatteBox 自己的桥那条已在拆分后删掉）：

- `dev/tests/` 里的 12 个测试文件（1500–1718 行）：模板自己的回归测试，
  每个都是一个共享 fixture 带一整组场景，拆开会散掉 fixture。
- `ui_runtime/cpp/ui/windows/window_folder_tabs.cpp`（1539 行）、
  `ui_runtime/cpp/ui/controls/file_browser.cpp`（1522 行）：模板的
  文件浏览器和标签页逻辑，MatteBox 的第 6 页“模板演示”直接用它。
- `ui_runtime/cpp/windowing/imported/external_shadow_controller.cpp`
  （1647 行）：模板从外部引入的阴影控制器，原样保留。
- `dev/third_party/` 里的厂商代码（OpenEXR / IMath / zstd / OpenJPH 等，
  14 个文件超 1500 行，最大的 7094 行）：第三方库原样带过来，
  一个字都不能改。
- 其余模板文件（`dev/`、`ui_runtime/cpp/windowing/`、
  `ui_runtime/cpp/runtime/imported/`）行数都在限内，也不动。
```

## 桥协议（NDJSON）

每行一个 JSON。日志走 stderr，不走 stdout（stdout 只走 JSON）。

请求：
```json
{"id": 12, "method": "listModules", "params": {}}
```

成功回包：
```json
{"id": 12, "ok": true, "result": {...}}
```

失败回包：
```json
{"id": 12, "ok": false, "error": {"code": "MODULE_NOT_INSTALLED", "message": "抠像模块还没装：去模型管理下载 MatAnyone 2"}}
```

事件（没 id，桥主动推）：
```json
{"event": "downloadProgress", "data": {"model_id": "matanyone2", "status": "downloading", "downloaded": 123456, "total": 400000000, "percent": 12.3, "speed_bps": 1234567}}
```

方法一览：ping、listModules、getModelStatus、getDefaults、listExrCompressions、
importVideo、sam2Track、matanyone2Matte、vitmatteRefine、applyRefined、export、
downloadModel、getDownloadStatus、pauseDownload、cancelDownload、stopTask、
getErrorLog。

事件一览（桥主动推）：downloadProgress（下载进度/完成/失败）、
taskProgress（任务进度：SAM2 逐帧报，MatAnyone2 只报开始/结束）。

注意：`listModules` 只看模块文件夹在不在（`installed`），不看权重；
权重状态是 `getModelStatus` 的事（`installed`/`supported`/`path`）。

流程关键点：`importVideo` 不只读视频信息，还会把视频解成帧
（`frame_dir`，视频旁边的 `<视频名>_frames` 文件夹），`sam2Track`
必须传这个 `frame_dir`；`vitmatteRefine` 要传 `image`（关键帧图）/
`mask`（这帧的粗 mask）/`out`（输出 alpha），不是 `frame_dir`。
帧号是截取段里的相对帧号：`frame_0000.png` 是原片第 `start_frame` 帧，
粗选/精修页的帧号都从 0 开始数截取段；`sam2Track` 会校验打点帧
有没有超出解出的帧数。
导入截了范围时（`start_frame > 0` 或 `end_frame >= 0`），`matanyone2Matte`
不能直接喂原片视频——mask 是截取段第一帧的，原片第一帧是另一帧。
桥会先用解出的帧拼一段临时视频（`<视频名>_matte_input.mp4`，libx264
CRF 16 + yuv444p，接近无损，奇数分辨率也能编），帧没变过就不重拼；
整段导入时仍用原片，不多一次转码。

错误码（以 bridge/ 各文件的实际实现为准，见上“文件分工表”）：
MODULE_NOT_INSTALLED（模块文件夹缺失）、MODEL_NOT_INSTALLED（权重缺失）、
MODEL_UNKNOWN（不认识这个模型）、MODEL_GATED（门控仓库，先申请权限）、
FILE_NOT_FOUND（视频文件不存在）、METHOD_UNKNOWN（没有这个方法）、
PARAM_INVALID（参数不是数字或超出范围）、NO_FRAME_DIR（没有帧文件夹，
先在导入页导入视频）、RVM_NOT_IMPLEMENTED（RVM 还是 Phase 2）、
RUNNER_FAILED（模块跑失败了）、RUNNER_BAD_OUTPUT（模块输出不是合法 JSON）、
RUNNER_EMPTY_RESULT（模块说跑完了但没产出文件）、
VIDEO_EXTRACT_FAILED（解帧失败）、NO_EXTRACT_TOOL（没有 ffmpeg 也没有 OpenCV）、
EXPORT_NO_INPUT（导出没有输入）、EXPORT_NO_FRAMES（没找到序列文件）、
EXPORT_FRAME_MISMATCH（前景和 alpha 帧数不一样）、
EXPORT_UNKNOWN_FORMAT（不支持的导出格式）、EXPORT_NO_OUT_DIR（没给导出目录）、
EXPORT_BAD_PREFIX（文件名前缀不能用）、EXPORT_NOTHING_SELECTED（前景和
alpha 都没勾）、EXPORT_NEEDS_BOTH（EXR/ProRes 必须同时有前景和 alpha）、
MASK_VIDEO_SIZE_MISMATCH（代理 mask 尺寸和原片对不上）、
TASK_STOPPED（任务被用户点了停止，没跑完，不算成功；回包里带 partial，
写清半成品在哪、为什么不能当正式结果用）、
TASK_ALREADY_RUNNING（已经有一个长任务在跑，等它跑完或点停止再开始）、
MODEL_UNSUPPORTED（模型在 Phase 1 跑不了，如 MEMatte / BiRefNet）、
VIDEO_UNREADABLE（视频读不到信息）、NO_PROBE_TOOL（既没有 ffprobe
也没有 OpenCV，读不到视频信息）、BRIDGE_GONE（桥退出了，C++ 侧）、
INTERNAL_ERROR（内部错误，看桥日志）、BAD_JSON（请求不是合法 JSON）。
NO_VIDEO_STREAM（文件里没有视频画面，只有音频或根本不是视频）、
MODEL_CORRUPT（权重文件是网页或空文件，删掉重下）、DISK_FULL（磁盘满了）、
RUNNER_STILL_RUNNING（上一次的 runner 还在跑）、IMPORT_IN_PROGRESS
（另一个 MatteBox 正在导入同一个视频）。
注意：EXPORT_NO_PILLOW 不存在——桥不发这个错码（Pillow 缺失时
trimap 的 erode/dilate 0 会报错 PARAM_INVALID，见 bridge 实现）。

## 进程管理

- C++ 只起一个桥进程（MatteBoxBridgeClient 是唯一的 owner），
  页面不自己起桥进程。
- 退出时先关 stdin，等 2 秒，再 terminate，超时才 kill。
- 桥意外退出：一次崩溃最多重启一次，再崩就报清楚错，不死循环；
  但上次启动后活了超过 10 秒才崩，计数归零、还能再重启一次
  （R23：以前计数永不归零，一次重启之后整个会话里再崩就不重启了）。
- 单个请求默认超时 30 秒：只判这个请求失败，不杀桥。跟踪/抠像的超时是
  60 分钟，精修/导出是 10 分钟（调用方传 timeoutMs，报错里写的是实际秒数）。
- 同一时间只发一个需要等结果的请求：第二个会立刻报错“上一个请求还没回”，
  不静默丢掉。唯一的例外是 stopTask：长任务跑着的时候 m_pendingId
  已经被它占了，停止必须能插队发出去（见下面的停止协议），不然永远停不了。
- 防两个 MatteBox 抢同一份东西（锁文件里写 PID，进程死了算陈旧锁，
  删掉接着用）：下载同一模型抢 `.part` 用 `<模型>.lock`；导入同一视频
  抢帧文件夹用 `<视频名>_frames/.lock`；runner 在输出目录留 `.runner.pid`，
  桥被任务管理器杀掉后孤儿 runner 还在写文件时，下一次跑会先拦下来
  （RUNNER_STILL_RUNNING），不会两个 runner 交错写同一批文件。
  锁文件跑完就删，不留垃圾。
- 任务进行中不允许切页（CC 2026-12-10 决定）：
  桥的 `taskRunningChanged` 信号是唯一的锁状态来源——导入解帧 /
  跟踪 / 抠像 / 精修 / 应用到导出 / 导出这 6 种长任务发出请求时
  置 true，左导航 6 个页按钮 + 左下角设置按钮全部禁用，tooltip 写
  “任务进行中，点“停止”停掉它再切页，或等它跑完。”（第 19 轮改的，
  以前只写“跑完才能切页”，没提停止按钮）；回包 / 超时 / 桥退出 /
  stop() / 停止确认 / 停止超时时置 false 解开。主窗口 `navigateToPage`
  里还有第二道拦，防着快捷键/程序调用绕开按钮直接切页。
  锁不会永久卡死：超时定时器一定会到（最长 60 分钟），超时、
  失败、桥退出、停止都会解开。
- 停止（CC 2026-12-10 15:02 决定：加真实的“停止”按钮；之前的
  “不做取消协议”是同一天 14:25 的决定，15:02 已改成“加”）：
  每个长任务页的工具栏里都有“停止”按钮（`ui/pages/mattebox_task_bar.h`
  的 MatteTaskBar，五个页共用一个，不复制五份），任务跑着才亮。
  点下去的流程：C++ 发 `stopTask`（插队，不占 m_pendingId，15 秒
  超时）→ 桥置停止标志、杀 runner/ffmpeg 子进程（先 terminate，
  3 秒不死再 kill）、等工作线程收尾（最多 10 秒）→ 被停的任务回
  `TASK_STOPPED`（不算成功，带 partial：半成品在哪、写了几帧），
  再回 stop 结果（stopped/state/task/partial/message）。
  长任务在工作线程里跑，主循环继续读 stdin，stop 请求才能在任务
  跑着的时候进来——以前长任务直接在主循环里跑，stop 请求排在
  stdin 里要等任务自己跑完（最长 1 小时）才轮到，根本停不了。
  半成品怎么处理：PNG/EXR 序列留在输出目录，但比总数少，回包写清
  “不完整，不能当正式结果用”，界面也不会把它当完成来显示；
  ProRes/MP4 是单个文件，停了就删掉半截文件，不留假的“完成品”；
  原片和输入文件永远不删。没任务时点停止回 stopped:false +
  state:idle，不算错；10 秒内没停下来回 state:stopping，也不假装
  停了。停止超时 / 桥退出时 C++ 侧有 failsafe 解锁：把超时的
  任务 id 记成 m_timedOutId，晚到的回包按超时旧任务丢掉，导航
  一定解开。超时后点停止也能发出去（第 19 轮修的：`stopCurrentTask`
  以前要求 `m_pendingId != -1`，超时后它已经是 -1，发不出去，
  超时后桥里还在跑的任务只能关窗口停；现在认 `m_timedOutId`，
  超时后也能停它）。桥退出时 `m_timedOutId` 必须清掉（第 19 轮修的：
  旧任务跟着桥一起死了，再也不会回包，不清的话桥重启后
  `sendRequest` 会一直拒掉新请求，只能重启软件）。
  下载不走 stopTask：下载是后台线程，模型管理窗口里
  有自己的“停止下载”按钮，调 `cancelDownload`，下了一半的
  `.part` 留着，下次断点续传。
  短请求（读模型列表、读预设、读压缩列表）和 downloadModel
  不锁导航：短请求几秒就回；downloadModel 立刻回“started”，
  下载本身在模型管理窗口里后台跑，切页不销毁那个窗口。

## 按窗口分的错误日志

每个窗口一个文件：`logs/<窗口>.log`（导入 / 粗选 / 抠像 / 精修 /
导出 / 模板演示 / 模型管理），和桥写的是同一个目录、同一个格式：
`[2026-12-10 15:00:00] [抠像] [开始抠像] 错码=RUNNER_FAILED | 原因=……`
只记出错的（error / 失败 / 出错相关的警告），成功的 info 不记，
文件小，好发给别人看。桥和 runner 的错按调它的窗口归类：界面发
请求时带 `params["window"]`（如“抠像”），桥按它分文件；界面本地
的校验错（比如没选视频就点开始）由页面自己记进来。用户点的停止
也记一条（错码 TASK_STOPPED）：任务没完成，留着以后能查到为什么
半成品不完整。每个窗口工具栏里的“导出日志”按钮只导这个窗口的
出错日志：一条都没有就提示“这个窗口没有出错日志”，不导出空文件；
文件名带窗口名 + 日期时间，如“抠像_错误日志_20261210_150000.log”。
日志文件被别的程序占住打不开时，导出会直说“打不开”，不假装
“这个窗口没有出错日志”；文件在、能打开、就是空的，也算
“没有出错日志”（第 19 轮修的：以前只要文件在就报“打不开”，
空文件也会误报）。写导出文件时中途写失败（比如磁盘满了）也会
直说文件不完整，不谎称“已导出 N 条”。单个窗口的日志超过 1MB
时截到最后 1000 行，免得跑得久的任务把日志目录撑满。
实现：桥侧 `bridge/error_log.py`
的 `_log_error` / `getErrorLog`，界面侧
`ui_runtime/cpp/runtime/mattebox_error_log.{h,cpp}`。

## 模型检测

启动时 `listModules` 扫一遍模块文件夹在不在：缺 sam2 就置灰“粗选”页，
缺 matanyone2 置灰“抠像”页，缺 vitmatte 置灰“精修”页。
置灰不是藏起来（CC 2026-12-10 决定，可以改模板控件）：
导航项一直可见，按钮禁用（模板主题画成 0.42 透明度），tooltip 写清
缺什么、去哪下（如“粗选还没装：去模型管理下载 SAM2”）。
实现位置：`SideNavigation::setPageAvailable`（MatteBox 这份拷贝，
`ui_runtime/cpp/ui/controls/side_navigation.cpp`）——原来的行为是
把导航项高度动画收到 0 再 `setVisible(false)`，现已改掉，只改启用
状态和 tooltip，不动 slot 的显隐；`hideEvent` 里也不再按缺模块藏项。
只改 MatteBox 这份拷贝，不动上游 CRoundedFrame-cc 仓库，
也不改 `~/workspace/winbox_new/`（Win_box 的导航行为不受影响；
模板演示窗口 TemplateWindow 不在 MatteBox 的编译目标里）。
权重状态另外由 `getModelStatus` 查，模型管理窗口里按模型显示
“已安装/未安装”。缺模块不影响打开软件。
保存的上次页面是缺模块的页时，主窗口启动后会回到导入页
（导入页不依赖任何模块，永远可用）。

## 模板规矩

见 `AGENTS.md`。要点：菜单用 AppMenu，按钮用 ActionButton，
输出区用 MarkdownView；独立窗口用 ChildWindowHost；
手写文件超 1500 行要责任审计，超 2000 行构建失败。
MatteBox 自己的规矩比模板更紧：一个文件只干一件事，行数超了
先拆文件，别等（CC 2026-12-10）；桥有 1000 行回归测试钉着。
