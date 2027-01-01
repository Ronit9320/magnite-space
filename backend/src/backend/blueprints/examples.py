"""The bundled examples: A (summarize one file), B (literature table) and C (support inbox triage).

The desktop asks for them when it connects (`POST /blueprints/examples`). Each example is saved once per
data folder and marked, so an example the person deletes is not brought back. Workflow steps pin the
child revisions saved here. Sample files go to `tool-workspace/examples/` only when absent. Seeded examples
belong to the built-in "Examples" project; `TEMPLATES` copies them into a new project of its own.
"""

from __future__ import annotations

import json
import logging
import os
from pathlib import Path
import stat
import threading

from backend.blueprints.schemas import Blueprint

logger = logging.getLogger(__name__)

DEFAULT_MODEL = "huggingface:Qwen--Qwen3-0.6B"

ASK_PROMPT = ("Answer the question using only the passages. If the passages do not contain the answer, reply: "
              "I could not find that in your documents. Reply in plain text only. Do not return JSON.")

S = {"type": "string"}
I = {"type": "integer"}
N = {"type": "number"}
B = {"type": "boolean"}
O = {"type": "object"}
FILE = {"type": "object", "properties": {"path": S, "name": S, "text": S}}
FILES = {"type": "array", "items": FILE}
NAMES = {"type": "array", "items": S}
ROWS = {"type": "array", "items": O}
PAPER = {"type": "object", "properties": {"title": S, "year": I, "method": S, "data": S, "results": S, "limits": S},
         "required": ["title", "year", "method", "data", "results", "limits"]}
TRIAGE = {"type": "object",
          "properties": {"queue": S, "priority": I, "customer": S, "order_id": S, "refund_amount": N, "summary": S},
          "required": ["queue", "priority", "customer", "order_id", "refund_amount", "summary"]}
RULES = {"type": "object", "properties": {"review": B, "reason": S}, "required": ["review", "reason"]}
ANSWER = {"type": "object", "properties": {"draft": S, "cites": {"type": "array", "items": S}, "grounded": B}}
RETRY = {"retries": 2, "then": "fallback"}


def n(node_id, kind, operation, name, inputs=None, outputs=None, **fields):
    return {"id": node_id, "kind": kind, "operation": operation, "name": name,
            "inputs": inputs or {}, "outputs": outputs or {}, **fields}


def e(source, target, out_port="value", in_port="value"):
    return {"source": {"node": source, "port": out_port}, "target": {"node": target, "port": in_port}}


def graph(name, nodes, edges):
    return {"version": 1, "name": name, "nodes": nodes, "edges": edges}


def field(node_id, name, path, source_type=O, value_type=S):
    return n(node_id, "transform", "field", name, {"value": source_type}, {"value": value_type},
             parameters={"path": path})


def template(node_id, name, text, ports):
    return n(node_id, "transform", "template", name, dict(ports), {"value": S}, parameters={"template": text})


def constant(node_id, name, value, schema=S):
    return n(node_id, "transform", "constant", name, outputs={"value": schema}, parameters={"value": value})


def output(node_id, name, schema):
    return n(node_id, "output", "output", name, {"value": schema}, {"value": schema})


def write(node_id, name, fmt, value_type):
    return n(node_id, "files", "write-file", name, {"value": value_type, "path": S}, {"receipt": O},
             format=fmt, keep_both=True)


# --- A. Summarize one file ----------------------------------------------------------------------

def summarize_one_file(model):
    return graph("Example A · Summarize one file", [
        n("folder", "input", "input", "Folder (try examples/documents)", outputs={"value": S}, input_type="folder"),
        n("pattern", "input", "input", "File name (try report.md)", outputs={"value": S}),
        n("read", "files", "read-files", "Read the file", {"folder": S, "pattern": S}, {"files": FILES}, max_files=1),
        n("first", "transform", "pick", "Take the file", {"value": FILES}, {"value": FILE},
          parameters={"position": "first"}),
        field("text", "Get its text", "text", FILE),
        template("prompt", "Ask for a summary", "Summarize this document in five short bullet points.\n\n{text}",
                 {"text": S}),
        n("summarize", "model", "generate", "Summarize", {"prompt": S}, {"summary": S}, binding={"model_id": model},
          response="text", max_tokens=400,
          system_prompt="You write short, faithful summaries. Use only facts from the document."),
        constant("path", "Summary file name", "summary.md"),
        write("save", "Save summary.md", "markdown", S),
        output("result", "Saved summary", O),
    ], [
        e("folder", "read", in_port="folder"), e("pattern", "read", in_port="pattern"),
        e("read", "first", out_port="files"), e("first", "text"), e("text", "prompt", in_port="text"),
        e("prompt", "summarize", in_port="prompt"), e("summarize", "save", out_port="summary"),
        e("path", "save", in_port="path"), e("save", "result", out_port="receipt"),
    ])


