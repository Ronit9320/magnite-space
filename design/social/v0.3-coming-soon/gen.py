"""Generate the v0.3 coming-soon social artwork."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent
ORANGE, INK, BG, CREAM, MUTED = "#FF4A0E", "#201411", "#09090B", "#F1EFE7", "#B6BAC2"

brand = (ROOT / "app/resources/brand/symbol.svg").read_text()
inner = re.search(r"<svg[^>]*>(.*)</svg>", brand, re.S).group(1)
inner = inner.replace("@brandInk", INK).replace("@brandOrange", ORANGE)

mono = 'font-family="JetBrains Mono" font-weight="500" letter-spacing="0.15em"'
head = 'font-family="Space Grotesk" font-weight="600" letter-spacing="-0.04em"'
body = 'font-family="DM Sans" font-weight="500"'

def symbol(cx, cy, size):
    scale = size / 284
    return (f'<g transform="translate({cx - 282*scale:.2f},{cy - 282*scale:.2f}) '
            f'scale({scale:.4f})">{inner}</g>')

instagram = f'''<svg xmlns="http://www.w3.org/2000/svg" width="1080" height="1350" viewBox="0 0 1080 1350">
<rect width="1080" height="1350" fill="{ORANGE}"/>
<text x="68" y="92" {mono} font-size="24" fill="{INK}">MAGNITE SPACE</text>
<text x="1012" y="92" {mono} font-size="24" fill="{INK}" text-anchor="end">NEXT UP</text>
<path d="M72 164 H1008" stroke="{INK}" stroke-opacity=".35" stroke-width="2"/>
<text x="66" y="420" {head} font-size="300" fill="{INK}">v0.3</text>
<text x="72" y="520" {mono} font-size="28" fill="{INK}">IS ON THE WAY</text>
<text x="72" y="690" {head} font-size="68" fill="{INK}">A better Magnite</text>
<text x="72" y="770" {head} font-size="68" fill="{INK}">Space is coming.</text>
<rect x="72" y="850" width="16" height="16" fill="{INK}"/>
<text x="112" y="869" {body} font-size="34" fill="{INK}">Bug fixes</text>
<rect x="72" y="914" width="16" height="16" fill="{INK}"/>
<text x="112" y="933" {body} font-size="34" fill="{INK}">New features</text>
<rect x="72" y="978" width="16" height="16" fill="{INK}"/>
<text x="112" y="997" {body} font-size="34" fill="{INK}">More details soon</text>
<circle cx="862" cy="1192" r="177" fill="{INK}"/>
{symbol(862, 1192, 340)}
<text x="72" y="1280" {mono} font-size="22" fill="{INK}">INTELLIGENCE ON YOUR TERMS.</text>
</svg>'''

x = f'''<svg xmlns="http://www.w3.org/2000/svg" width="1600" height="900" viewBox="0 0 1600 900">
<rect width="1600" height="900" fill="{BG}"/>
<circle cx="88" cy="88" r="8" fill="{ORANGE}"/>
<text x="112" y="98" {mono} font-size="24" fill="{ORANGE}">MAGNITE SPACE</text>
<text x="1528" y="98" {mono} font-size="24" fill="{MUTED}" text-anchor="end">THE NEXT PREVIEW</text>
<path d="M72 145 H1528" stroke="{MUTED}" stroke-opacity=".28" stroke-width="2"/>
<text x="72" y="442" {head} font-size="250" fill="{CREAM}">v0.3</text>
<text x="78" y="538" {mono} font-size="34" fill="{ORANGE}">IS ON THE WAY</text>
<text x="80" y="652" {body} font-size="42" fill="{CREAM}">Bug fixes. New features. More soon.</text>
<text x="80" y="802" {mono} font-size="24" fill="{MUTED}">INTELLIGENCE ON YOUR TERMS.</text>
{symbol(1310, 600, 560)}
<circle cx="1310" cy="600" r="304" fill="none" stroke="{ORANGE}" stroke-opacity=".35" stroke-width="2"/>
</svg>'''

for name, data in (("instagram-1080x1350", instagram), ("x-1600x900", x)):
    (OUT / f"{name}.svg").write_text(data)
