"""Generate the v0.3 coming-soon carousel (Instagram) and extra X posts.

Render (absolute path required): FONTCONFIG_FILE="$PWD/fonts.conf" rsvg-convert <name>.svg -o <name>.png
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent
ORANGE, INK, BG, CREAM, MUTED = "#FF4A0E", "#201411", "#09090B", "#F1EFE7", "#B6BAC2"

brand = (ROOT / "app/resources/brand/symbol.svg").read_text()
inner = re.search(r"<svg[^>]*>(.*)</svg>", brand, re.S).group(1)
inner = inner.replace("@brandInk", INK).replace("@brandOrange", ORANGE)

MONO = 'font-family="JetBrains Mono" font-weight="500" letter-spacing="0.18em"'
HEAD = 'font-family="Space Grotesk" font-weight="600" letter-spacing="-0.035em"'
BODY = 'font-family="DM Sans" font-weight="500"'


def symbol(cx, cy, size, ring=False):
    s = size / 284
    g = f'<g transform="translate({cx - 282*s:.2f},{cy - 282*s:.2f}) scale({s:.4f})">{inner}</g>'
    if ring:
        g = f'<circle cx="{cx}" cy="{cy}" r="{size*0.5*1.13:.1f}" fill="{INK}"/>' + g
    return g


def arrow(x, y, color):
    return (f'<path d="M{x} {y} H {x+60} M {x+44} {y-14} L {x+62} {y} L {x+44} {y+14}" '
            f'stroke="{color}" stroke-width="3" fill="none"/>')


def svg(w, h, bg, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f'<rect width="{w}" height="{h}" fill="{bg}"/>{body}</svg>')


def ig_header(n, dark):
    if dark:
        return (f'<circle cx="80" cy="91" r="8" fill="{ORANGE}"/>'
                f'<text x="104" y="100" {MONO} font-size="27" fill="{ORANGE}">MAGNITE SPACE · v0.3</text>'
                f'<text x="1008" y="100" {MONO} font-size="27" fill="{MUTED}" text-anchor="end">0{n} / 05</text>')
    return (f'<text x="72" y="100" {MONO} font-size="27" fill="{INK}">MAGNITE SPACE · v0.3</text>'
            f'<text x="1008" y="100" {MONO} font-size="27" fill="{INK}" text-anchor="end">0{n} / 05</text>')


posts = {}

# 01 — dark cover, mirrors the v0.2 teaser's first slide
posts["ig-01-cover"] = svg(1080, 1350, BG, f'''{ig_header(1, True)}
<text x="66" y="590" {HEAD} font-size="250" fill="{CREAM}">Coming</text>
<text x="66" y="780" {HEAD} font-size="250" fill="{ORANGE}">soon.</text>
<text x="74" y="880" {BODY} font-size="46" fill="{CREAM}">The next Magnite Space</text>
<text x="74" y="936" {BODY} font-size="46" fill="{CREAM}">preview is almost here.</text>
<text x="72" y="1272" {MONO} font-size="27" fill="{ORANGE}">SWIPE</text>
{arrow(200, 1263, ORANGE)}
{symbol(900, 1200, 560)}''')

# 02 — fixes
posts["ig-02-fixes"] = svg(1080, 1350, ORANGE, f'''{ig_header(2, False)}
<path d="M72 164 H1008" stroke="{INK}" stroke-opacity=".35" stroke-width="2"/>
<text x="72" y="300" {MONO} font-size="30" fill="{INK}">01 — FIXES</text>
<text x="60" y="610" {HEAD} font-size="270" fill="{INK}">Bug</text>
<text x="60" y="850" {HEAD} font-size="270" fill="{INK}">fixes.</text>
<text x="72" y="1000" {BODY} font-size="46" fill="{INK}">Fewer rough edges.</text>
<text x="72" y="1058" {BODY} font-size="46" fill="{INK}">Steadier everything.</text>''')

# 03 — features (dark, to break the run of orange)
posts["ig-03-features"] = svg(1080, 1350, BG, f'''{ig_header(3, True)}
<path d="M72 164 H1008" stroke="{MUTED}" stroke-opacity=".28" stroke-width="2"/>
<text x="72" y="300" {MONO} font-size="30" fill="{ORANGE}">02 — FEATURES</text>
<text x="60" y="610" {HEAD} font-size="230" fill="{CREAM}">New</text>
<text x="60" y="820" {HEAD} font-size="230" fill="{ORANGE}">features.</text>
<text x="72" y="980" {BODY} font-size="46" fill="{CREAM}">More you can do,</text>
<text x="72" y="1038" {BODY} font-size="46" fill="{CREAM}">all on your own machine.</text>''')

# 04 — secrets
posts["ig-04-reveal"] = svg(1080, 1350, ORANGE, f'''{ig_header(4, False)}
<path d="M72 164 H1008" stroke="{INK}" stroke-opacity=".35" stroke-width="2"/>
<text x="72" y="300" {MONO} font-size="30" fill="{INK}">03 — ???</text>
<text x="60" y="610" {HEAD} font-size="250" fill="{INK}">More to</text>
<text x="60" y="830" {HEAD} font-size="250" fill="{INK}">reveal.</text>
<text x="72" y="980" {BODY} font-size="46" fill="{INK}">Some things we're keeping</text>
<text x="72" y="1038" {BODY} font-size="46" fill="{INK}">quiet. For now.</text>''')

# 05 — sign-off with the ringed symbol
posts["ig-05-date"] = svg(1080, 1350, ORANGE, f'''{ig_header(5, False)}
<text x="60" y="390" {HEAD} font-size="260" fill="{INK}">v0.3</text>
<text x="72" y="480" {MONO} font-size="30" fill="{INK}">DATE TO BE ANNOUNCED</text>
{symbol(540, 870, 440, ring=True)}
<text x="540" y="1272" {MONO} font-size="27" fill="{INK}" text-anchor="middle">FOLLOW FOR THE DATE</text>''')

# X — orange: what's in it
posts["x-fixes-features"] = svg(1600, 900, ORANGE, f'''
<text x="72" y="100" {MONO} font-size="26" fill="{INK}">MAGNITE SPACE · v0.3</text>
<text x="1528" y="100" {MONO} font-size="26" fill="{INK}" text-anchor="end">COMING SOON</text>
<path d="M72 145 H1528" stroke="{INK}" stroke-opacity=".35" stroke-width="2"/>
<text x="64" y="400" {HEAD} font-size="170" fill="{INK}">Fixes.</text>
<text x="64" y="560" {HEAD} font-size="170" fill="{INK}">Features.</text>
<text x="76" y="680" {BODY} font-size="46" fill="{INK}">And a few things we're not telling you yet.</text>
<text x="76" y="820" {MONO} font-size="24" fill="{INK}">INTELLIGENCE ON YOUR TERMS.</text>
{symbol(1330, 600, 380, ring=True)}''')

# X — dark: date loading
posts["x-date-loading"] = svg(1600, 900, BG, f'''
<circle cx="88" cy="91" r="8" fill="{ORANGE}"/>
<text x="110" y="100" {MONO} font-size="26" fill="{ORANGE}">MAGNITE SPACE · v0.3</text>
<text x="1528" y="100" {MONO} font-size="26" fill="{MUTED}" text-anchor="end">DATE TBA</text>
<text x="66" y="430" {HEAD} font-size="210" fill="{CREAM}">Release date</text>
<text x="66" y="620" {HEAD} font-size="210" fill="{ORANGE}">loading…</text>
<text x="80" y="730" {BODY} font-size="42" fill="{CREAM}">Bug fixes, new features and more, coming soon.</text>
{symbol(1460, 820, 420)}''')

for name, data in posts.items():
    (OUT / f"{name}.svg").write_text(data)
print(" ".join(posts))