# --- B. Literature table --------------------------------------------------------------------------

PAPER_PROMPT = ("Read the start of this research paper and describe it as JSON with: title, year (a number), "
                "method, data, results, limits. Keep each value to one or two sentences.\n\n{text}")


def read_one_paper(model):
    return graph("Example B · Read one paper", [
        n("paper", "input", "input", "Paper (a Read files row)", outputs={"value": FILE}),
        field("text", "Get the text", "text", FILE),
        n("chunks", "transform", "split", "Split into chunks", {"value": S}, {"pieces": NAMES},
          parameters={"mode": "chunks", "size": 6000}),
        n("start", "transform", "pick", "Take the first chunk", {"value": NAMES}, {"value": S},
          parameters={"position": "first"}),
        template("prompt", "Ask for the details", PAPER_PROMPT, {"text": S}),
        n("extract", "model", "generate", "Extract details", {"prompt": S}, {"paper": PAPER},
          binding={"model_id": model}, max_tokens=400, on_failure=RETRY,
          system_prompt="Return only the requested JSON object."),
        field("again", "Prompt of the failed try", "inputs.prompt"),
        n("recover", "reasoning", "reason", "Extract carefully", {"prompt": S}, {"paper": PAPER},
          binding={"model_id": model}, system_prompt="Return only the requested JSON object."),
        n("either", "flow", "merge", "Either answer", {"a": PAPER, "b": PAPER}, {"value": PAPER}),
        field("name", "Get the file name", "name", FILE),
        n("file", "transform", "build-object", "File column", {"file": S}, {"value": O}),
        n("row", "transform", "merge-objects", "One table row", {"a": PAPER, "b": O}, {"value": O}),
        output("result", "Row", O),
    ], [
        e("paper", "text"), e("text", "chunks"), e("chunks", "start", out_port="pieces"),
        e("start", "prompt", in_port="text"), e("prompt", "extract", in_port="prompt"),
        e("extract", "either", out_port="paper", in_port="a"), e("extract", "again", out_port="failed"),
        e("again", "recover", in_port="prompt"), e("recover", "either", out_port="paper", in_port="b"),
        e("paper", "name"), e("name", "file", in_port="file"),
        e("either", "row", in_port="a"), e("file", "row", in_port="b"), e("row", "result"),
    ])


