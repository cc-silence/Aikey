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
{"event": "downloadProgress", "data": {"model_id": "matanyone2", "done": 123456, "total": 400000000, "speed": 1234567}}
```

方法一览：ping、listModules、getModelStatus、getDefaults、listExrCompressions、
importVideo、sam2Track、matanyone2Matte、vitmatteRefine、export、
downloadModel、getDownloadStatus、pauseDownload、cancelDownload。

错误码（以 bridge/mattebox_bridge.py 的实际实现为准）：
MODULE_NOT_INSTALLED（模块文件夹缺失）、MODEL_NOT_INSTALLED（权重缺失）、
MODEL_UNKNOWN（不认识这个模型）、MODEL_GATED（门控仓库，先申请权限）、
FILE_NOT_FOUND（视频文件不存在）、METHOD_UNKNOWN（没有这个方法）、
EXPORT_NO_INPUT（导出没有输入）、EXPORT_NO_FRAMES（没找到序列文件）、
EXPORT_FRAME_MISMATCH（前景和 alpha 帧数不一样）、
EXPORT_UNKNOWN_FORMAT（不支持的导出格式）、EXPORT_NO_PILLOW（没装 Pillow）。

## 进程管理

- C++ 只起一个桥进程（MatteBoxBridgeClient 是唯一的 owner），
  页面不自己起桥进程。
- 退出时先关 stdin，等 2 秒，再 terminate，超时才 kill。
- 桥意外退出：最多重启一次，再崩就报清楚错，不死循环。
- 单个请求超时 30 秒：只判这个请求失败，不杀桥。

## 模型检测

启动时 `listModules` 扫一遍：模块文件夹在不在、权重在不在。
缺哪个，哪个页置灰，tooltip 写清缺什么、去哪下。缺模块不影响打开软件。

## 模板规矩

见 `AGENTS.md`。要点：菜单用 AppMenu，按钮用 ActionButton，
输出区用 MarkdownView；独立窗口用 ChildWindowHost；
手写文件超 1500 行要责任审计，超 2000 行构建失败。
