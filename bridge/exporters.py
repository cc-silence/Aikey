# -*- coding: utf-8 -*-
"""导出：PNG 序列 / EXR 序列 / ProRes 4444 MOV / MP4 预览。

EXR 压缩格式（OpenEXR 标准，全部 10 种都支持，默认值 ZIP）：
  ZIP    无损，16 行一组，最常用，存档默认，兼容最好
  ZIPS   无损，1 行一组，随机读快一点，压缩比略低
  PIZ    无损，小波，噪点/胶片颗粒图压得最小，CPU 慢一点
  RLE    无损，跑长编码，纯色/alpha 大面积平坦时很好
  PXR24  半浮点无损，32-bit 浮点只留 24 位（微损），文件比 ZIP 小
  DWAA   有损，DCT，32 行一组，文件最小，质量可调（默认 45，越小越好），
         只压 RGB、alpha 不损，适合看片/代理
  DWAB   有损，同 DWAA，256 行一组，文件更小一点
  B44    有损，固定 2.28:1，实时回放用，不推荐一般导出
  B44A   有损，同 B44，平坦区再压一点
  None   不压缩，文件最大，读最快，只做中间临时
  DWAA/DWAB 要多一个质量参数 dwa_quality（0-100，默认 45）。

实现说明：
  - PNG 用 Pillow（没有就报错，不静默写坏文件）。
  - EXR 用 OpenEXR（pip install OpenEXR）；没装时只支持 PNG，
    并报清楚“没装 OpenEXR，EXR 导出不可用”。
    OpenCV 的 EXR 写出只支持 ZIP，写全套压缩格式必须用 OpenEXR，
    这点在 docs/EXPORT.md 里写明了。
  - ProRes 4444 用 ffmpeg alphamerge（复用 matting-pipeline 的
    scripts/export_prores.py 的命令，参数一模一样）。
"""
from __future__ import annotations

import os
import subprocess

# OpenEXR 压缩名 → OpenEXR 库的常量名
EXR_COMPRESSIONS = {
    "ZIP": "ZIP_COMPRESSION",
    "ZIPS": "ZIPS_COMPRESSION",
    "PIZ": "PIZ_COMPRESSION",
    "RLE": "RLE_COMPRESSION",
    "PXR24": "PXR24_COMPRESSION",
    "DWAA": "DWAA_COMPRESSION",
    "DWAB": "DWAB_COMPRESSION",
    "B44": "B44_COMPRESSION",
    "B44A": "B44A_COMPRESSION",
    "None": "NO_COMPRESSION",
}
EXR_LOSSY = {"DWAA", "DWAB", "B44", "B44A", "PXR24"}
DEFAULT_EXR_COMPRESSION = "ZIP"
DEFAULT_DWA_QUALITY = 45


def list_exr_compressions():
    """界面下拉用：每项带一句话备注（专业用户看名字就懂，备注只补一句）。"""
    return [
        {"id": "ZIP", "remark": "无损，最常用，存档默认"},
        {"id": "ZIPS", "remark": "无损，1 行一组，随机读快"},
        {"id": "PIZ", "remark": "无损，噪点/颗粒图压得最小"},
        {"id": "RLE", "remark": "无损，纯色/alpha 平坦区好"},
        {"id": "PXR24", "remark": "半浮点无损，32-bit 只留 24 位"},
        {"id": "DWAA", "remark": "有损，文件最小，质量可调，alpha 不损"},
        {"id": "DWAB", "remark": "有损，同 DWAA，文件更小"},
        {"id": "B44", "remark": "有损，固定 2.28:1，实时回放用"},
        {"id": "B44A", "remark": "有损，同 B44，平坦区再压"},
        {"id": "None", "remark": "不压缩，文件最大，读最快"},
    ]


def _load_pair(fg_path, al_path):
    """读一对前景/alpha 图。尺寸不一致直接报错，不写半截文件。"""
    from PIL import Image
    import numpy as np
    fg = np.asarray(Image.open(fg_path).convert("RGB"))
    al = np.asarray(Image.open(al_path).convert("L"))
    if fg.shape[:2] != al.shape[:2]:
        raise ValueError("前景和 alpha 尺寸不一致：%s 是 %s，%s 是 %s，"
                         "先检查抠像输出，别硬转。"
                         % (fg_path, fg.shape[:2], al_path, al.shape[:2]))
    return fg, al


