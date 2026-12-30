"""Show matched-depth camera pairs, with background variation as the only change."""
import argparse
import json
from pathlib import Path
import subprocess
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "python/tools"))
from water_console import Demo, preset


def render(dest, ffmpeg):
    dest.mkdir(exist_ok=False, parents=True)
    font = "/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc"
    fonts = {n: ImageFont.truetype(font, n, index=2) for n in (17, 20, 23, 28)}
    paper, ink, mint = "#091c24", "#e7f2f2", "#81dfcb"
    def label(img, x, y, text, size=20, color=ink):
        ImageDraw.Draw(img).text((x, y), text, font=fonts[size], fill=color)

    demo = Demo(dest, paired=True)
    settings = preset(3, seed=19, flow_mps=[0, -.35, 0], caustics=0, snow=0)
    settings.update(patchiness=.85, patch_m=1.6)
    def capture(cfg, reset):
        rgb, _ = demo.step(cfg, reset, False, False, False, 0, 0, 0)
        return rgb

    def scores(frame):
        return [round(float(frame[130:230, x:x+100, 1].std()), 2) for x in (171, 369)]

    movie = subprocess.Popen([ffmpeg, "-loglevel", "error", "-n", "-f", "rawvideo", "-pix_fmt",
                              "rgb24", "-s", "1344x564", "-framerate", "30", "-i", "-", "-an",
                              "-c:v", "libx264", "-threads", "4", "-crf", "15", "-pix_fmt",
                              "yuv420p", "-movflags", "+faststart", dest / "water.mp4"],
                             stdin=subprocess.PIPE)
    stills, measurements = [], []
    try:
        original = capture(dict(settings, patchiness=0), True)
        stills.append((original, "均匀水体", "两块标板都很模糊"))
        for i in range(301):
            frame = capture(settings, i==0)
            measurements.append(scores(frame))
            if i==0:
                stills.append((frame, "局部清浊  ·  起始", "左侧清晰，右侧模糊"))
            if i==190:
                stills.append((frame, "水流推动  ·  6.33 秒后", "左侧模糊，右侧清晰"))
            page = Image.new("RGB", (1344,564), paper)
            label(page,24,12,"同一深度的两块标板，随水流交替变清、变浑",28)
            label(page,1010,23,"MarisSim    /    合成水池演示",20,mint)
            label(page,24,73,"原版    ·    均匀水体",23,mint)
            label(page,680,73,"新版    ·    局部清浊",23,mint)
            label(page,1210,75,f"{i/30:05.2f} 秒")
            page.paste(Image.fromarray(original), (24,116))
            page.paste(Image.fromarray(frame), (680,116))
            label(page,24,501,"相机与曝光固定    /    两块标板均在前方 4 米    /    第 3 档    /    关闭气泡、扬沙和焦散")
            label(page,1076,501,"水流向右    0.35 m/s    →",20,mint)
            movie.stdin.write(page.tobytes())
    finally:
        demo.close()
        movie.stdin.close()
        if movie.wait():
            raise RuntimeError("Video failed")
    report = dict(config=settings, uniform=scores(original), green_std_8bit=measurements,
                  note="Left/right standard deviations over mirrored 100x100 target patches, 30 fps")
    (dest/"contrast.json").write_text(json.dumps(report, indent=2))
    print("uniform, start, 6.33s:", report["uniform"], measurements[0], measurements[190])
    sheet = Image.new("RGB", (1000, 1000), paper)
    label(sheet,24,17,"同一机位    /    两块标板都在前方 4 米",28)
    label(sheet,714,26,"MarisSim    ·    合成水池",20,mint)
    for i,(frame,title,note) in enumerate(stills):
        y = 86+i*300
        sheet.paste(Image.fromarray(frame).resize((512,288), Image.Resampling.LANCZOS),(24,y))
        label(sheet,574,y+55,title,23,mint)
        label(sheet,574,y+108,note,28)
        label(sheet,574,y+175,"第 3 档    ·    相同曝光    ·    无扬沙",17,"#a7bdc5")
    sheet.save(dest/"compare.png")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    render(args.out, args.ffmpeg)
