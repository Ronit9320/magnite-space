"""Request body limits enforced before parsing."""
import time
import unittest
from unittest.mock import MagicMock, patch

import test_regressions as fixtures

import httpx

from backend.request_limits import BodyLimitMiddleware
from backend.routes import training as training_routes



class Finding8RequestLimits(unittest.IsolatedAsyncioTestCase):
    asyncSetUp = fixtures.ApiTests.asyncSetUp
    asyncTearDown = fixtures.ApiTests.asyncTearDown

    @staticmethod
    def echo_app(seen):
        async def app(scope, receive, send):
            body = b""
            while True:
                message = await receive()
                body += message.get("body", b"")
                if not message.get("more_body"):
                    break
            seen.append(len(body))
            await send({"type": "http.response.start", "status": 200, "headers": []})
            await send({"type": "http.response.body", "body": b"ok"})
        return app

    async def middleware_client(self, max_bytes, seen):
        transport = httpx.ASGITransport(app=BodyLimitMiddleware(self.echo_app(seen), max_bytes=max_bytes))
        return httpx.AsyncClient(transport=transport, base_url="http://test")

    async def test_declared_oversized_body_is_rejected_before_the_handler_runs(self):
        seen = []
        async with await self.middleware_client(100, seen) as client:
            response = await client.post("/", content=b"x" * 101)
        self.assertEqual(response.status_code, 413)
        self.assertIn("too large", response.json()["detail"])
        self.assertEqual(seen, [])

    async def test_body_at_the_limit_is_accepted(self):
        seen = []
        async with await self.middleware_client(100, seen) as client:
            response = await client.post("/", content=b"x" * 100)
        self.assertEqual((response.status_code, seen), (200, [100]))

    async def test_chunked_body_without_content_length_is_counted(self):
        seen = []
        async def chunks():
            for _ in range(3):
                yield b"x" * 50
        async with await self.middleware_client(100, seen) as client:
            response = await client.post("/", content=chunks())
        self.assertEqual(response.status_code, 413)
        self.assertEqual(seen, [])

    async def test_app_rejects_a_huge_dataset_body_without_parsing_it(self):
        with patch("backend.training.datasets.DatasetStore.ingest_content") as ingest:
            response = await self.client.post("/datasets/ingest", content=b"x" * (33 * 1024 ** 2),
                                              headers={"content-type": "application/json"})
        self.assertEqual(response.status_code, 413)
        ingest.assert_not_called()

    async def test_content_field_has_its_own_limit(self):
        training_routes._training_setup()
        try:
            too_long = await self.client.post("/datasets/ingest", json={"name": "big", "format": "text",
                                                                          "content": "x" * 16_000_001})
            fine = await self.client.post("/datasets/ingest", json={"name": "ok", "format": "text",
                                                                    "content": "a line\n" * 1000})
        finally:
            training_routes._get_manager().shutdown()
        self.assertEqual(too_long.status_code, 413)
        self.assertEqual(fine.status_code, 201, fine.text)

    async def test_rag_content_field_has_the_same_limit(self):
        response = await self.client.post("/rag/documents", json={"name": "big.txt", "kind": "txt",
                                                                  "content": "x" * 16_000_001})
        self.assertEqual(response.status_code, 413)

    async def test_context_meter_does_not_tokenize_a_huge_message(self):
        self.sup._engine.count_messages = MagicMock(side_effect=AssertionError("must not tokenize"))
        started = time.time()
        response = await self.client.post("/inference/context-usage", json={
            "messages": [{"role": "user", "content": "word " * 400_000}], "max_tokens": 64})
        self.assertEqual(response.status_code, 200, response.text)
        body = response.json()
        self.assertLess(time.time() - started, 1.0)
        self.assertFalse(body["exact"])
        self.assertGreater(body["fill"], 1.0)
        self.assertEqual(body["limit"], self.sup._engine.context_size())

    async def test_context_meter_still_counts_normal_messages(self):
        response = await self.client.post("/inference/context-usage", json={
            "messages": [{"role": "user", "content": "hello"}], "max_tokens": 64})
        self.assertEqual(response.status_code, 200)
        self.assertTrue(response.json()["exact"])


if __name__ == "__main__":
    unittest.main()