def literature_table(model, child):
    return graph("Example B · Literature table", [
        n("folder", "input", "input", "Papers folder (try examples/papers)", outputs={"value": S}, input_type="folder"),
        n("read", "files", "read-files", "Read the papers", {"folder": S}, {"files": FILES}, pattern="*", max_files=300),
        n("each", "workflow", "for-each", "Read each paper", {"items": FILES}, {"results": ROWS, "errors": ROWS},
          blueprint_id=child["id"], revision=child["revision"], item_input="paper", on_error="skip", max_items=300),
        n("sorted", "transform", "sort", "Newest first", {"rows": ROWS}, {"rows": ROWS},
          parameters={"field": "year", "descending": True}),
        constant("csv_name", "Table file name", "literature.csv"),
        write("table", "Save literature.csv", "csv", ROWS),
        n("lines", "transform", "join", "List the findings", {"items": ROWS}, {"value": S},
          parameters={"separator": "\n", "item_template": "- {title} ({year}): {results}"}),
        template("ask", "Ask for a synthesis",
                 "Findings from several papers:\n{lines}\n\nWrite a short synthesis: the main trends, where the "
                 "papers agree, and the open questions.", {"lines": S}),
        n("synthesis", "reasoning", "reason", "Write the synthesis", {"prompt": S}, {"text": S},
          binding={"model_id": model}, response="text", system_prompt="Write clear Markdown."),
        constant("md_name", "Synthesis file name", "synthesis.md"),
        write("notes", "Save synthesis.md", "markdown", S),
        n("problems", "transform", "join", "Papers that could not be read", {"items": ROWS}, {"value": S},
          parameters={"separator": "\n", "item_template": "Paper {index}: {message}"}),
        output("table_saved", "Table", O),
        output("synthesis_saved", "Synthesis", O),
        output("unread", "Could not be read", S),
    ], [
        e("folder", "read", in_port="folder"), e("read", "each", out_port="files", in_port="items"),
        e("each", "sorted", out_port="results", in_port="rows"), e("sorted", "table", out_port="rows"),
        e("csv_name", "table", in_port="path"), e("table", "table_saved", out_port="receipt"),
        e("each", "lines", out_port="results", in_port="items"), e("lines", "ask", in_port="lines"),
        e("ask", "synthesis", in_port="prompt"), e("synthesis", "notes", out_port="text"),
        e("md_name", "notes", in_port="path"), e("notes", "synthesis_saved", out_port="receipt"),
        e("each", "problems", out_port="errors", in_port="items"), e("problems", "unread"),
    ])


# --- C. Support inbox triage ----------------------------------------------------------------------

TRIAGE_SYSTEM = (
    "You triage customer support email. Return only JSON with: queue (billing, access, delivery, technical or "
    "other), priority (1 low to 5 urgent; 4 or 5 when the customer cannot work or is losing money), customer "
    "(their name, or an empty string), order_id (copied exactly, or an empty string), refund_amount (a number, "
    "0 when no refund is asked for) and summary (one sentence).")


def triage_one_email(model):
    return graph("Example C · Triage one email", [
        n("email", "input", "input", "Email (a Read files row)", outputs={"value": FILE}),
        field("text", "Get the text", "text", FILE),
        template("prompt", "Ask for the fields", "Email:\n{text}", {"text": S}),
        n("classify", "model", "generate", "Triage (small model)", {"prompt": S}, {"triage": TRIAGE},
          binding={"model_id": model}, max_tokens=256, on_failure=RETRY, system_prompt=TRIAGE_SYSTEM),
        field("again", "Prompt of the failed try", "inputs.prompt"),
        n("recover", "reasoning", "reason", "Triage carefully", {"prompt": S}, {"triage": TRIAGE},
          binding={"model_id": model}, system_prompt=TRIAGE_SYSTEM),
        n("either", "flow", "merge", "Either answer", {"a": TRIAGE, "b": TRIAGE}, {"value": TRIAGE}),
        n("check", "transform", "validate", "Check the fields", {"value": TRIAGE}, {"value": TRIAGE},
          parameters={"schema": TRIAGE}),
        output("triage", "Triage", TRIAGE),
    ], [
        e("email", "text"), e("text", "prompt", in_port="text"), e("prompt", "classify", in_port="prompt"),
        e("classify", "either", out_port="triage", in_port="a"), e("classify", "again", out_port="failed"),
        e("again", "recover", in_port="prompt"), e("recover", "either", out_port="triage", in_port="b"),
        e("either", "check"), e("check", "triage"),
    ])


