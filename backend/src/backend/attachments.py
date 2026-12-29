"""Files attached to a conversation message: what may be attached, its text, and whether it fits the model.

The app sends a local path; this reads it once and returns the text that will be wrapped in an
``<attached_file>`` envelope (see :func:`envelope`) ahead of the user's message. Every refusal carries a
short code and a sentence the app shows as is.
"""
from __future__ import annotations

import importlib.util
import os
from dataclasses import dataclass
from pathlib import Path

from backend.inference.schemas import ChatMessage, ChatRole
from backend.rag.chunking import _extract_pdf, _strip_html, decode_text_bytes

TEXT_CAP = 2 * 1024 ** 2
PDF_CAP = 25 * 1024 ** 2
SNIFF_BYTES = 8192
# Beyond this many characters no local model's context could hold the file: estimate instead of tokenizing.
MAX_COUNT_CHARS = 1_000_000

HTML_EXTS = {"html", "htm", "xhtml"}
MD_EXTS = {"md", "markdown"}
TEXT_EXTS = {
    "txt", "text", "rst", "csv", "tsv", "json", "jsonl", "yaml", "yml", "toml", "ini", "cfg", "conf", "xml",
    "log", "env", "properties",
    "py", "js", "mjs", "cjs", "ts", "tsx", "jsx", "c", "h", "cpp", "hpp", "cc", "cxx", "m", "mm", "java",
    "kt", "kts", "go", "rs", "rb", "php", "swift", "cs", "scala", "lua", "r", "pl", "sh", "bash", "zsh",
    "fish", "ps1", "bat", "sql", "css", "scss", "less", "qss", "vue", "svelte", "cmake", "gradle", "proto",
    "graphql", "tex",
}
IMAGE_EXTS = {"png", "jpg", "jpeg", "gif", "webp", "bmp", "tif", "tiff", "heic", "heif", "svg", "ico"}
OFFICE_EXTS = {"doc", "docx", "xls", "xlsx", "ppt", "pptx", "odt", "ods", "odp", "rtf", "pages", "numbers", "key"}


class AttachmentError(ValueError):
    def __init__(self, code: str, message: str):
        super().__init__(message)
        self.code = code
        self.message = message


@dataclass
class Extracted:
    name: str
    path: str
    kind: str
    bytes: int
    text: str


def _size(n: int) -> str:
    mb = n / 1024 ** 2
    return f"{mb:.0f} MB" if mb >= 10 or mb == int(mb) else f"{mb:.1f} MB"


def _sniffs_as_text(path: Path) -> bool:
    try:
        with open(path, "rb") as handle:
            head = handle.read(SNIFF_BYTES)
    except OSError:
        return False
    if b"\x00" in head:
        return False
    try:
        head.decode("utf-8")
    except UnicodeDecodeError as exc:   # a multibyte character cut at the sniff boundary is still text
        return exc.start >= len(head) - 3
    return True


def classify(path: Path) -> str:
    """The kind of a regular file: ``pdf``, ``html``, ``md`` or ``text``; raises for anything else."""
    name = path.name
    ext = path.suffix.lower().lstrip(".") if path.suffix else ""
    if name.startswith(".") and path.suffix == "":
        ext = ""   # a dotfile such as .gitignore: decided by its content
    if ext == "pdf":
        return "pdf"
    if ext in HTML_EXTS:
        return "html"
    if ext in MD_EXTS:
        return "md"
    if ext in TEXT_EXTS:
        return "text"
    if ext in IMAGE_EXTS:
        raise AttachmentError("image", "Images aren't supported yet: the models here can only read text.")
    if ext in OFFICE_EXTS:
        raise AttachmentError("office", "Word, Excel and PowerPoint files aren't supported yet. "
                                        "Save it as PDF or plain text and attach that.")
    if not ext and _sniffs_as_text(path):
        return "text"
    raise AttachmentError("unsupported", f"{name} isn't a text, PDF or HTML file.")


def envelope(name: str, path: str, text: str) -> str:
    """How one attached file is shown to the model. The app builds the identical string."""
    def attr(value: str) -> str:
        return value.replace("&", "&amp;").replace('"', "&quot;").replace("<", "&lt;")
    return f'<attached_file name="{attr(name)}" path="{attr(path)}">\n{text}\n</attached_file>'


def extract(raw_path: str) -> Extracted:
    try:
        path = Path(raw_path).expanduser().resolve(strict=True)
    except (OSError, RuntimeError):
        raise AttachmentError("not_found", f"{os.path.basename(raw_path) or raw_path} wasn't found.") from None
    name = path.name
    if path.is_dir():
        raise AttachmentError("not_a_file", f"{name} is a folder, not a file.")
    if not path.is_file():
        raise AttachmentError("not_a_file", f"{name} isn't a regular file.")
    kind = classify(path)
    try:
        size = path.stat().st_size
    except OSError:
        raise AttachmentError("unreadable", f"{name} couldn't be read.") from None
    cap = PDF_CAP if kind == "pdf" else TEXT_CAP
    if size > cap:
        label = "PDFs" if kind == "pdf" else "text files"
        raise AttachmentError("too_large_bytes", f"{name} is {_size(size)}; the limit for {label} is {_size(cap)}.")

    if kind == "pdf":
        if importlib.util.find_spec("pypdf") is None:
            raise AttachmentError("pdf_unavailable", "PDF support isn't installed in this backend.")
        try:
            text = _extract_pdf(str(path))
        except ValueError as exc:
            if str(exc).startswith("No text extracted"):
                raise AttachmentError("empty", f"{name} has no readable text (it may be a scanned image).") from None
            raise AttachmentError("pdf_unreadable",
                                  f"{name} couldn't be read as a PDF (it may be encrypted or damaged).") from None
    else:
        try:
            data = path.read_bytes()
        except OSError:
            raise AttachmentError("unreadable", f"{name} couldn't be read.") from None
        try:
            text = decode_text_bytes(data)
        except ValueError:
            raise AttachmentError("binary", f"{name} looks like a binary file, not text.") from None
        if kind == "html":
            text = _strip_html(text)
    if not text.strip():
        raise AttachmentError("empty", f"{name} has no readable text.")
    return Extracted(name=name, path=str(path), kind=kind, bytes=size, text=text)


def measure(item: Extracted, engine, reserve: int) -> dict:
    """Tokens the enveloped file takes, and whether it fits beside the reply reserve. No engine: an estimate."""
    wrapped = envelope(item.name, item.path, item.text)
    if engine is None:
        return {"tokens": len(wrapped) // 3, "exact": False, "context_limit": None}
    limit = engine.context_size()
    if len(wrapped) > MAX_COUNT_CHARS:
        tokens = len(wrapped) // 3
    else:
        tokens = engine.count_messages([ChatMessage(role=ChatRole.user, content=wrapped)])
    if tokens > limit - reserve:
        raise AttachmentError("too_long_for_model",
                              f"{item.name} is about {tokens:,} tokens; the loaded model holds {limit:,} "
                              f"(with {reserve:,} kept for the reply).")
    return {"tokens": tokens, "exact": not engine.estimates_tokens, "context_limit": limit}