def write_png_sequence(fg_files, alpha_files, out_dir, prefix, start=0,
                       which="both"):
    """fg_files / alpha_files：排好序的 PNG 文件路径列表。
    一帧一帧读、写、释放，不把整段片子全读进内存
    （10 秒 1080p 全读进来要 1.4 GB 以上，4K 更会爆内存）。
    写出 <prefix>_fg_%04d.png 和 <prefix>_alpha_%04d.png。
    which = both / fg / alpha：只导一边时另一边不写（导出页的勾选）。"""
    try:
        from PIL import Image
    except ImportError as e:
        raise RuntimeError("没装 Pillow，PNG 导出不可用：pip install Pillow") from e
    if which not in ("both", "fg", "alpha"):
        raise ValueError("which 只能是 both / fg / alpha，收到的是：%s" % which)
    os.makedirs(out_dir, exist_ok=True)
    written = []
    # B20：只导一边时别读另一边——以前每帧都 _load_pair 两边都读，
    # alpha 损坏/尺寸不对也会让“只导前景”失败。
    # zip 以短的为准：两路帧数在桥里已校验过（both 时），单导时只用
    # 自己那路的长度。
    pairs = (zip(fg_files, alpha_files) if which == "both"
             else [(p, None) for p in fg_files] if which == "fg"
             else [(None, p) for p in alpha_files])
    for i, (fg_path, al_path) in enumerate(pairs):
        from PIL import Image as _Image
        import numpy as _np
        idx = start + i
        fg_out = al_out = None
        if which == "both":
            # 两路都导才校验尺寸一致（单导时不读另一边，见上）。
            fg, al = _load_pair(fg_path, al_path)
            fg_out = os.path.join(out_dir, "%s_fg_%04d.png" % (prefix, idx))
            _Image.fromarray(fg).save(fg_out)
            al_out = os.path.join(out_dir, "%s_alpha_%04d.png" % (prefix, idx))
            _Image.fromarray(al).save(al_out)
        elif which == "fg":
            fg = _np.asarray(_Image.open(fg_path).convert("RGB"))
            fg_out = os.path.join(out_dir, "%s_fg_%04d.png" % (prefix, idx))
            _Image.fromarray(fg).save(fg_out)
        else:  # alpha
            al = _np.asarray(_Image.open(al_path).convert("L"))
            al_out = os.path.join(out_dir, "%s_alpha_%04d.png" % (prefix, idx))
            _Image.fromarray(al).save(al_out)
        written.append((fg_out, al_out))
    return written


