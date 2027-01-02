import tempfile
import unittest
from pathlib import Path

from magnite_terminal.experiment import read_experiment, save_experiment


class ConfigTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.src = Path(folder.name) / "input.yaml"
        self.header = "version: 1\nbase_model: A\ndataset_id: d\noptions:\n"

    def read(self, text):
        self.src.write_text(text, encoding="utf-8")
        return read_experiment(self.src)

    def test_config_round_trip(self):
        for rate, number in [("2e-4", 0.0002), ("1e-3", 0.001), ("0.0002", 0.0002)]:
            cfg = self.read(self.header + "  learning_rate: " + rate)
            self.assertEqual(cfg.learning_rate, number)
            target = self.src.with_name(rate)
            save_experiment(target, cfg)
            self.assertEqual(read_experiment(target), cfg)
            self.assertIn("rank: 8", target.read_text())
            with self.assertRaises(FileExistsError):
                save_experiment(target, cfg)
        self.assertEqual(len(list(self.src.parent.glob("*"))), 4)

    def test_invalid(self):
        for field in [
            "rank: true",
            "rank: 1\n  rank: 2",
            "seed: 4294967296",
            "dropout: true",
            "blueprint_node: null",
            "gradient_accumulation_steps: 1",
            "quantization: auto",
            "validation_split: .6",
            "typo: 2",
            "1: 2",
            "rank: [1]",
            "name: !custom a",
            "name: &a x\n  target_modules: *a",
            "rank: 1\n---\na: b",
            *[
                "learning_rate: " + s
                for s in ("true", "NaN", "2e", "0", "1e309", "0x1", "0b1", "1_", "0:0.1", ".nan", "1.1")
            ],
        ]:
            with self.subTest(field=field), self.assertRaises(ValueError):
                self.read(self.header + "  " + field)
        for text in [
            self.header.replace("1", "2"),
            self.header.replace("1", "true"),
            self.header + "bad: 1\n",
            self.header + "version: 1\n",
        ]:
            with self.assertRaises(ValueError):
                self.read(text.replace("options:\n", "options: {}\n"))

    def test_limit_and_example(self):
        text = (self.header + "  {}\n#").ljust(65536)
        self.assertEqual(self.read(text).rank, 8)
        with self.assertRaises(ValueError):
            self.read(text + " ")
        example = Path(__file__).resolve().parents[2] / "docs/examples/terminal-training.yaml"
        self.assertEqual(read_experiment(example).validation_split, 0.1)
