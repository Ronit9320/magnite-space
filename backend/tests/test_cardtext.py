"""Readable text from Hugging Face dataset cards: search summaries, page sections and row examples."""
import unittest

from backend.training import cardtext
from backend.training.datasets import column_format


class SummaryTests(unittest.TestCase):
    def test_headings_titles_and_emojis_are_dropped(self):
        self.assertEqual(cardtext.summary("GSM8K Dataset Summary GSM8K (Grade School Math 8K) is a dataset of 8.5K math word "
                                          "problems. More text follows here with no end", "Grade School Math 8K", "openai/gsm8k"),
                         "GSM8K (Grade School Math 8K) is a dataset of 8.5K math word problems.")
        self.assertEqual(cardtext.summary("\U0001f4da FineWeb-Edu 1.3 trillion tokens of the finest data the \U0001f310 web has "
                                          "to offer What is it? \U0001f4da FineWeb-Edu dataset consists of 1.3T tokens of "
                                          "educational web pages.", "FineWeb-Edu", "HuggingFaceFW/fineweb-edu"),
                         "FineWeb-Edu dataset consists of 1.3T tokens of educational web pages.")
        self.assertEqual(cardtext.summary("UltraChat 200k This is a heavily filtered version of the UltraChat dataset.",
                                          "UltraChat 200k", "HuggingFaceH4/ultrachat_200k"),
                         "This is a heavily filtered version of the UltraChat dataset.")
        self.assertEqual(cardtext.summary('"wikitext" Dataset Summary The WikiText language modeling dataset is a collection '
                                          "of over 100 million tokens.", "WikiText", "Salesforce/wikitext"),
                         "The WikiText language modeling dataset is a collection of over 100 million tokens.")

    def test_link_labels_and_addresses_are_dropped(self):
        self.assertEqual(cardtext.summary("Tiny Stories were written by a model for young readers: https://example.org/paper. "
                                          "Each story uses a small, simple vocabulary.", "", "x/tiny"),
                         "Stories were written by a model for young readers. Each story uses a small, simple vocabulary.")
        self.assertEqual(cardtext.summary("Paper · Project page · Code · Collection Each program is packaged with the files "
                                          "it needs to run.", "", "x/code"),
                         "Each program is packaged with the files it needs to run.")

    def test_a_card_without_prose_has_no_summary(self):
        self.assertEqual(cardtext.summary("FineFineWeb: A Comprehensive Study arXiv: Coming Soon Project Page: Coming Soon "
                                          "Data Statistics Domain (#tokens/#samples) Iteration 1 Tokens 2 Tokens", "",
                                          "m-a-p/FineFineWeb"), "")

    def test_a_long_first_sentence_is_shortened_at_a_word(self):
        text = cardtext.summary("This dataset contains " + "many short questions and answers " * 20 + "for training.", "", "x/y")
        self.assertLessEqual(len(text), cardtext.SUMMARY_LIMIT + 1)
        self.assertTrue(text.endswith("…"))


README = """# Dataset Card for QA

## Table of Contents
- [Dataset Description](#dataset-description)
- [Dataset Structure](#dataset-structure)

## Dataset Description

- **Homepage:** https://example.org/qa
- **Paper:** [QA paper](https://arxiv.org/abs/2101.00001)
- **Point of Contact:** [More Information Needed]

### Dataset Summary

QA is a set of [hand-written](https://example.org) questions with answers, made for a quiz night. ![badge](https://img.shields.io/x) 🎉

## Dataset Structure

### Data Fields

The fields are as follows:

- question: the question, as one sentence.
- answer: the answer, in a few words.

| split | rows |
|-------|------|
| train | 900  |

The splits are shown below:

```python
from datasets import load_dataset
```

## Dataset Creation

### Source Data

Two volunteers wrote and checked every pair over a weekend.

## Considerations for Using the Data

[More Information Needed]

## Citation

@article{qa, title={QA}}
"""


class SectionTests(unittest.TestCase):
    def test_the_card_is_sorted_into_readable_sections(self):
        found = cardtext.sections(README)
        self.assertEqual(found["about"], ["QA is a set of hand-written questions with answers, made for a quiz night."])
        self.assertEqual(found["sections"], [
            {"topic": "contents", "paragraphs": ["• question: the question, as one sentence.\n• answer: the answer, in a few words."]},
            {"topic": "creation", "paragraphs": ["Two volunteers wrote and checked every pair over a weekend."]}])
        self.assertEqual(found["links"], [{"label": "Homepage", "url": "https://example.org/qa"},
                                          {"label": "Paper", "url": "https://arxiv.org/abs/2101.00001"}])

    def test_a_card_without_an_introduction_borrows_its_first_paragraph(self):
        found = cardtext.sections("## Data Fields\n\nEach row holds one short story written for children.\n")
        self.assertEqual(found["about"], ["Each row holds one short story written for children."])

    def test_an_empty_card(self):
        self.assertEqual(cardtext.sections(""), {"about": [], "sections": [], "links": []})

    def test_the_full_card_keeps_its_markdown_without_emojis_badges_or_html(self):
        text = cardtext.readable_readme("# 🍷 FineWeb\n\n<center><img src='x.png'></center>\n\n"
                                        "[![badge](https://img.shields.io/x)](https://x) Text **here**.\n\n```\n🙂 code\n```")
        self.assertEqual(text, "# FineWeb\n\nText **here**.\n\n```\n🙂 code\n```")


class ExampleTests(unittest.TestCase):
    def test_rows_keep_chats_as_turns(self):
        rows = [{"prompt": "Hi", "id": 7, "messages": [{"from": "human", "value": "Hi"}, {"from": "gpt", "value": "Hello"}],
                 "note": None}]
        self.assertEqual(cardtext.example_rows(rows, ["prompt", "id", "messages", "note"]), [[
            {"name": "prompt", "kind": "text", "text": "Hi"},
            {"name": "id", "kind": "value", "text": "7"},
            {"name": "messages", "kind": "chat", "more": 0,
             "turns": [{"role": "user", "content": "Hi"}, {"role": "assistant", "content": "Hello"}]},
            {"name": "note", "kind": "empty", "text": ""}]])

    def test_long_chats_and_values_are_shortened(self):
        turns = [{"role": "user", "content": "word " * 300}] * 8
        field = cardtext.example_rows([{"c": turns}], ["c"])[0][0]
        self.assertEqual((len(field["turns"]), field["more"]), (6, 2))
        self.assertLessEqual(len(field["turns"][0]["content"]), 501)


class FormatTests(unittest.TestCase):
    def test_columns_name_the_training_format(self):
        self.assertEqual(column_format(["prompt", "prompt_id", "messages"]), "chat")
        self.assertEqual(column_format(["instruction", "input", "output", "text"]), "instruction")
        self.assertEqual(column_format(["question", "answer"]), "instruction")
        self.assertEqual(column_format(["id", "url", "title", "text"]), "text")
        self.assertEqual(column_format(["image", "label"]), "other")
        self.assertEqual(column_format([]), "")


if __name__ == "__main__":
    unittest.main()