def answer_one_email(model):
    return graph("Example C · Answer one email", [
        n("email", "input", "input", "Email text", outputs={"value": S}),
        n("search", "knowledge", "search", "Search the policies", {"query": S}, {"results": ROWS, "context": S},
          top_k=5, on_failure={"then": "fallback"}),
        field("why", "Why nothing was found", "error.message"),
        template("none", "No documents", "No policy passages are available ({message}). Say a person will follow up.",
                 {"message": S}),
        n("context", "flow", "merge", "Passages", {"a": S, "b": S}, {"value": S}),
        template("prompt", "Ask for a reply",
                 "Write a reply to this customer email.\n\nEmail:\n{email}\n\nUse only these passages and cite them "
                 "as [1], [2]:\n{context}", {"email": S, "context": S}),
        n("draft", "model", "generate", "Draft the reply", {"prompt": S}, {"draft": S}, binding={"model_id": model},
          response="text", max_tokens=400, system_prompt="You write short, polite support replies."),
        n("cites", "transform", "extract", "Find the citations", {"value": S}, {"value": NAMES},
          parameters={"pattern": r"\[(\d+)\]", "mode": "all"}),
        n("first_cite", "transform", "extract", "First citation", {"value": S}, {"value": S},
          parameters={"pattern": r"\[(\d+)\]", "mode": "first", "default": ""}),
        constant("nothing", "No citation", ""),
        n("grounded", "transform", "compare", "Cites a passage?", {"left": S, "right": S}, {"value": B},
          parameters={"operator": "not-equals"}),
        n("answer_object", "transform", "build-object", "The answer", {"draft": S, "cites": NAMES, "grounded": B},
          {"value": ANSWER}),
        output("answer", "Answer", ANSWER),
    ], [
        e("email", "search", in_port="query"), e("search", "context", out_port="context", in_port="a"),
        e("search", "why", out_port="failed"), e("why", "none", in_port="message"),
        e("none", "context", in_port="b"), e("email", "prompt", in_port="email"),
        e("context", "prompt", in_port="context"), e("prompt", "draft", in_port="prompt"),
        e("draft", "cites", out_port="draft"), e("draft", "first_cite", out_port="draft"),
        e("first_cite", "grounded", in_port="left"), e("nothing", "grounded", in_port="right"),
        e("draft", "answer_object", out_port="draft", in_port="draft"),
        e("cites", "answer_object", in_port="cites"), e("grounded", "answer_object", in_port="grounded"),
        e("answer_object", "answer"),
    ])


def apply_rules():
    return graph("Example C · Apply rules", [
        n("triage", "input", "input", "Triage", outputs={"value": TRIAGE}),
        field("refund", "Refund amount", "refund_amount", TRIAGE, N),
        field("priority", "Priority", "priority", TRIAGE, I),
        constant("limit", "Refund limit", 100, N),
        n("needs_review", "transform", "calculate", "Needs a person?", {"refund": N, "limit": N, "priority": I},
          {"value": B}, parameters={"expression": "refund > limit or priority >= 4"}),
        n("route", "flow", "branch", "Route", {"condition": B, "value": TRIAGE}, {"true": TRIAGE, "false": TRIAGE}),
        field("review_summary", "Summary", "summary", TRIAGE),
        field("auto_summary", "Summary", "summary", TRIAGE),
        template("review_reason", "Why it needs review", "Needs review: {summary}", {"summary": S}),
        template("auto_reason", "Why it can be answered", "Auto-reply allowed: {summary}", {"summary": S}),
        n("reason", "flow", "merge", "Reason", {"a": S, "b": S}, {"value": S}),
        n("rules_object", "transform", "build-object", "The decision", {"review": B, "reason": S}, {"value": RULES}),
        output("rules", "Decision", RULES),
    ], [
        e("triage", "refund"), e("triage", "priority"), e("refund", "needs_review", in_port="refund"),
        e("limit", "needs_review", in_port="limit"), e("priority", "needs_review", in_port="priority"),
        e("needs_review", "route", in_port="condition"), e("triage", "route"),
        e("route", "review_summary", out_port="true"), e("route", "auto_summary", out_port="false"),
        e("review_summary", "review_reason", in_port="summary"), e("auto_summary", "auto_reason", in_port="summary"),
        e("review_reason", "reason", in_port="a"), e("auto_reason", "reason", in_port="b"),
        e("needs_review", "rules_object", in_port="review"), e("reason", "rules_object", in_port="reason"),
        e("rules_object", "rules"),
    ])


