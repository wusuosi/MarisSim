"""Render the offline fixture to an annotated H.264 video with ffmpeg."""
import argparse
from pathlib import Path
import subprocess
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python/tools"))
from water_console import Demo, preset


def render(out, ffmpeg):
    out.parent.mkdir(parents=True, exist_ok=True)
    demo = Demo(out.parent)
    fonts = {size: ImageFont.truetype("/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc",
                                     size, index=2) for size in (17, 20, 24, 31)}
    cmd = [ffmpeg, "-loglevel", "error", "-n", "-f", "rawvideo", "-pix_fmt", "rgb24",
           "-s", "1344x624", "-framerate", "30", "-i", "-", "-an", "-c:v", "libx264",
           "-threads", "4", "-crf", "16", "-pix_fmt", "yuv420p", "-movflags", "+faststart", out]
    movie = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    levels = [preset(i) for i in range(1, 5)]
    chapters = [
        (45, "01    清澈水体", "红黄立柱位于 2.9 m，棋盘格位于 4 m。", 0, 0),
        (45, "02    轻度浑浊", "远处池壁对比度下降，红色先褪去。", 1, 0),
        (45, "03    中度浑浊", "4 m 棋盘格只剩浅浅的轮廓，声呐仍能辨认。", 2, 0),
        (45, "04    重度浑浊", "相机看不清前方目标，声呐里仍可见回波。", 3, 0),
        (105, "05    局部扬沙", "局部泥沙随水流向右移动，比较棋盘格和回波变化。", 0, 3),
        (120, "06    近场补光与尾流", "先开灯，再反推。观察掠过镜头的近场气泡。", 1, 0),
        (241, "07    气泡幕与声影", "左前方 2 m 的气泡遮住了后方目标的回波。", 0, 2),
    ]
    try:
        for count, title, note, idx, kind in chapters:
            for t in range(count):
                cfg = levels[idx].copy()
                led = False
                jet = 0
                emit = kind
                if kind == 3:
                    cfg.update(flow_mps=[0, -.31, 0])
                    emit = 3 if t < 38 else 0
                if title.startswith("06"):
                    cfg.update(snow=1, size=1.6)
                    led = t>=24
                    jet = -.8 if 46<=t<85 else 0
                if kind == 2:
                    cfg.update(snow=.2,caustics=0)
                    if t>=36:
                        emit = 0
                        note = "已停泡。气泡继续上浮，声影随覆盖范围缩小。"
                    if t>=166:
                        note = "气泡团已离开声呐波束，后方回波恢复。镜头里仍有上浮的气泡。"
                rgb, fan = demo.step(cfg, t==0, False, False, led, emit, .95, jet)
                image = Image.new("RGB", (1344, 624), "#0b1b25")
                draw = ImageDraw.Draw(image)
                def label(x, y, txt, size, color="#e8f4f6"):
                    draw.text((x, y), txt, fill=color, font=fonts[size])
                label(24, 18, title, 31)
                label(898, 26, "MarisSim    /    合成标定池    ·    非 UE 采集", 20, "#e8b879")
                label(24, 85, "水下相机     /     640 × 360", 20, "#68d8ce")
                label(680, 85, "前视声呐     /     图像域近似响应", 20, "#68d8ce")
                image.paste(Image.fromarray(rgb), (24, 125))
                image.paste(Image.fromarray(fan), (680, 125))
                label(24, 506, note, 24)
                label(24, 561, f"能见距离设定   {cfg['visibility_m']:g} m       ·       低频       ·       量程   10 m", 17, "#98b8c3")
                label(1124, 560, f"帧   {t:03}      /      {t/30:.2f} s", 17, "#98b8c3")
                draw.rectangle((24,602,1320,605), fill="#23414a")
                draw.rectangle((24,602,24+1296*(t+1)/count,605), fill="#68d8ce")
                movie.stdin.write(image.tobytes())
    finally:
        demo.close()
        movie.stdin.close()
        if movie.wait():
            raise RuntimeError("Encoder failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    render(args.output, args.ffmpeg)
