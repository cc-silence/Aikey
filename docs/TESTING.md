# 测试清单

## 能在 Linux 本机测的（已跑，见 TEST_REPORT.md）

| 测试 | 命令 | 覆盖 |
|---|---|---|
| Python 语法 | `python3 -m py_compile bridge/*.py modules/*/runner.py` | 全部 Python 文件能编 |
| 桥协议往返 | `python3 tests/run_tests.py` | NDJSON 请求/回包、ping、listModules、getModelStatus、getDefaults、listExrCompressions |
| 模块缺失 | 同上 | 没装的模型报 MODULE_NOT_INSTALLED / MODEL_NOT_INSTALLED，中文人话，不假成功 |
| 下载器 | 同上 | 对本地小文件做断点续传、校验 SHA256、进度回调 |
| trimap | 同上 | 阈值/腐蚀/扩张、未知带宽计算、cv2 缺失时的 numpy 兜底 |
| 导出 | 同上 | PNG 序列、EXR 序列（有 OpenEXR 时测 10 种压缩）、ProRes 命令生成 |
| 导航 | 代码核对 | 6 页键名、图标、模板演示页仍在、缺模块灰掉的逻辑 |

## 只能在 Windows 上测的（待实测，CC 在他电脑上做）

打勾清单（测完把结果填进 TEST_REPORT.md）：

- [ ] C++ 编译通过（Qt 6.11 MSVC 2022，`dev\tools\build_windows.cmd`）
- [ ] 打包成功（`dev\tools\package_windows.cmd`，dist/ 里只有启动器 + runtime/）
- [ ] 软件能打开，左导航 6 页都能点，模板演示页是模板原样的文件浏览器
- [ ] 模型管理：列表 17 个模型都有，下拉选版本，下国外的 sam2 tiny 能下完，
      断点续传能用，SHA256 校验能用
- [ ] 导入：拖一段 5-10 秒 1080p 视频，第一帧预览出来，信息对得上
- [ ] 粗选：点一下人，开始跟踪，全片 mask 出来，跟丢能补点
- [ ] 抠像：MatAnyone 2 跑完，前景 + alpha 都有，头发边缘没明显闪烁
- [ ] 精修：选一帧有问题的，ViTMatte 修完 alpha 变好了，撤销能还原
- [ ] 导出：PNG 序列、EXR 序列（ZIP 和 PIZ 各一）、ProRes 4444 都能导出，
      Nuke / Resolve 里能正常合成
- [ ] 5060 Ti 推理速度：1080p 一段 5 秒大概多久、显存占多少
- [ ] 缺模块：删掉 `modules/matanyone2/`，软件照常打开，抠像页灰掉并写清原因
- [ ] 参数保存：改个参数关掉再打开，还是上次的值
- [ ] 导航锁：跟踪/抠像跑着的时候，左导航 6 个页和设置按钮都点不了，
      跑完自动解开；关窗口能停（Phase 1 没有中途停止按钮）
- [ ] 截范围：导入时开始帧填 50，跟踪、抠像、精修、导出都正常，
      导出的帧数和截取段一致（抠像用的临时视频在视频旁边
      `<视频名>_matte_input.mp4`）
- [ ] 打点帧越界：粗选页打点帧填一个很大的数，点跟踪会提示“超出范围”，
      不是英文报错；精修页关键帧同理
- [ ] MP4 预览：导出勾“合成预览视频”，出来的 MP4 是原片尺寸
      （1080p 的片子不再是 320x240 一小块）
- [ ] 坏文件名：视频名带 `[1]`、中文、空格，导入、跟踪、导出都正常

## 不能测的（要写清楚）

- 真实素材抠像质量：只能用 CC 的真实素材看，没有标准答案。
- VideoMaMa 在 5060 Ti 上能不能跑：显存要求很高，未验证，备选。
- SAM3 / SAM3.1：门控仓库，没批权限下不了。
