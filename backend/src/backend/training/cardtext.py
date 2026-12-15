"""Readable text from Hugging Face dataset cards.

A card's Markdown mixes prose with badges, emojis, link lists, tables, tables of contents and
template placeholders. The Model Hub shows a few sentences on a dataset's search card and a few
sections on its page; these helpers keep the prose and drop the rest.
"""
from __future__ import annotations

import json
import re

_EMOJI = re.compile("[\U0001F000-\U0001FAFF\U00002600-\U000027BF\U00002B00-\U00002BFF\U00002300-\U000023FF"
                    "\U0001F1E6-\U0001F1FF︎️‍⃣]")
_URL = re.compile(r"\(?(?:https?://|www\.)[^\s)\"”]*[^\s)\"”.,;:]\)?")
_TAG = re.compile(r"<[^>]*>")
_HEADING_WORDS = re.compile(r"\b(?:Dataset Card for|Dataset Summary|Dataset Description|Dataset Details|Table of Contents|"
                            r"What is it\?|TL;DR|Introduction|Overview)\s*:?", re.IGNORECASE)
_LINK_KEYS = ("Homepage", "Repository", "Paper", "Blog", "Project Page", "Website", "Code", "GitHub", "Demo",
              "Leaderboard", "Point of Contact", "arXiv", "Technical Report", "Documentation")
_LINK_LABELS = re.compile(r"\b(?:" + "|".join(re.escape(k) for k in _LINK_KEYS) + r")\s*:\s*"
                          r"(?:Coming Soon|TBD|TBA|N/?A|None|-)?(?=\s|$)")
_LABEL_RUN = re.compile(r"^(?:[^.·|]{1,25}\s[·|]\s)+\S+\s")   # "Paper · Code · Collection " before the text
_PLACEHOLDER = re.compile(r"\[?More Information Needed\]?|\[Needs More Information\]", re.IGNORECASE)
_VERB = re.compile(r"\b(?:is|are|was|were|be|been|has|have|had|can|will|may|should|does|do|contains?|consists?|includes?|"
                   r"provides?|covers?|offers?|comprises?|features?|spans?|holds?|uses?|written|wrote|made|built|"
                   r"taken|took|comes?|aims?|targets?|shows?|lists?|describes?|represents?|focuses|"
                   r"\w{3,}(?:ed|ing))\b", re.IGNORECASE)
# Card headings, by what the page shows them as. A heading counts when it starts with one of these.
TOPICS = (
    ("about", ("dataset summary", "summary", "dataset description", "description", "overview", "what is it", "about",
               "introduction", "dataset details", "tl;dr", "tldr", "abstract")),
    ("uses", ("supported tasks", "uses", "direct use", "intended use", "use cases", "usage", "how to use",
              "applications", "recommended use")),
    ("contents", ("dataset structure", "data fields", "data instances", "data splits", "dataset composition",
                  "composition", "structure", "data format", "format", "schema", "fields", "statistics",
                  "dataset statistics")),
    ("creation", ("dataset creation", "curation rationale", "source data", "data collection", "collection",
                  "annotations", "annotation process", "methodology", "construction", "data generation",
                  "generation", "pipeline", "processing", "data processing", "how it was made", "how was it built",
                  "filtering", "creation")),
    ("limitations", ("considerations", "bias", "limitations", "known limitations", "out-of-scope use", "risks",
                     "social impact", "discussion of biases", "personal and sensitive information", "caveats")),
    ("license", ("licensing information", "license", "licensing", "terms of use")),
)
_SKIP_HEADINGS = ("citation", "bibtex", "table of contents", "contributions", "dataset card authors",
                  "dataset card contact", "acknowledg", "changelog", "news", "updates", "contact")
ABOUT_LIMIT = 900
SECTION_LIMIT = 700
SUMMARY_LIMIT = 260


def strip_emoji(text: str) -> str:
    """The text without emojis, and without the doubled spaces they leave."""
    return re.sub(r"[ \t]{2,}", " ", _EMOJI.sub("", text or "")).strip()