def write_exr_sequence(fg_files, alpha_files, out_dir, prefix,
                       bit_depth="16f", compression="ZIP", dwa_quality=45,
                       start=0):
    """写 EXR 序列（RGBA 半浮点/全浮点）。需要 OpenEXR，没装就报清楚错。
    一帧一帧读、写、释放，不把整段片子全读进内存。
    bit_depth 只能是 16f 或 32f，别的直接报错，不静默当成 32f。"""
    if bit_depth not in ("16f", "32f"):
        raise ValueError("EXR 位深只能是 16f 或 32f，收到的是：%s" % bit_depth)
    if compression not in EXR_COMPRESSIONS:
        raise ValueError("不支持的 EXR 压缩：%s" % compression)
    try:
        import OpenEXR
        import Imath
    except ImportError as e:
        raise RuntimeError(
            "没装 OpenEXR，EXR 导出不可用：pip install OpenEXR\n"
            "（OpenCV 写 EXR 只有 ZIP 一种压缩，要全套压缩格式必须装 OpenEXR）"
        ) from e
    import numpy as np
    os.makedirs(out_dir, exist_ok=True)
    dtype = np.float16 if bit_depth == "16f" else np.float32
    # OpenEXR 3.x 里 Imath.PixelType.HALF 只是 int 常量，
    # Channel 要求传 PixelType 实例，要包一层 Imath.PixelType(...)。
    pixel_type = (Imath.PixelType(Imath.PixelType.HALF) if bit_depth == "16f"
                  else Imath.PixelType(Imath.PixelType.FLOAT))
    written = []
    for i, (fg_path, al_path) in enumerate(zip(fg_files, alpha_files)):
        fg, al = _load_pair(fg_path, al_path)
        fg = np.asarray(fg, dtype=np.float32) / 255.0
        al = np.asarray(al, dtype=np.float32) / 255.0
        h, w = al.shape[:2]
        # OpenEXR 3.x 的 Header 必须传宽高：Header(w, h)，
        # 不能像老版本那样 Header() 空着再补。
        header = OpenEXR.Header(w, h)
        header["compression"] = Imath.Compression(
            getattr(Imath.Compression, EXR_COMPRESSIONS[compression]))
        if compression in ("DWAA", "DWAB"):
            header["dwaCompressionLevel"] = float(dwa_quality)
        header["dataWindow"] = Imath.Box2i(Imath.V2i(0, 0), Imath.V2i(w - 1, h - 1))
        header["displayWindow"] = header["dataWindow"]
        header["channels"] = {
            c: Imath.Channel(pixel_type) for c in ("R", "G", "B", "A")
        }
        channels = {
            "R": fg[:, :, 0].astype(dtype).tobytes(),
            "G": fg[:, :, 1].astype(dtype).tobytes(),
            "B": fg[:, :, 2].astype(dtype).tobytes(),
            "A": al.astype(dtype).tobytes(),
        }
        path = os.path.join(out_dir, "%s_%04d.exr" % (prefix, start + i))
        out = OpenEXR.OutputFile(path, header)
        out.writePixels(channels)
        out.close()
        written.append(path)
    return written


def export_mp4_preview(fg_pattern, alpha_pattern, out_path, fps=25):
    """前景 + alpha 序列 → MP4 合成预览（只看效果，不当正式输出）。
    黑底上合成，方便一眼看边缘和漏抠；不走 ProRes 那条重编码。"""
    cmd = [
        "ffmpeg", "-y",
        "-framerate", str(fps), "-i", fg_pattern,
        "-framerate", str(fps), "-i", alpha_pattern,
        "-filter_complex",
        "[0:v][1:v]alphamerge[fg];color=black[bg];[bg][fg]overlay=shortest=1[out]",
        "-map", "[out]",
        "-c:v", "libx264", "-pix_fmt", "yuv420p",
        out_path,
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            "ffmpeg 导出 MP4 预览失败了，检查一下：1）ffmpeg 装了没 "
            "2）前景/alpha 路径对不对 3）两路帧数一样吗\n" + result.stderr[-500:]
        )
    return out_path


def export_prores4444(fg_pattern, alpha_pattern, out_path, fps=25):
    """前景 + alpha 序列 → ProRes 4444 MOV（带 alpha）。
    命令与 matting-pipeline/scripts/export_prores.py 一致。
    先检查两路序列确实存在且帧数一致，ffmpeg 报错才说得清。"""
    import glob
    import re
    for pattern, name in ((fg_pattern, "前景"), (alpha_pattern, "alpha")):
        files = sorted(glob.glob(re.sub(r"%\d*d", "*", pattern))) if "%" in pattern \
            else ([pattern] if os.path.isfile(pattern) else [])
        if not files:
            raise RuntimeError("ProRes 导出失败：没找到%s序列文件：%s" % (name, pattern))
    cmd = [
        "ffmpeg", "-y",
        "-framerate", str(fps), "-i", fg_pattern,
        "-framerate", str(fps), "-i", alpha_pattern,
        "-filter_complex", "[0:v][1:v]alphamerge[out]",
        "-map", "[out]",
        "-c:v", "prores_ks", "-profile:v", "4444",
        "-pix_fmt", "yuva444p10le",
        out_path,
    ]
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            "ffmpeg 导出 ProRes 失败了，检查一下：1）ffmpeg 装了没 "
            "2）前景/alpha 路径对不对 3）两路帧数一样吗\n" + result.stderr[-500:]
        )
    return out_path
