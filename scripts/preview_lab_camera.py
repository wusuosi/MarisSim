"""Side-by-side lab replay and stills using the same native camera as validation."""
import argparse
from pathlib import Path
import subprocess
import tempfile

import cv2
import numpy as np
from PIL import Image, ImageDraw, ImageFont
from check_lab_camera import ROOT, Record, native

PAPER, TEXT, MINT, MUTED = "#09171e", "#edf5f5", "#7ae4c6", "#acc0ca"
FACE = "/usr/share/fonts/opentype/noto/NotoSansCJK-Medium.ttc"
COLUMNS = (24, 552, 1080)


def label(page, xy, text, size=18, color=TEXT):
    font = ImageFont.truetype(FACE, size, index=2)
    ImageDraw.Draw(page).text(xy, text, font=font, fill=color)


def layout(count):
    page = Image.new("RGB", (1616, 164+count*320), PAPER)
    label(page, (24, 13), "实验室水池    /    水下相机对照", 28)
    label(page, (1250, 22), "MarisSim      ·      512 × 272      ·      RGB", 18, MINT)
    for x, text, color in zip(COLUMNS, ("相机实拍", "优化后", "原版 UE"), (TEXT, MINT, MUTED)):
        label(page, (x, 66), text, 23, color)
    label(page, (24, page.height-50),
          "实拍按固定镜头模型取景，保持原亮度。仿真使用同帧 UE 录像，离线执行相机成像代码。", 17, MUTED)
    return page


def paste(page, row, play, key, images):
    y = 104+320*row
    for x, img in zip(COLUMNS, images):
        page.paste(Image.fromarray(img), (x, y))
    label(page, (24, y+278), f"Play {play}     /     第 {key} 帧", color=MINT)
    label(page, (552, y+278), "同一套参数", 17, MUTED)
    label(page, (1080, y+278), f"L_Play{play}OpticalFixture", 17, MUTED)


def export(source, out, ffmpeg, scores):
    cv2.setNumThreads(1)
    out.mkdir(parents=True, exist_ok=False)
    sheet, worst = layout(4), layout(2)
    base = layout(1)
    # Contiguous 6 second clips at the capture cadence. Keep the original
    # frame order and timing, with no frame interpolation or exposure lift.
    movie = subprocess.Popen([ffmpeg, "-loglevel", "error", "-n", "-f", "rawvideo", "-pix_fmt",
                              "rgb24", "-s", "1616x484", "-framerate", "10", "-i", "-", "-an",
                              "-c:v", "libx264", "-crf", "13", "-threads", "4", "-pix_fmt",
                              "yuv420p", "-movflags", "+faststart", out/"lab.mp4"], stdin=subprocess.PIPE)
    try:
        with tempfile.TemporaryDirectory(dir=out) as temp:
            fn = native(Path(temp))
            for j, (play, starts, stills) in enumerate([(2, (94, 234), (120, 264)),
                                                        (5, (770, 1030), (790, 1052))]):
                data = Record(source, play)
                stats = np.loadtxt(scores/f"play{play}.csv", delimiter=",", skiprows=1)
                np.testing.assert_array_equal(stats[:, 0], data.ids)
                test = np.flatnonzero(data.test)
                index = test[np.argmax(stats[test, 2])]
                def frame(i):
                    after, _ = data.render(fn, i)
                    return data.reference(i), after, data.ue[i]
                paste(worst, j, play, data.ids[index], frame(index))
                for start in starts:
                    for key in range(start, start+60):
                        i = key-data.ids[0]
                        images = frame(i)
                        page = base.copy()
                        paste(page, 0, play, key, images)
                        movie.stdin.write(page.tobytes())
                        if key in stills:
                            assert data.test[i]
                            paste(sheet, 2*j+stills.index(key), play, key, images)
    finally:
        movie.stdin.close()
        if movie.wait():
            raise RuntimeError("ffmpeg encoding failed")
    sheet.save(out/"comparison.png")
    worst.save(out/"largest_errors.png")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--source", type=Path, default=ROOT)
    parser.add_argument("--scores", type=Path, required=True)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    export(args.source, args.out, args.ffmpeg, args.scores)