def process_one_email(triage, rules, answer):
    def run(node_id, name, child, inputs, outputs):
        return n(node_id, "workflow", "run-blueprint", name, inputs, outputs,
                 blueprint_id=child["id"], revision=child["revision"])

    return graph("Example C · Process one email", [
        n("email", "input", "input", "Email (a Read files row)", outputs={"value": FILE}),
        run("triage_step", "Triage one email", triage, {"email": FILE}, {"triage": TRIAGE}),
        run("rules_step", "Apply rules", rules, {"triage": TRIAGE}, {"rules": RULES}),
        field("text", "Get the text", "text", FILE),
        run("answer_step", "Answer one email", answer, {"email": S}, {"answer": ANSWER}),
        field("name", "Get the file name", "name", FILE),
        n("file", "transform", "build-object", "File column", {"file": S}, {"value": O}),
        n("row_object", "transform", "merge-objects", "One row", {"a": TRIAGE, "b": RULES, "c": ANSWER, "d": O},
          {"value": O}),
        output("row", "Row", O),
    ], [
        e("email", "triage_step", in_port="email"), e("triage_step", "rules_step", out_port="triage", in_port="triage"),
        e("email", "text"), e("text", "answer_step", in_port="email"), e("email", "name"),
        e("name", "file", in_port="file"),
        e("triage_step", "row_object", out_port="triage", in_port="a"),
        e("rules_step", "row_object", out_port="rules", in_port="b"),
        e("answer_step", "row_object", out_port="answer", in_port="c"),
        e("file", "row_object", in_port="d"), e("row_object", "row"),
    ])


def morning_inbox(process):
    return graph("Example C · Morning inbox", [
        n("folder", "input", "input", "Inbox folder (try examples/inbox)", outputs={"value": S}, input_type="folder"),
        n("only", "input", "input", "Only these files ([] reads all)", outputs={"value": NAMES}),
        n("read", "files", "read-files", "Read the emails", {"folder": S, "names": NAMES}, {"files": FILES},
          pattern="*.txt", max_files=500),
        n("each", "workflow", "for-each", "Process each email", {"items": FILES}, {"results": ROWS, "errors": ROWS},
          blueprint_id=process["id"], revision=process["revision"], item_input="email", on_error="skip",
          max_items=500),
        n("today", "transform", "now", "Today", outputs={"value": S}, parameters={"format": "YYYY-MM-DD"}),
        template("csv_name", "Table file name", "triage-{date}.csv", {"date": S}),
        write("table", "Save the triage table", "csv", ROWS),
        n("by_queue", "transform", "summarize", "Count by queue", {"rows": ROWS}, {"value": ROWS},
          parameters={"group_by": "queue", "measures": [{"op": "count", "as": "emails"},
                                                        {"op": "average", "field": "priority", "as": "priority"}]}),
        n("queue_lines", "transform", "join", "Queue lines", {"items": ROWS}, {"value": S},
          parameters={"item_template": "- {queue}: {emails} emails, average priority {priority}"}),
        n("flagged", "transform", "filter", "Needs a person", {"rows": ROWS}, {"rows": ROWS},
          parameters={"conditions": [{"path": "review", "operator": "equals", "value": True}], "match": "all"}),
        n("flagged_files", "transform", "pluck", "Their files", {"rows": ROWS}, {"values": NAMES},
          parameters={"path": "file"}),
        n("flagged_lines", "transform", "join", "Review list", {"items": NAMES}, {"value": S},
          parameters={"item_template": "- {item}"}),
        n("failed_lines", "transform", "join", "Problems list", {"items": ROWS}, {"value": S},
          parameters={"item_template": "- email {index}: {message}"}),
        template("report_text", "Write the report",
                 "# Morning inbox, {date}\n\n## By queue\n{queues}\n\n## Needs a person\n{flagged}\n\n"
                 "## Could not be processed\n{failed}\n",
                 {"date": S, "queues": S, "flagged": S, "failed": S}),
        template("report_name", "Report file name", "triage-{date}.md", {"date": S}),
        write("report", "Save the report", "markdown", S),
        field("saved_path", "Saved table path", "path"),
        n("notify", "tool", "run-command", "Notify", {"path": S}, {"receipt": O},
          command="examples/scripts/notify.sh {path}", timeout_s=30),
        output("report_saved", "Report", O),
        output("notified", "Notification", O),
    ], [
        e("folder", "read", in_port="folder"), e("only", "read", in_port="names"),
        e("read", "each", out_port="files", in_port="items"),
        e("today", "csv_name", in_port="date"), e("each", "table", out_port="results"),
        e("csv_name", "table", in_port="path"),
        e("each", "by_queue", out_port="results", in_port="rows"), e("by_queue", "queue_lines", in_port="items"),
        e("each", "flagged", out_port="results", in_port="rows"), e("flagged", "flagged_files", out_port="rows",
                                                                    in_port="rows"),
        e("flagged_files", "flagged_lines", out_port="values", in_port="items"),
        e("each", "failed_lines", out_port="errors", in_port="items"),
        e("today", "report_text", in_port="date"), e("queue_lines", "report_text", in_port="queues"),
        e("flagged_lines", "report_text", in_port="flagged"), e("failed_lines", "report_text", in_port="failed"),
        e("today", "report_name", in_port="date"), e("report_text", "report"),
        e("report_name", "report", in_port="path"), e("report", "report_saved", out_port="receipt"),
        e("table", "saved_path", out_port="receipt"), e("saved_path", "notify", in_port="path"),
        e("notify", "notified", out_port="receipt"),
    ])


