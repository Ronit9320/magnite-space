"""Composer attachments: extraction rules and POST /attachments/extract (offline, fake engine)."""
import importlib.util
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import test_regressions as fixtures
from backend import attachments
from backend.attachments import AttachmentError, envelope, extract
from backend.routes import attachments as attachments_route

needs_pypdf = unittest.skipUnless(importlib.util.find_spec("pypdf"), "pypdf is not installed (ml extra)")


def text_pdf(phrase: str) -> bytes:
    """A one-page PDF whose page draws `phrase` in Helvetica (offsets computed, so pypdf reads it)."""
    stream = f"BT /F1 12 Tf 72 720 Td ({phrase}) Tj ET".encode()
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] /Contents 4 0 R "
        b"/Resources << /Font << /F1 5 0 R >> >> >>",
        b"<< /Length %d >>\nstream\n" % len(stream) + stream + b"\nendstream",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    ]
    out = bytearray(b"%PDF-1.4\n")
    offsets = []
    for number, body in enumerate(objects, 1):
        offsets.append(len(out))
        out += b"%d 0 obj\n" % number + body + b"\nendobj\n"
    xref = len(out)
    out += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for offset in offsets:
        out += b"%010d 00000 n \n" % offset
    out += b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, xref)
    return bytes(out)


class ExtractTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)

    def tearDown(self):
        self.temp.cleanup()

    def write(self, name, data):
        path = self.root / name
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path

    def refused(self, path):
        with self.assertRaises(AttachmentError) as caught:
            extract(str(path))
        return caught.exception

    def test_text_and_code_extract(self):
        for name, body in (("notes.txt", "plain notes\n"), ("main.py", "print('hi')\n"), ("Makefile", "all:\n\techo ok\n")):
            item = extract(str(self.write(name, body)))
            self.assertEqual(item.kind, "text", name)
            self.assertEqual(item.text, body, name)
            self.assertEqual(item.name, name)

    def test_markdown_kept_raw(self):
        item = extract(str(self.write("readme.md", "# Title\n**bold**")))
        self.assertEqual(item.kind, "md")
        self.assertEqual(item.text, "# Title\n**bold**")

    def test_html_stripped(self):
        item = extract(str(self.write("page.html", "<p>Hello <b>there</b></p><script>x()</script>")))
        self.assertEqual(item.kind, "html")
        self.assertIn("Hello there", " ".join(item.text.split()))
        self.assertNotIn("<p>", item.text)
        self.assertNotIn("x()", item.text)

    @needs_pypdf
    def test_pdf_extracts(self):
        item = extract(str(self.write("paper.pdf", text_pdf("Hello attachment"))))
        self.assertEqual(item.kind, "pdf")
        self.assertIn("Hello attachment", item.text)

    @needs_pypdf
    def test_pdf_without_text(self):
        from pypdf import PdfWriter
        writer = PdfWriter()
        writer.add_blank_page(72, 72)
        path = self.root / "scan.pdf"
        with open(path, "wb") as handle:
            writer.write(handle)
        error = self.refused(path)
        self.assertEqual(error.code, "empty")
        self.assertIn("no readable text", error.message)

    @needs_pypdf
    def test_pdf_unreadable(self):
        error = self.refused(self.write("broken.pdf", b"%PDF-1.7\ntruncated"))
        self.assertEqual(error.code, "pdf_unreadable")
        self.assertIn("broken.pdf", error.message)

    def test_pdf_unavailable(self):
        real = attachments.importlib.util.find_spec
        with patch.object(attachments.importlib.util, "find_spec",
                          side_effect=lambda name, *a: None if name == "pypdf" else real(name, *a)):
            error = self.refused(self.write("paper.pdf", text_pdf("x")))
        self.assertEqual(error.code, "pdf_unavailable")
        self.assertEqual(error.message, "PDF support isn't installed in this backend.")

    def test_image_refused(self):
        error = self.refused(self.write("cat.png", b"\x89PNG\r\n\x1a\n"))
        self.assertEqual(error.code, "image")
        self.assertEqual(error.message, "Images aren't supported yet: the models here can only read text.")

    def test_office_refused(self):
        error = self.refused(self.write("report.docx", b"PK\x03\x04"))
        self.assertEqual(error.code, "office")
        self.assertIn("Save it as PDF or plain text", error.message)

    def test_unknown_binary_refused(self):
        error = self.refused(self.write("blob.bin", b"\x00\x01\x02"))
        self.assertEqual(error.code, "unsupported")
        self.assertEqual(error.message, "blob.bin isn't a text, PDF or HTML file.")

    def test_binary_with_text_extension(self):
        error = self.refused(self.write("photo.txt", b"\x89PNG\r\n\x1a\n\x00\x00"))
        self.assertEqual(error.code, "binary")
        self.assertIn("photo.txt", error.message)

    def test_extensionless_binary_refused(self):
        self.assertEqual(self.refused(self.write("blob", b"\x00\x00\x01")).code, "unsupported")

    def test_missing_and_directory(self):
        self.assertEqual(self.refused(self.root / "nope.txt").code, "not_found")
        (self.root / "folder").mkdir()
        self.assertEqual(self.refused(self.root / "folder").code, "not_a_file")

    def test_size_caps(self):
        error = self.refused(self.write("big.txt", b"a" * (2 * 1024 ** 2 + 1)))
        self.assertEqual(error.code, "too_large_bytes")
        self.assertIn("2 MB", error.message)
        self.assertEqual(attachments.PDF_CAP, 25 * 1024 ** 2)
        self.assertEqual(attachments.TEXT_CAP, 2 * 1024 ** 2)

    def test_empty_text_file(self):
        self.assertEqual(self.refused(self.write("empty.txt", b"")).code, "empty")
        self.assertEqual(self.refused(self.write("blank.md", b"  \n\n ")).code, "empty")

    def test_envelope_escapes(self):
        self.assertEqual(
            envelope('a"<&b.md', '/x/a"<&b.md', "hi"),
            '<attached_file name="a&quot;&lt;&amp;b.md" path="/x/a&quot;&lt;&amp;b.md">\nhi\n</attached_file>')


