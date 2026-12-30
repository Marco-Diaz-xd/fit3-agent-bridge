#!/usr/bin/env python3
"""Generate original procedural LVGL INDEXED_4BIT sprites and 64x64 hub icon.

By default this script draws a 100% original geometric radar/node emblem in code
(zero third-party artwork). Optionally supply --src <local.png> to
generate sprites from their own local square/circular image without committing it.
"""
import argparse
import os
import numpy as np
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
OUT_ICON = os.path.join(HERE, "agent_icon.png")
OUT_HDR = os.path.join(HERE, "agent_sprites.h")


def draw_procedural_emblem(size: int = 256) -> Image.Image:
    """Original geometric radar-node emblem with transparent outer background."""
    ss = 2
    s = size * ss
    im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    c = s // 2

    # Crisp outer ring and deep navy body
    r_outer = int(s * 0.46)
    d.ellipse([c - r_outer, c - r_outer, c + r_outer, c + r_outer], fill=(14, 28, 58, 255), outline=(232, 240, 255, 255), width=max(2, s // 28))

    # Secondary blue ring
    r_mid = int(s * 0.35)
    d.ellipse([c - r_mid, c - r_mid, c + r_mid, c + r_mid], fill=(22, 54, 128, 255), outline=(42, 114, 232, 255), width=max(2, s // 24))

    # Segmented cyan radar arcs
    r_arc = int(s * 0.25)
    w_arc = max(3, s // 20)
    for start, end in ((20, 110), (140, 230), (260, 340)):
        d.arc([c - r_arc, c - r_arc, c + r_arc, c + r_arc], start=start, end=end, fill=(96, 212, 255, 255), width=w_arc)

    # Central glowing diamond node
    rn = int(s * 0.13)
    d.polygon([(c, c - rn), (c + rn, c), (c, c + rn), (c - rn, c)], fill=(232, 246, 255, 255))
    ri = int(s * 0.06)
    d.polygon([(c, c - ri), (c + ri, c), (c, c + ri), (c - ri, c)], fill=(96, 212, 255, 255))

    return im.resize((size, size), Image.LANCZOS)


def encode_indexed4(rgb: np.ndarray, alpha: np.ndarray) -> bytes:
    """Deterministic LVGL LV_IMG_CF_INDEXED_4BIT (16 BGRA entries + 4bpp nibbles)."""
    h, w, _ = rgb.shape
    opaque = alpha > 0
    if np.any(opaque):
        pts = rgb[opaque].astype(np.uint8)
        strip = Image.fromarray(pts.reshape(1, len(pts), 3), mode="RGB")
        q = strip.quantize(colors=15, method=Image.Quantize.MEDIANCUT)
        raw_pal = q.getpalette()[: 15 * 3]
        pal_rgb = [(raw_pal[i], raw_pal[i + 1], raw_pal[i + 2]) for i in range(0, len(raw_pal), 3)]
    else:
        pal_rgb = [(0, 0, 0)]
    while len(pal_rgb) < 15:
        pal_rgb.append((0, 0, 0))

    pal_bgra = bytearray([0, 0, 0, 0])  # index 0 = transparent
    for r, g, b in pal_rgb:
        pal_bgra.extend([b & 0xFF, g & 0xFF, r & 0xFF, 255])

    pal_arr = np.array(pal_rgb, dtype=np.int32)
    stride = (w + 1) // 2
    pixels = bytearray(h * stride)
    for y in range(h):
        for x in range(w):
            if alpha[y, x] < 96:
                idx = 0
            else:
                diff = pal_arr - rgb[y, x].astype(np.int32)
                dist = (diff * diff).sum(axis=1)
                idx = int(np.argmin(dist)) + 1
            byte_i = y * stride + (x // 2)
            if x % 2 == 0:
                pixels[byte_i] |= (idx & 0x0F) << 4
            else:
                pixels[byte_i] |= idx & 0x0F
    return bytes(pal_bgra) + bytes(pixels)


def quantize_i4(rgba: Image.Image, size: int) -> bytes:
    resized = rgba.resize((size, size), Image.LANCZOS)
    arr = np.asarray(resized).astype(int)
    body = encode_indexed4(arr[..., :3], arr[..., 3])
    assert len(body) == 64 + size * ((size + 1) // 2)
    assert b"FA1" not in body, f"unexpected FA1 bytes inside {size}x{size} sprite"
    return body


def fmt_c_array(name: str, data: bytes) -> str:
    lines = [f"static const u8 {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def load_custom_circle(src_path: str) -> Image.Image:
    im = Image.open(src_path).convert("RGBA")
    w, h = im.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    sq = im.crop((left, top, left + side, top + side))
    mask = Image.new("L", (side * 4, side * 4), 0)
    ImageDraw.Draw(mask).ellipse([0, 0, side * 4 - 1, side * 4 - 1], fill=255)
    mask = mask.resize((side, side), Image.LANCZOS)
    a = np.minimum(np.asarray(sq)[..., 3], np.asarray(mask))
    out = sq.copy()
    out.putalpha(Image.fromarray(a, mode="L"))
    return out


def main():
    ap = argparse.ArgumentParser(description="Generate procedural or custom Fit3 Agent assets.")
    ap.add_argument("--src", help="Optional local PNG path to crop into circular sprites.")
    args = ap.parse_args()

    if args.src:
        emblem = load_custom_circle(args.src)
        origin = "custom local --src image"
    else:
        emblem = draw_procedural_emblem(256)
        origin = "original procedural geometric emblem (Apache-2.0)"

    icon64 = emblem.resize((64, 64), Image.LANCZOS)
    icon64.save(OUT_ICON)

    body40 = quantize_i4(emblem, 40)
    body72 = quantize_i4(emblem, 72)

    hdr = "\n".join([
        f"/* Auto-generated by make_assets.py from {origin}.",
        " * Format: LV_IMG_CF_INDEXED_4BIT (cf=9), 16-entry BGRA palette + 4bpp nibbles. */",
        "#ifndef AGENT_SPRITES_H",
        "#define AGENT_SPRITES_H",
        "",
        fmt_c_array("fa_spr_head_data", body40),
        f"static const Icon fa_spr_head = {{ ICON_HDR_I4(40, 40), {len(body40)}u, fa_spr_head_data, 0 }};",
        "",
        fmt_c_array("fa_spr_hero_data", body72),
        f"static const Icon fa_spr_hero = {{ ICON_HDR_I4(72, 72), {len(body72)}u, fa_spr_hero_data, 0 }};",
        "",
        "#endif",
        "",
    ])
    with open(OUT_HDR, "w", encoding="utf-8") as f:
        f.write(hdr)

    print(f"origin: {origin}")
    print(f"icon:   {OUT_ICON} ({os.path.getsize(OUT_ICON)}B)")
    print(f"hdr:    {OUT_HDR} (40x40={len(body40)}B, 72x72={len(body72)}B)")


if __name__ == "__main__":
    main()
