# 安装

## Windows（正式用）

1. 装 Qt 6.11 + MSVC 2022。模板要求 Qt 6.11，构建工具是
   `dev\tools\build_windows.cmd`，不要直接调 `cmake --build`。
2. 装 Python 3.10/3.12（64 位），加进 PATH。
3. 克隆仓库：
   ```
   git clone https://github.com/cc-silence/Aikey.git
   cd Aikey
   ```
4. 从本地模板仓库复制 `dev/third_party` 的二进制（7zip 的 7z.dll/7z.exe）和
   `ui_runtime/resources` 的图标，否则 CMake 配置会失败。
5. 构建：
   ```
   dev\tools\build_windows.cmd
   ```
   构建日志在 `build/compile.log`。
6. 打包：`dev\tools\package_windows.cmd`，最终包在 `dist/`。
   解压后只有两项：启动器 + `runtime/` 目录。第一次启动后在根目录生成 `config/`。

## Python 环境

```bat
pip install -r runtime/common/requirements-common.txt
pip install -r modules/sam2/requirements.txt
pip install -r modules/matanyone2/requirements.txt
pip install -r modules/vitmatte/requirements.txt
```

另外要装的：

```bat
pip install git+https://github.com/facebookresearch/sam2.git
git clone https://github.com/pq-yang/MatAnyone2
cd MatAnyone2 && pip install -e .
```

注意：5060 Ti 要用新版 PyTorch（带 CUDA 12.8 以上），老版认不出 50 系显卡。

## 模型

模型权重不随代码发布。打开软件 → 左下角设置按钮 → 模型管理，按
[MODEL_MANAGER.md](MODEL_MANAGER.md) 下载。只拷 `MatteBox.exe` + `core/`
去联网电脑也能下。

## Linux（只能跑 Python 部分）

本机无 Qt6 开发包，C++ 界面编不了。Linux 上只能跑测试：

```
python3 tests/run_tests.py
```