class RouteTests(unittest.IsolatedAsyncioTestCase):
    asyncSetUp_base = fixtures.ApiTests.asyncSetUp
    asyncTearDown_base = fixtures.ApiTests.asyncTearDown

    async def asyncSetUp(self):
        await self.asyncSetUp_base()
        self.route_patch = patch.object(attachments_route, "get_supervisor", return_value=self.sup)
        self.route_patch.start()

    async def asyncTearDown(self):
        self.route_patch.stop()
        await self.asyncTearDown_base()

    def write(self, name, data):
        path = self.root / name
        path.write_bytes(data if isinstance(data, bytes) else data.encode())
        return path

    async def post(self, path, **body):
        return await self.client.post("/attachments/extract", json={"path": str(path), **body})

    async def test_route_ok(self):
        path = self.write("notes.txt", "n" * 100)
        response = await self.post(path)
        self.assertEqual(response.status_code, 200, response.text)
        body = response.json()
        resolved = str(path.resolve())
        self.assertEqual(body["path"], resolved)
        self.assertEqual(body["name"], "notes.txt")
        self.assertEqual(body["kind"], "text")
        self.assertEqual(body["bytes"], 100)
        self.assertEqual(body["chars"], 100)
        self.assertEqual(body["text"], "n" * 100)
        self.assertEqual(body["tokens"], len(envelope("notes.txt", resolved, "n" * 100)) + 8)
        self.assertIs(body["exact"], True)
        self.assertEqual(body["context_limit"], 2048)

    async def test_route_too_long_for_model(self):
        response = await self.post(self.write("long.txt", "n" * 2000), max_tokens=256)
        self.assertEqual(response.status_code, 422, response.text)
        detail = response.json()["detail"]
        self.assertEqual(detail["code"], "too_long_for_model")
        self.assertIn("tokens", detail["message"])
        self.assertIn("2,048", detail["message"])
        self.assertIn("256", detail["message"])

    async def test_route_reserve_changes_fit(self):
        path = self.write("mid.txt", "n" * 1500)
        self.assertEqual((await self.post(path, max_tokens=256)).status_code, 200)
        self.assertEqual((await self.post(path, max_tokens=1024)).status_code, 422)

    async def test_route_no_model_estimates(self):
        self.sup._engine = None
        path = self.write("notes.txt", "n" * 300)
        response = await self.post(path)
        self.assertEqual(response.status_code, 200, response.text)
        body = response.json()
        self.assertIs(body["exact"], False)
        self.assertIsNone(body["context_limit"])
        self.assertEqual(body["tokens"], len(envelope("notes.txt", str(path.resolve()), "n" * 300)) // 3)

    async def test_missing_pdf_offers_knowledge(self):
        with patch.object(importlib.util, "find_spec", return_value=None):
            response = await self.post(self.write("notes.pdf", b"%PDF"))
        self.assertEqual(response.json()["detail"]["code"], "pdf_unavailable")
        self.assertEqual(response.headers["X-Magnite-Runtime"], "rag")

    async def test_route_unsupported_422_shape(self):
        response = await self.post(self.write("cat.png", b"\x89PNG"))
        self.assertEqual(response.status_code, 422)
        self.assertNotIn("X-Magnite-Runtime", response.headers)
        self.assertEqual(response.json()["detail"],
                         {"code": "image", "message": "Images aren't supported yet: the models here can only read text."})

    async def test_route_rejects_bad_body(self):
        path = self.write("notes.txt", "hi")
        self.assertEqual((await self.post(path, max_tokens=0)).status_code, 422)
        self.assertEqual((await self.client.post("/attachments/extract", json={"path": ""})).status_code, 422)


if __name__ == "__main__":
    unittest.main()
