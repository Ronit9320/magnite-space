"""Converting standard (PEFT) LoRA adapters to GGUF, compared with llama.cpp's own converter."""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

import numpy as np

from backend.adapters.convert import FAMILIES, NotConvertible, convert, describe, family_of
from backend.adapters.gguf_fit import check_adapter_file, read_tensors
from gguf_files import read_gguf, write_gguf

DATA = Path(__file__).parent / "data" / "converted_adapters"
HEADS = (4, 2)
PREFIX = "base_model.model.model.layers.0."
START = "This adapter cannot be used with GGUF models: "


def write_safetensors(path: Path, tensors: dict[str, tuple[str, tuple[int, ...], bytes]]) -> None:
    """name -> (dtype, shape, data): numpy has no BF16, so the file is written by hand."""
    header, data = {}, b""
    for name, (dtype, shape, raw) in tensors.items():
        header[name] = {"dtype": dtype, "shape": shape, "data_offsets": [len(data), len(data) + len(raw)]}
        data += raw
    text = json.dumps(header).encode()
    path.write_bytes(struct.pack("<Q", len(text)) + text + data)


def write_peft(folder: Path, *, extra=None, drop=(), layers=1, rank=2, width=8, out=16, part="self_attn.q_proj",
               weights=True, **config) -> Path:
    """A small standard adapter that changes one part. `extra`: more tensors, name -> shape."""
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "adapter_config.json").write_text(json.dumps(
        {"peft_type": "LORA", "r": rank, "lora_alpha": 4, "target_modules": [part.split(".")[-1]], **config}))
    shapes = {}
    for layer in range(layers):
        name = f"base_model.model.model.layers.{layer}.{part}"
        shapes |= {name + ".lora_A.weight": (rank, width), name + ".lora_B.weight": (out, rank)}
    shapes = {name: shape for name, shape in {**shapes, **(extra or {})}.items() if name not in drop}
    if weights:
        write_safetensors(folder / "adapter_model.safetensors", {
            name: ("F32", shape, np.full(shape, 0.25, "<f4").tobytes()) for name, shape in shapes.items()})
    return folder


