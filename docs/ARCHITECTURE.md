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
bridge/                  桥 + 模型目录 + 下载器 + trimap + 导出
ui_runtime/              C++ 界面
  cpp/main.cpp           入口：找 Python、起桥、开主窗口
  cpp/ui/windows/        MatteBoxMainWindow（导航 + 页面 + 模型管理）
  cpp/ui/pages/          5 个抠像页（mattebox_pages.*）
  cpp/runtime/           MatteBoxBridgeClient（唯一的桥 owner）
  cpp/ui/controls/       SideNavigation（6 页 + 设置按钮）
docs/  tests/  dev/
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
downloadModel、getDownloadStatus、pauseDownload、cancelDownload。

事件一览（桥主动推）：downloadProgress（下载进度/完成/失败）、
taskProgress（任务进度：SAM2 逐帧报，MatAnyone2 只报开始/结束）。

注意：`listModules` 只看模块文件夹在不在（`installed`），不看权重；
权重状态是 `getModelStatus` 的事（`installed`/`supported`/`path`）。

流程关键点：`importVideo` 不只读视频信息，还会把视频解成帧
（`frame_dir`，视频旁边的 `<视频名>_frames` 文件夹），`sam2Track`
必须传这个 `frame_dir`；`vitmatteRefine` 要传 `image`（关键帧图）/
`mask`（这帧的粗 mask）/`out`（输出 alpha），不是 `frame_dir`。

错误码（以 bridge/mattebox_bridge.py 的实际实现为准）：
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
MODEL_UNSUPPORTED（模型在 Phase 1 跑不了，如 MEMatte / BiRefNet）、
VIDEO_UNREADABLE（视频读不到信息）、NO_PROBE_TOOL（既没有 ffprobe
也没有 OpenCV，读不到视频信息）、BRIDGE_GONE（桥退出了，C++ 侧）、
INTERNAL_ERROR（内部错误，看桥日志）、BAD_JSON（请求不是合法 JSON）。
注意：EXPORT_NO_PILLOW 不存在——桥不发这个错码（Pillow 缺失时
trimap 的 erode/dilate 0 会报错 PARAM_INVALID，见 bridge 实现）。

## 进程管理

- C++ 只起一个桥进程（MatteBoxBridgeClient 是唯一的 owner），
  页面不自己起桥进程。
- 退出时先关 stdin，等 2 秒，再 terminate，超时才 kill。
- 桥意外退出：最多重启一次，再崩就报清楚错，不死循环。
- 单个请求默认超时 30 秒：只判这个请求失败，不杀桥。跟踪/抠像的超时是
  60 分钟，精修/导出是 10 分钟（调用方传 timeoutMs，报错里写的是实际秒数）。
- 同一时间只发一个需要等结果的请求：第二个会立刻报错“上一个请求还没回”，
  不静默丢掉。切页会销毁旧页，进行中的请求回包就没人收了（桥继续跑完，
  但界面收不到结果）：切页前等跑完，取消协议是 Phase 2。

## 模型检测

启动时 `listModules` 扫一遍模块文件夹在不在：缺 sam2 就藏起“粗选”页，
缺 matanyone2 藏“抠像”页，缺 vitmatte 藏“精修”页（`setPageAvailable`
是把导航项隐藏，不是置灰——AGENTS.md 里写的“灰掉那一页”和代码行为
不一致，待 CC 定：要改成置灰还是改 AGENTS.md 的措辞）。权重状态另外
由 `getModelStatus` 查，模型管理窗口里按模型显示“已安装/未安装”。
缺模块不影响打开软件。

## 模板规矩

见 `AGENTS.md`。要点：菜单用 AppMenu，按钮用 ActionButton，
输出区用 MarkdownView；独立窗口用 ChildWindowHost；
手写文件超 1500 行要责任审计，超 2000 行构建失败。