def _clip(text: str, most: int) -> str:
    if len(text) <= most:
        return text
    cut = text[:most]
    end = max(cut.rfind(". "), cut.rfind("! "), cut.rfind("? "))
    if end > most // 2:
        return cut[:end + 1]
    return cut.rsplit(" ", 1)[0].rstrip(",;:") + "…"


def plain(markdown: str) -> str:
    """One line of Markdown as plain text: link text kept, images, badges, HTML, URLs and emojis dropped."""
    text = re.sub(r"\[!\[[^\]]*\]\([^)]*\)\]\([^)]*\)", "", markdown)   # badges: linked images
    text = re.sub(r"!\[[^\]]*\]\([^)]*\)", "", text)                      # images
    text = re.sub(r"\[([^\]]+)\]\([^)]*\)", r"\1", text)                   # links keep their text
    text = re.sub(r"\[([^\]]+)\]\[[^\]]*\]", r"\1", text)
    text = _TAG.sub(" ", text)
    text = _URL.sub("", text)
    text = re.sub(r'["“]\s*["”]', "", text)   # quotes around a removed address
    text = re.sub(r"`([^`]*)`", r"\1", text)
    text = re.sub(r"(\*\*|__)(.+?)\1", r"\2", text)
    text = re.sub(r"(?<![\w*])[*_](?!\s)(.+?)(?<!\s)[*_](?![\w*])", r"\1", text)
    text = _PLACEHOLDER.sub("", text)
    text = strip_emoji(text).replace("&nbsp;", " ").replace("&amp;", "&")
    text = re.sub(r"\s+([,.;:!?])", r"\1", " ".join(text.split()))
    text = re.sub(r":\.", ".", text)
    return re.sub(r"\(\s*\)", "", text).strip()


def _prose(text: str, words: int = 6) -> bool:
    """Whether a cleaned paragraph reads as sentences rather than a label, a list of numbers or code."""
    if len(text.split()) < words or not _VERB.search(text):
        return False
    letters = sum(c.isalpha() or c.isspace() for c in text)
    return letters >= 0.75 * len(text)


def _sentences(text: str) -> list[str]:
    parts = re.split(r"(?<=[.!?])\s+(?=[A-Z0-9\"“(])", text)
    merged: list[str] = []
    for part in parts:   # "e.g. X" and "et al. X" do not end a sentence
        if merged and re.search(r"\b(?:e\.g|i\.e|et al|vs|etc|approx|Fig|No)\.$", merged[-1]):
            merged[-1] += " " + part
        else:
            merged.append(part)
    return [s.strip() for s in merged if s.strip()]


def summary(description: str, title: str = "", repo: str = "") -> str:
    """A search card's description: the card's first real sentences, without the headings, link
    labels, emojis and title repeats that Hugging Face's flattened card text starts with. Empty
    when the card opens with no prose at all, which reads better than a run of labels."""
    text = plain(" ".join((description or "").split()))
    text = _HEADING_WORDS.sub(" ", text)
    text = _LINK_LABELS.sub(" ", text)
    text = " ".join(text.replace("#", " ").replace(">", " ").split())
    # The card's title usually opens the text and then starts its first sentence again: begin
    # at its last repeat before the first full stop.
    text = text.lstrip(" :-–—\"'“”")
    if text.startswith(repo) and repo:
        text = text[len(repo):].lstrip()
    names = {n for n in (title, title.split(" (")[0].split(":")[0], repo.rsplit("/", 1)[-1]) if len(n) >= 2}
    for name in sorted(names, key=len, reverse=True):
        lower, key = text.lower(), name.lower()
        if not lower.startswith(key):
            continue
        end = re.search(r"[.!?]\s", text)
        limit = min(160, end.start() if end else 160)
        repeats = [m.start() for m in re.finditer(r"(?<!\S)" + re.escape(key) + r"(?=\s)", lower[:limit]) if m.start() > 0]
        if repeats:
            again = repeats[-1]
            article = re.search(r"(?:\b(?:The|A|An)\s+)$", text[:again])
            text = text[article.start() if article else again:]
            break
        if re.match(re.escape(key) + r"\s+[A-Z]", text, re.IGNORECASE) and re.match(r"\s+[A-Z]", text[len(key):]):
            text = text[len(key):].lstrip()   # "UltraChat 200k This is…": a heading run into the text
            break
    text = _LABEL_RUN.sub("", text)
    text = text.lstrip(" :-–—\"'“”")
    chosen: list[str] = []
    for sentence in _sentences(text):
        sentence = _LABEL_RUN.sub("", sentence)
        if _prose(sentence):
            chosen.append(sentence)
            if sum(len(s) + 1 for s in chosen) >= SUMMARY_LIMIT * 0.6:
                break
        elif chosen:
            break
    return _clip(" ".join(chosen), SUMMARY_LIMIT)