class Converting(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def converted(self, folder: Path, family="llama", heads=HEADS):
        target = self.root / "converted.gguf"
        convert(folder, target, family, heads)
        return read_gguf(target)

    def test_matches_the_official_converter(self):
        for name in ("llama", "mistral", "qwen2", "qwen3", "gemma2", "gemma3", "phi3"):
            with self.subTest(name):
                metadata, tensors = self.converted(DATA / name, "llama" if name == "mistral" else name)
                expected_metadata, expected = read_gguf(DATA / name / "expected.gguf")
                self.assertEqual(tensors, expected)
                self.assertGreaterEqual(len(expected), 8)
                for key in ("general.architecture", "general.type", "adapter.type", "adapter.lora.alpha"):
                    self.assertEqual(metadata[key], expected_metadata[key])
                check_adapter_file(self.root / "converted.gguf")

    def test_the_description_is_what_the_file_holds(self):
        for family in sorted(FAMILIES):
            with self.subTest(family):
                self.converted(DATA / family, family)
                self.assertEqual(describe(DATA / family, family).shapes,
                                 read_tensors(self.root / "converted.gguf").shapes)

    def test_half_precision_is_exact(self):
        random = np.random.default_rng(1)
        values = random.standard_normal((16, 2)).astype(np.float32)
        half = values.astype("<f2")
        brain = (values.view("<u4") >> 16).astype("<u2")   # the upper half of each 32-bit value
        for dtype, raw, exact in (("F16", half.tobytes(), half.astype("<f4")),
                                  ("BF16", brain.tobytes(), (brain.astype("<u4") << 16).view("<f4"))):
            with self.subTest(dtype):
                folder = write_peft(self.root / dtype)
                write_safetensors(folder / "adapter_model.safetensors", {
                    PREFIX + "self_attn.v_proj.lora_A.weight": ("F32", (2, 8), bytes(64)),
                    PREFIX + "self_attn.v_proj.lora_B.weight": (dtype, (16, 2), raw)})
                _, tensors = self.converted(folder)
                self.assertEqual(tensors["blk.0.attn_v.weight.lora_b"], ((2, 16), 0, exact.tobytes()))

    def test_rslora_strength(self):
        folder = write_peft(self.root / "a", rank=4, lora_alpha=16, use_rslora=True)
        metadata, _ = self.converted(folder)
        self.assertEqual(metadata["adapter.lora.alpha"], 32.0)   # llama.cpp divides by 4, PEFT by 2
        self.assertEqual(describe(folder, "llama").alpha, 32.0)

    def test_multimodal_checkpoints_name_their_layers_differently(self):
        for prefix in ("base_model.model.model.language_model.layers.3.", "base_model.model.language_model.model.layers.3."):
            part = prefix + "mlp.up_proj"
            folder = write_peft(self.root / "m", extra={part + ".lora_A.weight": (2, 8), part + ".lora_B.weight": (16, 2)})
            self.assertIn("blk.3.ffn_up.weight.lora_a", describe(folder, "gemma3").shapes)

    def test_every_refusal_names_its_reason(self):
        lora = ("lora_A.weight", "lora_B.weight")
        q = PREFIX + "self_attn.q_proj."
        cases = {
            "it has no safetensors weights.": {"weights": False},
            "it uses DoRA.": {"use_dora": True},
            "it uses DoRA. ": {"extra": {q + "lora_magnitude_vector": (16,)}},
            "it also replaces whole layers.": {"modules_to_save": ["lm_head"]},
            "it also replaces whole layers. ": {"extra": {"base_model.model.model.norm.weight": (8,)}},
            "it also changes bias values.": {"bias": "lora_only"},
            "it also changes bias values. ": {"lora_bias": True},
            "it also changes bias values.  ": {"extra": {q + "lora_B.bias": (16,)}},
            "it also changes the word embeddings or the output layer.": {"extra": {
                "base_model.model.model.embed_tokens.lora_embedding_A": (2, 32),
                "base_model.model.model.embed_tokens.lora_embedding_B": (8, 2)}},
            "it also changes the word embeddings or the output layer. ": {"extra": {
                f"base_model.model.lm_head.{half}": (2, 2) for half in lora}},
            "its strength differs between layers.": {"rank_pattern": {"q_proj": 4}},
            "its strength differs between layers. ": {"alpha_pattern": {"q_proj": 4}},
            "its strength differs between layers.  ": {"extra": {PREFIX + "self_attn.v_proj.lora_A.weight": (3, 8),
                                                                PREFIX + "self_attn.v_proj.lora_B.weight": (16, 3)}},
            "it was trained from a modified copy of the model.": {"init_lora_weights": "pissa_niter_4"},
            "it was trained from a modified copy of the model. ": {"init_lora_weights": "olora"},
            "it only works after a trigger phrase.": {"alora_invocation_tokens": [1, 2]},
            "it repeats layers of the model.": {"layer_replication": [[0, 2]]},
            "it uses a kind of LoRA that is not supported.": {"use_new_trick": True},
            "it changes a part that is not supported (self_attn.other_proj).": {"extra": {
                PREFIX + f"self_attn.other_proj.{half}": (2, 2) for half in lora}},
            "it changes a part that is not supported (vision_tower.layers.0.self_attn.q_proj).": {"extra": {
                f"base_model.model.vision_tower.layers.0.self_attn.q_proj.{half}": (2, 2) for half in lora}},
        }
        for number, (reason, options) in enumerate(cases.items()):
            with self.subTest(reason=reason, options=options):
                folder = write_peft(self.root / str(number), **options)
                for action in (lambda: describe(folder, "llama"), lambda: self.converted(folder)):
                    with self.assertRaises(NotConvertible) as caught:
                        action()
                    self.assertEqual(str(caught.exception), START + reason.strip())
        self.assertFalse((self.root / "converted.gguf").exists())

    def test_harmless_settings_are_accepted(self):
        for number, options in enumerate(({"init_lora_weights": value} for value in (True, False, None, "gaussian", "eva", "orthogonal"))):
            describe(write_peft(self.root / str(number), **options), "llama")
        describe(write_peft(self.root / "n", bias="none", use_dora=False, modules_to_save=None, rank_pattern={},
                            alpha_pattern={}, layer_replication=None, lora_bias=False), "llama")

    def test_damaged_adapters_are_refused(self):
        cut = write_peft(self.root / "cut")
        weights = cut / "adapter_model.safetensors"
        weights.write_bytes(weights.read_bytes()[:-8])
        config = write_peft(self.root / "config")
        (config / "adapter_config.json").write_text("[]")
        half = write_peft(self.root / "half", drop=(PREFIX + "self_attn.q_proj.lora_B.weight",))
        flat = write_peft(self.root / "flat", extra={PREFIX + "self_attn.q_proj.lora_A.weight": (16,)})
        whole = write_peft(self.root / "type")
        write_safetensors(whole / "adapter_model.safetensors", {
            PREFIX + "self_attn.q_proj.lora_A.weight": ("I8", (2, 8), bytes(16)),
            PREFIX + "self_attn.q_proj.lora_B.weight": ("I8", (16, 2), bytes(32))})
        for folder in (cut, config, half, flat, whole, self.root / "gone"):
            with self.subTest(folder.name), self.assertRaises(ValueError):
                describe(folder, "llama")

    def test_unusable_head_counts_are_refused(self):
        folder = write_peft(self.root / "a")
        for heads in ((0, 0), (3, 3), (16, 16)):
            with self.subTest(heads), self.assertRaises(ValueError):
                self.converted(folder, heads=heads)
        self.assertFalse((self.root / "converted.gguf").exists())
        self.converted(folder, "qwen3", (0, 0))   # only llama models need them

    def test_families(self):
        self.assertEqual([family_of(name) for name in (
            "LlamaForCausalLM", "MistralForCausalLM", "Qwen2ForCausalLM", "Qwen3ForCausalLM", "Gemma2ForCausalLM",
            "Gemma3ForCausalLM", "Gemma3ForConditionalGeneration", "Phi3ForCausalLM", "GPT2LMHeadModel", "")],
            ["llama", "llama", "qwen2", "qwen3", "gemma2", "gemma3", "gemma3", "phi3", "", ""])

    def test_head_counts_are_read_from_the_model(self):
        def heads(**values):
            path = write_gguf(self.root / "m.gguf", {"general.architecture": "llama", **{
                f"llama.attention.{key}": value for key, value in values.items()}}, {"x.weight": (len(values) + 1, 2)})
            return read_tensors(path).heads
        self.assertEqual(heads(head_count=9, head_count_kv=3), (9, 3))
        self.assertEqual(heads(head_count=9), (9, 9))
        self.assertEqual(heads(), (0, 0))
        self.assertEqual(heads(head_count=[9, 8], head_count_kv=3, extra=1), (0, 0))

    def test_no_ml_runtime_is_needed(self):
        code = ("import sys; import backend.adapters.convert; "
                "sys.exit(any(name in sys.modules for name in ('torch', 'transformers', 'gguf', 'llama_cpp')))")
        source = Path(__file__).parents[1] / "src"
        self.assertEqual(subprocess.run([sys.executable, "-c", code], cwd=source).returncode, 0)

    def test_the_source_is_not_changed(self):
        folder = self.root / "copy"
        shutil.copytree(DATA / "llama", folder)
        before = {path.name: path.read_bytes() for path in folder.iterdir()}
        self.converted(folder)
        self.assertEqual({path.name: path.read_bytes() for path in folder.iterdir()}, before)


if __name__ == "__main__":
    unittest.main()