CORRECTIONS = [
    {"prompt": "Email:\nI was charged twice for order A-1042. Please refund the extra 49.99. - Priya",
     "response": '{"queue": "billing", "priority": 3, "customer": "Priya", "order_id": "A-1042", '
                 '"refund_amount": 49.99, "summary": "Duplicate charge on order A-1042."}'},
    {"prompt": "Email:\nI cannot sign in since this morning and our whole team is blocked. - Marco",
     "response": '{"queue": "access", "priority": 5, "customer": "Marco", "order_id": "", '
                 '"refund_amount": 0, "summary": "Team locked out of sign-in."}'},
    {"prompt": "Email:\nMy parcel for order B-77 has not arrived after two weeks. - Lena",
     "response": '{"queue": "delivery", "priority": 3, "customer": "Lena", "order_id": "B-77", '
                 '"refund_amount": 0, "summary": "Parcel for order B-77 is two weeks late."}'},
]


def learn_from_corrections(model):
    row = {"type": "object", "properties": {"prompt": S, "response": S}, "required": ["prompt", "response"]}
    return graph("Example C · Learn from corrections", [
        n("corrections", "dataset", "dataset-rows", "Corrected triage rows", outputs={"rows": {"type": "array", "items": row}},
          binding={"source": "inline", "rows": CORRECTIONS}),
        n("save", "dataset", "append-rows", "Save to Triage corrections", {"rows": {"type": "array", "items": row}},
          {"receipt": O}, dataset_name="Triage corrections"),
        field("dataset_id", "Dataset id", "dataset_id"),
        n("train", "training", "train-lora", "Train the triage adapter", {"dataset_id": S}, {"receipt": O},
          binding={"model_id": model}, epochs=3, rank=8, adapter_name="Triage adapter"),
        output("result", "Training job", O),
    ], [
        e("corrections", "save", out_port="rows", in_port="rows"), e("save", "dataset_id", out_port="receipt"),
        e("dataset_id", "train", in_port="dataset_id"), e("train", "result", out_port="receipt"),
    ])


TRIAGE_CASES = [
    {"id": "double-charge", "inputs": {"email": {"path": "double-charge.txt", "name": "double-charge.txt",
                                                 "text": "I was charged twice for order A-2201. Please refund one "
                                                         "payment of 30. Thanks, Sam"}},
     "expected": {"triage": {"queue": "billing", "order_id": "A-2201", "refund_amount": 30}}},
    {"id": "locked-out", "inputs": {"email": {"path": "locked-out.txt", "name": "locked-out.txt",
                                              "text": "Nobody on our team can log in and we cannot work. - Ana"}},
     "expected": {"triage": {"queue": "access", "priority": 5}}},
    {"id": "late-parcel", "inputs": {"email": {"path": "late-parcel.txt", "name": "late-parcel.txt",
                                               "text": "Order C-310 still has not arrived. - Joe"}},
     "expected": {"triage": {"queue": "delivery", "order_id": "C-310"}}},
]


# --- Sample files -----------------------------------------------------------------------------------

