"""GGUF adapters: whether one fits a model, and running it with llama.cpp."""
from pathlib import Path
import struct
import tempfile
import unittest

from backend.adapters.gguf_fit import check_adapter_file, misfit, read_tensors
from gguf_files import text, write_adapter, write_gguf, write_model

EMBEDDING = "token_embd.weight"


class Folder(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()


class Fit(Folder):
    def setUp(self):
        super().setUp()
        self.model = write_model(self.root / "model.gguf")

    def adapter(self, **options) -> Path:
        self.count = getattr(self, "count", 0) + 1
        return write_adapter(self.root / f"adapter-{self.count}.gguf", **options)

    def test_a_matching_adapter_fits(self):
        self.assertEqual(misfit(self.adapter(), self.model), "")

    def test_each_mismatch_has_its_own_reason(self):
        missing = {"blk.90.attn_q.weight.lora_a": (4, 2), "blk.90.attn_q.weight.lora_b": (2, 8)}
        for adapter, reason in (
                (self.adapter(arch="qwen3"), "This adapter is for qwen3 models. Tiny is a llama model."),
                (self.adapter(width=4), "This adapter was made for a model of a different size than Tiny."),
                # A wrong size anywhere says more than a missing part.
                (self.adapter(width=4, extra=missing),
                 "This adapter was made for a model of a different size than Tiny."),
                (self.adapter(block=90), "This adapter changes parts that Tiny does not have."),
                (self.adapter(missing="lora_b"), "This adapter file is damaged or incomplete.")):
            self.assertEqual(misfit(adapter, self.model, "Tiny"), reason)

    def test_token_embeddings_are_compared_the_other_way_round(self):
        def with_embedding(a, b):
            return self.adapter(extra={EMBEDDING + ".lora_a": a, EMBEDDING + ".lora_b": b})
        # The model's is (width 8, vocabulary 16). As in llama-adapter.cpp: model[0] == b[1] and model[1] == a[1].
        self.assertEqual(misfit(with_embedding((2, 16), (2, 8)), self.model), "")
        self.assertIn("different size", misfit(with_embedding((8, 2), (2, 16)), self.model))

    def test_norm_tensors_do_not_matter(self):
        self.assertEqual(misfit(self.adapter(extra={"blk.77.attn_norm.weight": (3,)}), self.model), "")

    def test_a_split_model_is_read_from_all_its_parts(self):
        name = "big-{:05d}-of-00002.gguf"
        first = write_gguf(self.root / name.format(1), {"general.architecture": "llama", "general.type": "model"},
                           {"token_embd.weight": (8, 16)})
        self.assertIn("could not be read", misfit(self.adapter(), first))   # a part is missing
        write_gguf(self.root / name.format(2), {}, {"blk.0.attn_q.weight": (8, 16)})
        self.assertEqual(misfit(self.adapter(), first), "")
        self.assertEqual(set(read_tensors(first).shapes), {"token_embd.weight", "blk.0.attn_q.weight"})

    def test_the_original_model_is_read_from_the_header(self):
        self.assertEqual(read_tensors(self.model).base_repo, "")
        named = write_model(self.root / "named.gguf", base="Qwen/Qwen3-0.6B")
        self.assertEqual(read_tensors(named).base_repo, "Qwen/Qwen3-0.6B")


class AdapterFile(Folder):
    def refused(self, path: Path, reason: str) -> None:
        with self.assertRaises(ValueError) as caught:
            check_adapter_file(path)
        self.assertEqual(str(caught.exception), reason)

    def test_trigger_phrase_and_non_lora_adapters_are_refused(self):
        self.refused(write_adapter(self.root / "a.gguf", metadata={"adapter.alora.invocation_tokens": [1, 2]}),
                     "This adapter only works after a trigger phrase, which is not supported.")
        self.refused(write_adapter(self.root / "b.gguf", kind="control_vector"), "Only LoRA adapters are supported.")

    def test_a_model_is_not_an_adapter(self):
        self.refused(write_model(self.root / "m.gguf"), "This file is not an adapter.")

    def test_damaged_files_are_refused(self):
        damaged = "This adapter file is damaged or incomplete."
        name = "blk.1.attn_q.weight"
        good = write_adapter(self.root / "good.gguf").read_bytes()
        for label, data in {"empty": b"", "not gguf": b"PK\3\4" * 40, "cut header": good[:90],
                            "cut weights": good[:-8]}.items():
            with self.subTest(label):
                path = self.root / f"{label}.gguf"
                path.write_bytes(data)
                self.refused(path, damaged)
        self.refused(write_adapter(self.root / "x.gguf", extra={"strange": (2, 2)}), damaged)
        self.refused(write_adapter(self.root / "y.gguf", extra={name + ".lora_a": (8, 2), name + ".lora_b": (3, 16)}),
                     damaged)
        self.refused(write_gguf(self.root / "z.gguf", {"general.architecture": "llama", "general.type": "adapter",
                                                       "adapter.type": "lora"}, {}), damaged)

    def test_an_oversized_header_is_refused_without_a_large_read(self):
        start = b"GGUF" + struct.pack("<IQQ", 3, 1, 1) + text("k")
        for label, data in {"string": struct.pack("<IQ", 8, 2**40), "array": struct.pack("<IIQ", 9, 4, 2**60),
                            "strings": struct.pack("<IIQ", 9, 8, 2**60),
                            "tensors": b""}.items():
            with self.subTest(label):
                path = self.root / f"{label}.gguf"
                path.write_bytes((b"GGUF" + struct.pack("<IQQ", 3, 2**60, 0) if not data else start + data) + b"\0" * 64)
                self.refused(path, "This adapter file is damaged or incomplete.")


if __name__ == "__main__":
    unittest.main()
