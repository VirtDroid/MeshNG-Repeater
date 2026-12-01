"""Replace the 'OS' wordmark in the logo with 'NG', keeping the original style.

The source art is two rounded geometric letters filled with a vertical blue
gradient on white.  'N' is drawn as three round-capped strokes; 'G' is a ring
opened on the right with a horizontal bar and a short vertical down-stroke
meeting it, which is what distinguishes it from an 'e'.
"""
from PIL import Image, ImageDraw

SRC = r"D:\!MyProjects\18 - Hermes\MeshOSRouterRE\meshos_repeater\data\logo.png"
W, H = 240, 160
SS = 4
BLUE_TOP = (0, 132, 255)
BLUE_BOT = (0, 74, 240)


def gradient(w, h):
    img = Image.new('RGBA', (w, h))
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / max(1, h - 1)
        c = tuple(int(a + (b - a) * t) for a, b in zip(BLUE_TOP, BLUE_BOT))
        d.line([(0, y), (w, y)], fill=c + (255,))
    return img


def main():
    mask = Image.new('L', (W * SS, H * SS), 0)
    d = ImageDraw.Draw(mask)
    sw = 40 * SS
    top, bot = int(56 * SS), int(160 * SS)
    mid = (top + bot) // 2

    # ---- N ----
    lx, rx = int(20 * SS), int(104 * SS)
    d.line([(lx, bot), (lx, top)], fill=255, width=sw)
    d.line([(lx + sw // 3, top), (rx - sw // 3, bot)], fill=255, width=sw)
    d.line([(rx, bot), (rx, top)], fill=255, width=sw)

    # ---- G ----
    p = 10 * SS                       # ring padding from the glyph box
    gx0, gy0 = 124 * SS - p, top - p
    gx1, gy1 = 234 * SS + p, bot + p
    d.ellipse([gx0 + sw // 2, gy0 + sw // 2, gx1 - sw // 2, gy1 - sw // 2],
              outline=255, width=sw)

    # open the ring on the right: erase the wedge above the bar
    cut = Image.new('L', (W * SS, H * SS), 0)
    ImageDraw.Draw(cut).rectangle(
        [(gx1 - sw - sw // 2, gy0), (gx1 + sw, mid - sw // 2)], fill=255)
    mask.paste(0, (0, 0), cut)

    # the bar of the G, running from the ring's centre line out to the right edge
    bar_x0 = (gx0 + gx1) // 2
    bar_x1 = gx1 - sw // 2
    d.line([(bar_x0, mid), (bar_x1, mid)], fill=255, width=sw)
    # short downstroke at the bar's outer end, the detail that reads as "G"
    d.line([(bar_x1, mid), (bar_x1, mid + sw)], fill=255, width=sw)

    mask = mask.resize((W, H), Image.LANCZOS)
    out = Image.new('RGBA', (W, H), (255, 255, 255, 0))
    out.paste(gradient(W, H), (0, 0), mask)
    out.save(SRC)
    print('logo written:', SRC)


if __name__ == '__main__':
    main()