SAMPLES = {
    "documents/report.md": (
        "# Quarterly support report\n\nTickets rose 12% this quarter, mostly billing questions after the price "
        "change in August. Median first reply time fell from 9 hours to 4 hours once the morning triage started. "
        "Refund requests stayed flat at about 3% of orders. Access problems doubled during the sign-in outage on "
        "September 14 and returned to normal within two days. The team recommends a clearer pricing page, a "
        "status page for outages, and training the triage model on corrected examples every month.\n"),
    "papers/sleep-and-memory.md": (
        "# Sleep and memory consolidation in adults (2021)\n\nMethod: a randomized study of 120 adults who learned "
        "word pairs before either a night of sleep or a night awake.\n\nData: recall scores at 12 and 36 hours.\n\n"
        "Results: the sleep group recalled 21% more pairs at 12 hours, and the gap held at 36 hours.\n\nLimits: "
        "a lab setting and young participants only.\n"),
    "papers/exercise-and-focus.md": (
        "# Short exercise breaks and attention at work (2023)\n\nMethod: a six-week field trial in two offices; "
        "one office took two ten-minute walks a day.\n\nData: self-reported focus and task error rates.\n\n"
        "Results: errors fell 8% in the walking office; reported focus rose.\n\nLimits: no blinding, and only "
        "two sites.\n"),
    "papers/light-and-sleep.md": (
        "# Evening screen light and sleep onset (2019)\n\nMethod: a crossover study of 40 people reading on a "
        "tablet or on paper for an hour before bed.\n\nData: sleep onset time and morning alertness.\n\n"
        "Results: sleep onset was 10 minutes later after the tablet; morning alertness was lower.\n\nLimits: a "
        "small sample over one week.\n"),
    "inbox/001-double-charge.txt": (
        "Hello, I was charged twice for order A-1042 this morning. Please refund the duplicate payment of "
        "49.99. Thanks, Priya\n"),
    "inbox/002-locked-out.txt": (
        "Since the update nobody on our team can sign in. We are completely blocked and losing sales every "
        "hour. Please help urgently. Marco\n"),
    "inbox/003-late-parcel.txt": (
        "Hi, my parcel for order B-77 was due last week and tracking has not changed. Where is it? Lena\n"),
    "inbox/004-big-refund.txt": (
        "The machine we bought (order D-900) arrived broken. I want a full refund of 640 euros. Tom\n"),
    "scripts/notify.sh": (
        "#!/bin/sh\n# Example notification: replace with your own (send a chat message, an email, ...).\n"
        "echo \"Morning inbox finished: $1\"\n"),
}


def write_samples(workspace: Path, only: tuple[str, ...] | None = None) -> None:
    """Sample files under workspace/examples/, each written only when absent. `only` keeps the files whose
    path starts with one of the given folders."""
    root = workspace / "examples"
    for relative, text in SAMPLES.items():
        if only is not None and not relative.startswith(only):
            continue
        path = root / relative
        if path.exists():
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        if relative.endswith(".sh"):
            path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP)


def pick_model(registry) -> str:
    """The smallest ready local text-generation checkpoint, else the default the selftests use."""
    from backend.models.resolution import has_transformer_weights
    from backend.models.trainability import path_trainability

    best = None
    try:
        for record in registry.list_models():
            if record.status != "ready" or not record.path or not os.path.isdir(record.path):
                continue
            if not has_transformer_weights(Path(record.path)):
                continue
            # The same test training uses: Knowledge's embedding model is small and local but cannot write text.
            if not path_trainability(record.path)[0]:
                continue
            size = sum(p.stat().st_size for p in Path(record.path).glob("*.safetensors"))
            if best is None or size < best[0]:
                best = (size, record.id)
    except Exception:  # The registry is optional here; an example still opens with the default id.
        logger.exception("Could not list models for the examples")
    return best[1] if best else DEFAULT_MODEL


_SEEDING = threading.Lock()


def seed(store, registry, workspace: Path) -> list[str]:
    """Save every example not saved before in this data folder; returns the names saved now. One call at a
    time, so two windows connecting at once do not save duplicates."""
    with _SEEDING:
        return _seed(store, registry, workspace)


# Each example's graph from the chosen model and the revisions saved before it (children come first).
_BUILDS = {
    "a-summarize": lambda model, saved: summarize_one_file(model),
    "b-paper": lambda model, saved: read_one_paper(model),
    "b-table": lambda model, saved: literature_table(model, saved["b-paper"]),
    "c-triage": lambda model, saved: triage_one_email(model),
    "c-answer": lambda model, saved: answer_one_email(model),
    "c-rules": lambda model, saved: apply_rules(),
    "c-process": lambda model, saved: process_one_email(saved["c-triage"], saved["c-rules"], saved["c-answer"]),
    "c-morning": lambda model, saved: morning_inbox(saved["c-process"]),
    "c-learn": lambda model, saved: learn_from_corrections(model),
}

