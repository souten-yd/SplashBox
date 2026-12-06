#!/usr/bin/env python3
"""プレビューの PNG に、記録した文字（*.texts.tsv）を日本語フォントで重ねる。PC の確かめ用だけ。
機器は M5GFX の lgfxJapanGothic で描くので、字形は少し違う（大きさと置き場所を確かめるためのもの）。"""
import glob
import sys
from PIL import Image, ImageDraw, ImageFont

FONT = "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc"

def main(d):
    for png in sorted(glob.glob(f"{d}/*.png")):
        if png.endswith(".view.png"):
            continue
        tsv = png[:-4] + ".texts.tsv"
        try:
            lines = open(tsv, encoding="utf-8").read().splitlines()
        except FileNotFoundError:
            continue
        im = Image.open(png).convert("RGB")
        dr = ImageDraw.Draw(im)
        for ln in lines:
            x, y, px, c, a, cx0, cy0, cx1, cy1, s = ln.split("\t", 9)
            x, y, px, c, a = int(x), int(y), int(px), int(c), int(a)
            col = (((c >> 11) & 31) * 255 // 31, ((c >> 5) & 63) * 255 // 63, (c & 31) * 255 // 31)
            f = ImageFont.truetype(FONT, px, index=0)
            anchor = {0: "lm", 1: "mm", 2: "rm"}[a]
            layer = Image.new("RGBA", im.size, (0, 0, 0, 0))
            ImageDraw.Draw(layer).text((x, y), s, font=f, fill=col + (255,), anchor=anchor)
            mask = Image.new("L", im.size, 0)
            ImageDraw.Draw(mask).rectangle([int(cx0), int(cy0), int(cx1), int(cy1)], fill=255)
            alpha = layer.getchannel("A")
            from PIL import ImageChops
            layer.putalpha(ImageChops.multiply(alpha, mask))
            im.paste(layer, (0, 0), layer)
        out = png[:-4] + ".view.png"
        im.save(out)
        print(out)

if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "host/build")
