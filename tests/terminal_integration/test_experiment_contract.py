import unittest

from backend.training.schemas import TrainingConfig, TrainingOptions
from magnite_terminal.experiment import Experiment, Options


class ExperimentContract(unittest.TestCase):
    def test_defaults_and_bounds(self):
        self.assertEqual(Options().model_dump(), TrainingOptions().model_dump())
        for key, field in TrainingOptions.model_json_schema()["properties"].items():
            other = Options.model_json_schema()["properties"][key]
            for bound in ("minimum", "maximum", "exclusiveMaximum", "exclusiveMinimum"):
                self.assertEqual(other.get(bound), field.get(bound), key)
        cfg = Experiment(
            version=1, base_model="A", dataset_id="d", options={}
        ).flatten()
        payload = cfg.payload("local:a")
        self.assertEqual(TrainingConfig.model_validate(payload).base_model, "local:a")
        self.assertEqual(
            set(payload),
            set(TrainingOptions.model_fields) | {"base_model", "dataset_id"},
        )