def ask_documents(model, documents):
    """One question in, one answer out, from the chosen Knowledge documents only."""
    return graph("Ask my documents", [
        n("question", "input", "input", "Question", outputs={"value": S}),
        n("passages", "knowledge", "search", "Search documents", {"query": S}, {"results": ROWS, "context": S},
          documents=documents),
        n("reply", "model", "generate", "Write the answer", {"question": S, "passages": S}, {"answer": S},
          binding={"model_id": model}, response="text", max_tokens=512, system_prompt=ASK_PROMPT),
        output("answer", "Answer", S),
    ], [
        e("question", "passages", in_port="query"), e("question", "reply", in_port="question"),
        e("passages", "reply", out_port="context", in_port="passages"), e("reply", "answer", out_port="answer"),
    ])


# Project templates: the bundled examples copied into a new project with their sample files. "ask" is not an
# example: it is built from the documents and the model chosen for the project (its "needs").
TEMPLATES = {
    "ask": {"name": "Ask my documents", "keys": ["ask"], "needs": ["documents", "model_id"]},
    "a": {"name": "Summarize one file", "keys": ["a-summarize"], "samples": ("documents/",)},
    "b": {"name": "Literature table", "keys": ["b-paper", "b-table"], "samples": ("papers/",)},
    "c": {"name": "Support inbox triage", "keys": ["c-triage", "c-answer", "c-rules", "c-process", "c-morning",
                                                    "c-learn"], "samples": ("inbox/", "scripts/")},
}


def _seed(store, registry, workspace: Path) -> list[str]:
    model = pick_model(registry)
    done = store.seeded()
    examples = store.builtin_project("examples")
    saved_now = []
    revisions = {}

    for key, build in _BUILDS.items():
        if key in done:
            revision = store.revision(done[key])
            revisions[key] = {"id": done[key], "revision": revision.revision if revision else 1}
            continue
        saved = store.save(Blueprint.model_validate(build(model, revisions)), project_id=examples)
        store.mark_seeded(key, saved.id)
        revisions[key] = {"id": saved.id, "revision": saved.revision}
        saved_now.append(key)
    if "c-triage" in saved_now:
        store.put_cases(revisions["c-triage"]["id"], json.dumps({"cases": TRIAGE_CASES}))
    write_samples(workspace)
    return saved_now


def check_choices(resolver, documents: list[str], model_id: str) -> None:
    """The "ask" template's documents are in Knowledge and its model can write text; else a ValueError."""
    from backend.models.trainability import EMBEDDING_REASON, path_trainability
    from backend.rag import store as knowledge

    library = knowledge.get_rag_store()
    known = {document.id for document in library.list_documents()} if library is not None else set()
    if not known.issuperset(documents):
        raise ValueError("A chosen document is no longer in Knowledge. Choose the documents again.")
    if path_trainability(resolver.model(model_id).path)[1] == EMBEDDING_REASON:
        raise ValueError("That model makes search vectors and cannot write text. Choose another model.")


def create_ask_documents(store, model_id: str, documents: list[str], project_id: str) -> list[str]:
    return [store.save(Blueprint.model_validate(ask_documents(model_id, documents)), project_id=project_id).id]


def create_from_template(store, registry, template: str, project_id: str, folder: Path) -> list[str]:
    """Fresh copies of a template's examples in the project (children pinned to the copies) and their sample
    files in the project folder, under examples/ as the workflows' hints expect. Returns the new ids."""
    spec = TEMPLATES[template]
    model = pick_model(registry)
    revisions, created = {}, []
    for key in spec["keys"]:
        saved = store.save(Blueprint.model_validate(_BUILDS[key](model, revisions)), project_id=project_id)
        revisions[key] = {"id": saved.id, "revision": saved.revision}
        created.append(saved.id)
    if "c-triage" in revisions:
        store.put_cases(revisions["c-triage"]["id"], json.dumps({"cases": TRIAGE_CASES}))
    write_samples(folder, spec["samples"])
    return created