def _topic(heading: str) -> str | None:
    words = re.sub(r"^[\d.\s]+", "", plain(heading).lower()).strip(" :")
    if any(words.startswith(skip) for skip in _SKIP_HEADINGS):
        return "skip"
    for topic, starts in TOPICS:
        if any(words == s or words.startswith(s + " ") or words.startswith(s + ":") or words.endswith(" " + s)
               for s in starts):
            return topic
    return None


def _blocks(lines: list[str]) -> list[list[str]]:
    blocks, current = [], []
    for line in lines:
        if line.strip():
            current.append(line)
        elif current:
            blocks.append(current)
            current = []
    if current:
        blocks.append(current)
    return blocks


_ITEM = re.compile(r"^\s*(?:[-*+]|\d+[.)])\s+")
_KEY_VALUE = re.compile(r"^\s*(?:[-*+]\s+)?\*\*([^*:]{1,40}):?\*\*:?\s*(.*)$")


def _block_text(block: list[str], links: list[dict]) -> str:
    """A paragraph or a short bulleted list as display text; empty when it is not worth reading."""
    first = block[0].lstrip()
    if first.startswith("|") or first.startswith("<table") or first.startswith("    "):
        return ""
    if all(_KEY_VALUE.match(line) for line in block):   # "- **Homepage:** https://…"
        for line in block:
            key, value = _KEY_VALUE.match(line).groups()
            url = re.search(r"https?://[^\s)>\]]+", value)
            if url and not any(link["url"] == url.group(0) for link in links):
                links.append({"label": plain(key), "url": url.group(0).rstrip(".,")})
        return ""
    if _ITEM.match(block[0]):
        items, current = [], ""
        for line in block:
            if _ITEM.match(line):
                if current:
                    items.append(current)
                current = _ITEM.sub("", line)
            else:
                current += " " + line.strip()
        items.append(current)
        if any("](#" in item for item in items):   # a table of contents
            return ""
        cleaned = [plain(item) for item in items]
        cleaned = [_clip(item, 220) for item in cleaned if len(item.split()) >= 3]
        if len(cleaned) < max(1, len(items) // 2):
            return ""
        shown = cleaned[:8]
        if len(cleaned) > 8:
            shown.append(f"and {len(cleaned) - 8} more")
        return "\n".join("• " + item for item in shown)
    text = plain(" ".join(line.strip().lstrip(">").strip() for line in block))
    return text if _prose(text) else ""


def sections(readme: str) -> dict:
    """The parts of a dataset card worth reading on its page: "about" paragraphs, a few known
    sections ("uses", "contents", "creation", "limitations", "license") and the card's links."""
    lines = (readme or "").replace("\r\n", "\n").split("\n")
    parts: list[tuple[str | None, list[str]]] = []   # (topic, lines) in card order
    stack: list[tuple[int, str | None]] = []
    fence = ""
    body: list[str] = []
    topic: str | None = "about"   # text before any heading introduces the dataset
    for line in lines:
        stripped = line.strip()
        if fence:
            if stripped.startswith(fence):
                fence = ""
            continue
        if stripped.startswith("```") or stripped.startswith("~~~"):
            fence = stripped[:3]
            continue
        heading = re.match(r"^(#{1,6})\s+(.*?)\s*#*$", stripped)
        if heading:
            parts.append((topic, body))
            body = []
            level = len(heading.group(1))
            while stack and stack[-1][0] >= level:
                stack.pop()
            own = _topic(heading.group(2))
            inherited = next((t for _, t in reversed(stack) if t), None)
            topic = own or inherited
            if level == 1 and own is None:
                topic = "about"   # the card's title: what follows introduces the dataset
            stack.append((level, own))
            continue
        body.append(line)
    parts.append((topic, body))

    links: list[dict] = []
    found: dict[str, list[str]] = {}
    for topic, part in parts:
        for block in _blocks(part):
            text = _block_text(block, links)
            if text and topic and topic != "skip":
                found.setdefault(topic, []).append(text)
    for topic, texts in found.items():   # a lead-in ("as follows:") whose table or code was dropped
        found[topic] = [t for i, t in enumerate(texts)
                        if not t.endswith(":") or (i + 1 < len(texts) and texts[i + 1].startswith("•"))]
    if not found.get("about"):   # no introduction: the first prose anywhere introduces it
        first = next((p for t, texts in found.items() if t != "license" for p in texts if not p.startswith("•")), "")
        if first:
            found["about"] = [first]

    def limited(texts: list[str], most: int) -> list[str]:
        kept, used = [], 0
        for text in texts:
            if used >= most or text in kept:
                continue
            text = _clip(text, most - used) if not text.startswith("•") else text
            kept.append(text)
            used += len(text)
            if len(kept) == 3:
                break
        return kept

    return {
        "about": limited(found.get("about", []), ABOUT_LIMIT),
        "sections": [{"topic": topic, "paragraphs": limited(found[topic], SECTION_LIMIT)}
                     for topic, _ in TOPICS[1:] if found.get(topic)],
        "links": [link for link in links if link["url"].startswith(("http://", "https://"))][:6],
    }


def readable_readme(readme: str) -> str:
    """The card's Markdown for the full-card tab: emojis, HTML and badge lines removed."""
    out = []
    fence = False
    for line in (readme or "").split("\n"):
        if line.strip().startswith(("```", "~~~")):
            fence = not fence
            out.append(line)
            continue
        if fence:
            out.append(line)
            continue
        original = line
        line = re.sub(r"\[!\[[^\]]*\]\([^)]*\)\]\([^)]*\)", "", line)
        line = re.sub(r"!\[[^\]]*\]\([^)]*\)", "", line)
        line = _TAG.sub("", line)
        line = _EMOJI.sub("", line)
        if line != original and not original[:1].isspace():   # what was removed leaves no indent
            line = line.lstrip()
        out.append(re.sub(r"(?<=\S)[ \t]{2,}(?=\S)", " ", line).rstrip())
    return re.sub(r"\n{3,}", "\n\n", "\n".join(out)).strip()


# ---- What a row holds --------------------------------------------------------------

_ROLES = {"human": "user", "user": "user", "prompter": "user", "gpt": "assistant", "assistant": "assistant",
          "bot": "assistant", "model": "assistant", "chatgpt": "assistant", "system": "system", "tool": "tool"}


def _turns(value) -> list[dict] | None:
    """A chat column's turns, or None when the value is not a list of role/content messages."""
    if not isinstance(value, list) or not value or not all(isinstance(m, dict) for m in value):
        return None
    turns = []
    for message in value:
        role = str(message.get("role", message.get("from", ""))).lower()
        content = message.get("content", message.get("value", message.get("text")))
        if not role or not isinstance(content, str):
            return None
        turns.append({"role": _ROLES.get(role, role), "content": _clip(" ".join(content.split()), 500)})
    return turns


def example_rows(rows: list[dict], columns: list[str], limit: int = 5) -> list[list[dict]]:
    """The first rows as the page shows them: each column's value as text, or a chat's turns."""
    examples = []
    for row in rows[:limit]:
        fields = []
        for name in columns:
            value = row.get(name) if isinstance(row, dict) else None
            turns = _turns(value)
            if turns is not None:
                fields.append({"name": name, "kind": "chat", "turns": turns[:6], "more": max(0, len(turns) - 6)})
            elif isinstance(value, str):
                fields.append({"name": name, "kind": "text", "text": _clip(value.strip(), 700)})
            elif value is None:
                fields.append({"name": name, "kind": "empty", "text": ""})
            else:
                fields.append({"name": name, "kind": "value",
                               "text": _clip(json.dumps(value, ensure_ascii=False, default=str), 240)})
        examples.append(fields)
    return examples
