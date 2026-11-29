"""Generate the v0.3 Blueprints feature posts (Instagram carousel + X).

Render (absolute path required): FONTCONFIG_FILE="$PWD/fonts.conf" rsvg-convert <name>.svg -o <name>.png
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
OUT = Path(__file__).resolve().parent
ORANGE, INK, BG, CREAM, MUTED = "#FF4A0E", "#201411", "#09090B", "#F1EFE7", "#B6BAC2"
SURFACE, BORDER = "#111113", "#36363C"

brand = (ROOT / "app/resources/brand/symbol.svg").read_text()
inner = re.search(r"<svg[^>]*>(.*)</svg>", brand, re.S).group(1)
inner = inner.replace("@brandInk", INK).replace("@brandOrange", ORANGE)

MONO = 'font-family="JetBrains Mono" font-weight="500" letter-spacing="0.18em"'
MONO_T = 'font-family="JetBrains Mono" font-weight="500" letter-spacing="0.08em"'
HEAD = 'font-family="Space Grotesk" font-weight="600" letter-spacing="-0.035em"'
BODY = 'font-family="DM Sans" font-weight="500"'


def symbol(cx, cy, size):
    s = size / 284
    return f'<g transform="translate({cx - 282*s:.2f},{cy - 282*s:.2f}) scale({s:.4f})">{inner}</g>'


def arrow(x, y, color):
    return (f'<path d="M{x} {y} H {x+60} M {x+44} {y-14} L {x+62} {y} L {x+44} {y+14}" '
            f'stroke="{color}" stroke-width="3" fill="none"/>')


def svg(w, h, bg, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}">'
            f'<rect width="{w}" height="{h}" fill="{bg}"/>{body}</svg>')


def header(n, dark, total=5):
    tag = "BLUEPRINTS · NEW IN v0.3"
    if dark:
        return (f'<circle cx="80" cy="91" r="8" fill="{ORANGE}"/>'
                f'<text x="104" y="100" {MONO} font-size="27" fill="{ORANGE}">{tag}</text>'
                f'<text x="1008" y="100" {MONO} font-size="27" fill="{MUTED}" text-anchor="end">0{n} / 0{total}</text>')
    return (f'<text x="72" y="100" {MONO} font-size="27" fill="{INK}">{tag}</text>'
            f'<text x="1008" y="100" {MONO} font-size="27" fill="{INK}" text-anchor="end">0{n} / 0{total}</text>')


def graph(x, y, s, dark):
    """A small Blueprint: Input + Adapter -> Model -> Output (the request-triage shape)."""
    if dark:
        fill, stroke, text, sub, wire = SURFACE, BORDER, MUTED, CREAM, MUTED
        hi_fill, hi_text, port = ORANGE, INK, ORANGE
    else:
        fill, stroke, text, sub, wire = ORANGE, INK, INK, INK, INK
        hi_fill, hi_text, port = INK, ORANGE, INK
    W, H = 230, 110
    nodes = [  # (x, y, kind, label, highlighted)
        (0, 0, "INPUT", "Request", False),
        (0, 200, "ADAPTER", "Support LoRA", False),
        (300, 90, "MODEL", "Summarize", True),
        (600, 90, "OUTPUT", "Triage record", False),
    ]
    wires = [((W, 55), (300, 125)), ((W, 255), (300, 165)), ((530, 145), (600, 145))]
    g = [f'<g transform="translate({x},{y}) scale({s})">']
    for (x1, y1), (x2, y2) in wires:
        mx = (x1 + x2) / 2
        g.append(f'<path d="M{x1} {y1} C {mx} {y1}, {mx} {y2}, {x2} {y2}" stroke="{wire}" stroke-width="3" fill="none"/>')
    for nx, ny, kind, label, hi in nodes:
        f, t, st = (hi_fill, hi_text, hi_fill) if hi else (fill, text, stroke)
        lt = hi_text if hi else sub
        g.append(f'<rect x="{nx}" y="{ny}" width="{W}" height="{H}" rx="14" fill="{f}" stroke="{st}" stroke-width="3"/>')
        g.append(f'<text x="{nx+22}" y="{ny+42}" {MONO_T} font-size="18" fill="{t}">{kind}</text>')
        g.append(f'<text x="{nx+22}" y="{ny+82}" {BODY} font-size="28" fill="{lt}">{label}</text>')
    for px, py in [(W, 55), (W, 255), (300, 125), (300, 165), (530, 145), (600, 145)]:
        g.append(f'<circle cx="{px}" cy="{py}" r="9" fill="{port}" stroke="{BG if dark else ORANGE}" stroke-width="3"/>')
    g.append("</g>")
    return "".join(g)


def trace(x, y, dark):
    fg, dim, ok = (CREAM, MUTED, ORANGE) if dark else (INK, INK, INK)
    rows = [("01", "INCOMING REQUEST", "0.0s"), ("02", "SUMMARIZE REQUEST", "1.8s"),
            ("03", "REVIEW STATUS", "0.0s"), ("04", "BUILD TRIAGE RECORD", "0.1s")]
    out = []
    for i, (n, name, t) in enumerate(rows):
        yy = y + i * 78
        out.append(f'<path d="M{x} {yy+26} H {x+936}" stroke="{dim}" stroke-opacity=".3" stroke-width="2"/>')
        out.append(f'<text x="{x}" y="{yy}" {MONO_T} font-size="26" fill="{dim}">{n}</text>')
        out.append(f'<text x="{x+70}" y="{yy}" {MONO_T} font-size="26" fill="{fg}">{name}</text>')
        out.append(f'<text x="{x+800}" y="{yy}" {MONO_T} font-size="26" fill="{dim}" text-anchor="end">{t}</text>')
        out.append(f'<circle cx="{x+924}" cy="{yy-9}" r="10" fill="{ok}"/>')
    return "".join(out)


def chips(x, y, labels, dark):
    fg = CREAM if dark else INK
    out, cx = [], x
    for lab in labels:
        w = 34 + len(lab) * 19
        out.append(f'<rect x="{cx}" y="{y}" width="{w}" height="60" rx="30" fill="none" stroke="{fg}" stroke-width="3"/>')
        out.append(f'<text x="{cx + w/2}" y="{y+39}" {MONO_T} font-size="24" fill="{fg}" text-anchor="middle">{lab}</text>')
        cx += w + 18
    return "".join(out)


def mode_switch(x, y):
    out = [f'<rect x="{x}" y="{y}" width="936" height="110" rx="55" fill="{SURFACE}" stroke="{BORDER}" stroke-width="3"/>']
    for i, lab in enumerate(["CHAT", "TOOL", "BLUEPRINT"]):
        cx = x + 8 + i * 307
        if lab == "BLUEPRINT":
            out.append(f'<rect x="{cx}" y="{y+8}" width="306" height="94" rx="47" fill="{ORANGE}"/>')
        out.append(f'<text x="{cx+153}" y="{y+65}" {MONO} font-size="28" fill="{INK if lab=="BLUEPRINT" else MUTED}" text-anchor="middle">{lab}</text>')
    return "".join(out)


def rule(dark):
    return f'<path d="M72 164 H1008" stroke="{MUTED if dark else INK}" stroke-opacity="{.28 if dark else .35}" stroke-width="2"/>'


posts = {}

posts["ig-01-meet"] = svg(1080, 1350, BG, f'''{header(1, True)}
<text x="66" y="420" {HEAD} font-size="180" fill="{CREAM}">Meet</text>
<text x="62" y="590" {HEAD} font-size="180" fill="{ORANGE}">Blueprints.</text>
<text x="74" y="700" {BODY} font-size="46" fill="{CREAM}">Build AI workflows that run</text>
<text x="74" y="756" {BODY} font-size="46" fill="{CREAM}">on your own machine.</text>
{graph(84, 870, 1.1, True)}
<text x="72" y="1272" {MONO} font-size="27" fill="{ORANGE}">SWIPE</text>
{arrow(200, 1263, ORANGE)}''')

posts["ig-02-build"] = svg(1080, 1350, ORANGE, f'''{header(2, False)}{rule(False)}
<text x="72" y="300" {MONO} font-size="30" fill="{INK}">01 — BUILD</text>
<text x="60" y="490" {HEAD} font-size="165" fill="{INK}">Snap steps</text>
<text x="60" y="660" {HEAD} font-size="165" fill="{INK}">together.</text>
<text x="72" y="780" {BODY} font-size="44" fill="{INK}">Typed nodes for models, reasoning,</text>
<text x="72" y="836" {BODY} font-size="44" fill="{INK}">datasets and adapters, wired on a canvas.</text>
{graph(84, 930, 1.1, False)}''')

posts["ig-03-models"] = svg(1080, 1350, BG, f'''{header(3, True)}{rule(True)}
<text x="72" y="300" {MONO} font-size="30" fill="{ORANGE}">02 — YOUR MODELS</text>
<text x="60" y="510" {HEAD} font-size="155" fill="{CREAM}">Your models,</text>
<text x="60" y="690" {HEAD} font-size="155" fill="{ORANGE}">wired in.</text>
<text x="72" y="810" {BODY} font-size="44" fill="{CREAM}">Drop in any downloaded checkpoint and</text>
<text x="72" y="866" {BODY} font-size="44" fill="{CREAM}">the LoRA adapters you trained yourself.</text>
{chips(72, 980, ["GGUF", "TRANSFORMERS", "LoRA"], True)}
{symbol(960, 1260, 300)}''')

posts["ig-04-trace"] = svg(1080, 1350, ORANGE, f'''{header(4, False)}{rule(False)}
<text x="72" y="300" {MONO} font-size="30" fill="{INK}">03 — RUN &amp; TRACE</text>
<text x="60" y="490" {HEAD} font-size="190" fill="{INK}">See every</text>
<text x="60" y="660" {HEAD} font-size="190" fill="{INK}">step.</text>
<text x="72" y="780" {BODY} font-size="44" fill="{INK}">Test one node or the whole run.</text>
<text x="72" y="836" {BODY} font-size="44" fill="{INK}">Every input and output is in the trace.</text>
{trace(72, 980, False)}''')

posts["ig-05-chat"] = svg(1080, 1350, BG, f'''{header(5, True)}{rule(True)}
<text x="72" y="300" {MONO} font-size="30" fill="{ORANGE}">04 — FROM CONVERSATION</text>
<text x="60" y="490" {HEAD} font-size="165" fill="{CREAM}">Run it from</text>
<text x="60" y="660" {HEAD} font-size="165" fill="{ORANGE}">chat.</text>
<text x="72" y="780" {BODY} font-size="44" fill="{CREAM}">Pick a saved Blueprint in Conversation</text>
<text x="72" y="836" {BODY} font-size="44" fill="{CREAM}">and watch it work.</text>
{mode_switch(72, 930)}
<text x="72" y="1272" {MONO} font-size="27" fill="{ORANGE}">COMING IN v0.3 · DATE TBA</text>''')

posts["x-meet-blueprints"] = svg(1600, 900, BG, f'''
<circle cx="88" cy="91" r="8" fill="{ORANGE}"/>
<text x="110" y="100" {MONO} font-size="26" fill="{ORANGE}">NEW IN MAGNITE SPACE v0.3</text>
<text x="1528" y="100" {MONO} font-size="26" fill="{MUTED}" text-anchor="end">COMING SOON</text>
<text x="66" y="340" {HEAD} font-size="130" fill="{CREAM}">Meet</text>
<text x="62" y="470" {HEAD} font-size="130" fill="{ORANGE}">Blueprints.</text>
<text x="76" y="590" {BODY} font-size="40" fill="{CREAM}">Local AI workflows, built from typed steps.</text>
{graph(860, 240, 0.8, True)}
<text x="76" y="826" {MONO} font-size="24" fill="{MUTED}">INTELLIGENCE ON YOUR TERMS.</text>''')

posts["x-build-run-trace"] = svg(1600, 900, ORANGE, f'''
<text x="72" y="100" {MONO} font-size="26" fill="{INK}">BLUEPRINTS · MAGNITE SPACE v0.3</text>
<text x="1528" y="100" {MONO} font-size="26" fill="{INK}" text-anchor="end">COMING SOON</text>
<path d="M72 145 H1528" stroke="{INK}" stroke-opacity=".35" stroke-width="2"/>
<text x="64" y="350" {HEAD} font-size="150" fill="{INK}">Build it.</text>
<text x="64" y="500" {HEAD} font-size="150" fill="{INK}">Run it.</text>
<text x="64" y="650" {HEAD} font-size="150" fill="{INK}">Trace it.</text>
<text x="76" y="790" {BODY} font-size="38" fill="{INK}">Wire local models into workflows. All on your machine.</text>
{graph(780, 300, 0.88, False)}''')

for name, data in posts.items():
    (OUT / f"{name}.svg").write_text(data)
print(" ".join(posts))
