"""Dataset normalization, CSV limits, and dataset ownership while training jobs run."""
import unittest
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import tempfile
import threading
from unittest.mock import patch
from backend.training.datasets import DatasetStore, CSV_FIELD_LIMIT
from backend.training.jobs import TrainingJobManager
from backend.training.schemas import TrainingConfig



class DatasetTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.store = DatasetStore(self.temp.name, str(self.root/'data.db'))

    def test_bom_normalization_raw_and_file(self):
        for fmt, content in [('csv','instruction,output\nQuestion,Answer\n'), ('jsonl','{"text":"valid"}')]:
            expected = Path(self.store.ingest_content('x', content, fmt).path).read_text()
            self.assertEqual(Path(self.store.ingest_content('x', '\ufeff'+content, fmt).path).read_text(), expected)
            path = self.root/('bom.'+fmt)
            path.write_text('\ufeff'+content, encoding='utf-8')
            self.assertEqual(Path(self.store.ingest_path(str(path)).path).read_text(), expected)

    def test_invalid_values_and_csv_size_boundaries(self):
        for value in (None, True, 123, [], {}, ''):
            for key in ('input','instruction','content'):
                with self.assertRaisesRegex(ValueError, 'Row 1'):
                    self.store.ingest_content('x', json.dumps({key:value}), 'jsonl')
        for content in ('label,text\ncategory\n', 'label,text\ncategory,\n', 'prompt,completion\nhello\n'):
            with self.assertRaisesRegex(ValueError, 'Row 2'):
                self.store.ingest_content('x', content, 'csv')
        for length in (CSV_FIELD_LIMIT-1, CSV_FIELD_LIMIT):
            self.assertEqual(self.store.ingest_content('x','text\n'+'x'*length,'csv').rows,1)
        with self.assertRaisesRegex(ValueError, 'maximum field size'):
            self.store.ingest_content('x','text\n'+'x'*(CSV_FIELD_LIMIT+1),'csv')

    def test_running_and_queued_dataset_ownership(self):
        entered, release = threading.Event(), threading.Event()
        def train(job, cfg, path, *args):
            job.status = 'running'
            entered.set()
            release.wait(5)
            self.assertTrue(Path(path).is_file())
            job.status = 'done'
        from backend.adapters.store import AdapterStore
        with patch('backend.training.jobs.run_training', train):
            manager = TrainingJobManager(self.temp.name, AdapterStore(str(self.root/'adapters.db')), self.store)
            try:
                datasets = [self.store.ingest_content('x','sample') for _ in range(2)]
                manager.start(TrainingConfig(base_model='test',dataset_id=datasets[0].id))
                self.assertTrue(entered.wait(5))
                manager.start(TrainingConfig(base_model='test',dataset_id=datasets[1].id))
                for dataset in datasets:
                    with self.assertRaisesRegex(RuntimeError, 'in use'): self.store.delete(dataset.id)
            finally:
                release.set()
                manager.shutdown()
            for dataset in datasets: self.assertTrue(self.store.delete(dataset.id))

    def test_start_delete_race(self):
        from backend.adapters.store import AdapterStore
        with patch('backend.training.jobs.run_training', lambda job, *args: setattr(job,'status','done')):
            manager = TrainingJobManager(self.temp.name, AdapterStore(str(self.root/'adapters.db')), self.store)
            try:
                for _ in range(20):
                    dataset = self.store.ingest_content('x','sample')
                    barrier = threading.Barrier(2)
                    def start():
                        barrier.wait()
                        try: return manager.start(TrainingConfig(base_model='test',dataset_id=dataset.id))
                        except ValueError: return None
                    def delete():
                        barrier.wait()
                        try: return self.store.delete(dataset.id)
                        except RuntimeError: return False
                    with ThreadPoolExecutor(2) as pool:
                        a, b = pool.submit(start), pool.submit(delete)
                        job, deleted = a.result(), b.result()
                    if job is not None and not deleted: self.assertTrue(Path(dataset.path).exists())
            finally: manager.shutdown()


if __name__ == "__main__":
    unittest.main()
