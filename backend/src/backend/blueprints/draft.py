"""Turn a person's words into a plan (see plan.py), three ways: one model call, one call per step, or keyword
rules with no model. Used by the trial in backend/tests/live_text_to_blueprint.py; no route or screen uses it."""

from __future__ import annotations

import json
import re

from pydantic import ValidationError

from backend.blueprints.plan import MAX_STEPS, VERBS, Plan
from backend.blueprints.schemas import Bindings, ModelNode, ModelSnapshot, Problems

MAX_TOKENS = 512


class DraftFailed(ValueError):
    """No usable plan came back. The person sees this; nothing was guessed."""


# ---- splitting ----

_NUMBERED = re.compile(r"(?:(?<=\s)|^)(\d{1,2})[.)]\s+")
_BULLET = re.compile(r"^\s*(?:[-*•]|\d{1,2}[.)])\s+")
_SENTENCE_END = re.compile(r"(?<=[.!?।])\s+")


def split_steps(text: str) -> list[str]:
    """The person's own steps: numbered items (even on one line), else lines, else sentences."""
    marks = []
    for mark in _NUMBERED.finditer(text):
        if int(mark[1]) == len(marks) + 1:
            marks.append(mark)
    if len(marks) > 1 and not text[:marks[0].start()].strip():
        ends = [mark.start() for mark in marks[1:]] + [len(text)]
        parts = [text[mark.end():end] for mark, end in zip(marks, ends)]
    else:
        lines = [_BULLET.sub("", line) for line in text.splitlines() if line.strip()]
        parts = lines if len(lines) > 1 else _SENTENCE_END.split(" ".join(lines))
    return [" ".join(part.split()) for part in parts if part.strip()]


# ---- with a model ----

GUIDE = """You turn a person's words into a plan: a list of small steps.

Each step has:
- "use": what kind of step it is
- "needs": the numbers of the earlier steps whose result it uses
- "text": a short name, or for "model" the instruction to follow

Kinds of step:
- "input": the person types or pastes something: a question, a text, a topic. It needs nothing.
- "documents": the person's own PDF, notes, files, book or manual. It needs nothing.
- "search_documents": finds the parts of the documents that match an input.
- "model": writes something: answers, shortens, translates, rewrites, explains, lists.
- "output": shows a result to the person.
- "unclear": you cannot tell what the person wants, or it cannot be done with these steps. Use it for: doing \
something to every file in a folder, reading a whole document from start to end, sending, saving, renaming, buying.

Rules:
- An answer from documents is a "model" step that needs both the "documents" and the "input" question.
- Use "unclear" instead of guessing. Its text is a question to the person.
- Do not add anything the person did not ask for."""

_EXAMPLES = [
    (["Take a song title from the user", "Write a short story about it", "Show the story"],
     [("input", [], "Song title"), ("model", [1], "Write a short story about this song title"),
      ("output", [2], "Story")]),
    (["My cookbook is a PDF.", "I ask something.", "It replies."],
     [("documents", [], "Cookbook"), ("input", [], "Question"), ("model", [1, 2], "Answer the question"),
      ("output", [3], "Reply")]),
    (["Take a word", "Look for it in my diary", "Show what was found"],
     [("input", [], "Word"), ("search_documents", [1], "Look for the word in the diary"),
      ("output", [2], "What was found")]),
    (["i put in a job ad and my skills and it writes the application, then makes it less formal"],
     [("input", [], "Job ad"), ("input", [], "Skills"),
      ("model", [1, 2], "Write a job application for this job ad using these skills"),
      ("model", [3], "Make it less formal"), ("output", [4], "Application")]),
    (["want to drop in a joke and get told if its funny"],
     [("input", [], "Joke"), ("model", [1], "Say whether this joke is funny"), ("output", [2], "Verdict")]),
    (["Take a folder of pictures", "Make each picture smaller", "Show the pictures"],
     [("unclear", [], "I cannot repeat a step for every file. Which one thing should I work on?")]),
    (["Read the complete law from start to end", "Count the chapters"],
     [("unclear", [], "I can only find parts of a document, not read all of it. What should I look for?")]),
    (["Order a pizza for me."],
     [("unclear", [], "I cannot buy or send things. What should I write or look up instead?")]),
    (["Sort out my computer."],
     [("unclear", [], "What exactly should be done, and with what?")]),
]


def _numbered(parts) -> str:
    return "\n".join(f"{number}. {part}" for number, part in enumerate(parts, 1))


def _steps_json(steps) -> str:
    return json.dumps({"steps": [{"use": use, "needs": needs, "text": text} for use, needs, text in steps]},
                      ensure_ascii=False)


WHOLE_PROMPT = GUIDE + "\n\nExamples:\n\n" + "\n\n".join(
    f"Words:\n{_numbered(words)}\nPlan: {_steps_json(steps)}" for words, steps in _EXAMPLES)

_STEP_EXAMPLES = [
    (_EXAMPLES[1][0], [], 1, _EXAMPLES[1][1][:1]),
    (_EXAMPLES[1][0], _EXAMPLES[1][1][:1], 2, _EXAMPLES[1][1][1:2]),
    (_EXAMPLES[1][0], _EXAMPLES[1][1][:2], 3, _EXAMPLES[1][1][2:]),
    (_EXAMPLES[0][0], _EXAMPLES[0][1][:1], 2, _EXAMPLES[0][1][1:2]),
    (_EXAMPLES[2][0], _EXAMPLES[2][1][:1], 2, _EXAMPLES[2][1][1:2]),
    (_EXAMPLES[2][0], _EXAMPLES[2][1][:2], 3, _EXAMPLES[2][1][2:]),
    *((words, [], 1, steps) for words, steps in (_EXAMPLES[3], _EXAMPLES[4], _EXAMPLES[5], _EXAMPLES[7])),
]


def _plan_so_far(steps) -> str:
    return "\n".join(f"{number}. {use} {text!r}" + (f" (needs {', '.join(map(str, needs))})" if needs else "")
                     for number, (use, needs, text) in enumerate(steps, 1)) or "(nothing yet)"


def _step_question(parts, steps, number: int) -> str:
    return (f"Words:\n{_numbered(parts)}\n\nPlan so far:\n{_plan_so_far(steps)}\n\n"
            f"Write only the new steps for sentence {number}: {parts[number - 1]}")


STEP_PROMPT = (GUIDE + "\n\nYou get one sentence at a time. Write only the steps that sentence adds, usually one. "
               "Write an empty list if it adds nothing.\n\nExamples:\n\n"
               + "\n\n".join(f"{_step_question(words, before, number)}\nNew steps: {_steps_json(steps)}"
                             for words, before, number, steps in _STEP_EXAMPLES))


def step_schema(last: int) -> dict:
    """The only answers a model can give: known verbs, and needs that are step numbers up to `last`."""
    step = {"type": "object", "additionalProperties": False, "required": ["use", "needs", "text"], "properties": {
        "use": {"type": "string", "enum": list(VERBS)},
        "needs": {"type": "array", "items": {"type": "integer", "enum": list(range(1, max(last, 1) + 1))}},
        "text": {"type": "string"}}}
    return {"type": "object", "additionalProperties": False, "required": ["steps"],
            "properties": {"steps": {"type": "array", "items": step}}}


def _ask(session, model: ModelSnapshot, prompt: str, question: str, last: int, stop) -> list[dict]:
    node = ModelNode(id="plan", kind="model", operation="generate", inputs={"words": {"type": "string"}},
                     outputs={"plan": {"type": "object"}}, binding={"model_id": "local:planner"},
                     system_prompt=prompt, max_tokens=MAX_TOKENS)
    try:
        answer = session.generate(node, {"words": question}, Bindings(models={"plan": model}), stop,
                                  schema=step_schema(last))
    except Problems as exc:
        if exc.issues[0].code == "invalid_model_output":
            raise DraftFailed("The model did not finish its plan") from exc
        raise   # Memory and loading problems are not the plan's fault.
    return answer["plan"]["steps"] if answer else []


def _checked(steps: list[dict]) -> Plan:
    try:
        return Plan.model_validate({"steps": steps})
    except ValidationError as exc:
        raise DraftFailed("The model's plan has no steps" if not steps else
                          f"The model's plan cannot be used: {exc.errors()[0]['msg']}") from exc


def _parts(text: str) -> list[str]:
    parts = split_steps(text)
    if not parts:
        raise DraftFailed("Write at least one step")
    if len(parts) > MAX_STEPS:
        raise DraftFailed(f"Write at most {MAX_STEPS} steps")
    return parts


def plan_whole(text: str, session, model: ModelSnapshot, stop) -> Plan:
    """One model call for all the steps."""
    parts = _parts(text)
    return _checked(_ask(session, model, WHOLE_PROMPT, f"Words:\n{_numbered(parts)}", min(MAX_STEPS, len(parts) + 4),
                         stop))


def plan_by_step(text: str, session, model: ModelSnapshot, stop) -> Plan:
    """One model call per sentence, each seeing the plan so far."""
    parts = _parts(text)
    steps: list[dict] = []
    for number in range(1, len(parts) + 1):
        before = [(item["use"], item["needs"], item["text"]) for item in steps]
        steps += _ask(session, model, STEP_PROMPT, _step_question(parts, before, number),
                      min(MAX_STEPS, len(steps) + 4), stop)
        if len(steps) > MAX_STEPS:
            break
    return _checked(steps)


# ---- with keyword rules ----

def _words(*patterns: str) -> re.Pattern:
    return re.compile(r"\b(?:" + "|".join(patterns) + r")\b", re.IGNORECASE)


_DOCUMENTS = _words(r"pdfs?", r"documents?", r"docs?", "notes", r"files?", "manual", "handbook", "book", "lease",
                    "contract", "report")
_REPEAT = _words("every", "each", "all (?:the|my|of)", r"folders?", r"loads of files")
_WHOLE = _words("whole", "entire", "everything", "full")
_ACTION = _words(r"(?:e-?)?mails? (?:it|this|that)", r"sends?", r"posts?", r"uploads?", r"deletes?", r"renames?",
                 r"buys?", r"saves?", r"prints?", r"calls?", r"fix (?:it|everything)", r"runs?")
_ASK = _words(r"asks?", r"questions?", r"want to know")
_GIVE = _words("i (?:type|paste|write|give|say|enter|put)", r"takes? (?:a|an|the|my|some)", r"types?", r"pastes?",
               r"enters?")
_FIND = _words(r"finds?", r"search(?:es)?", r"looks?", r"checks?", "matching")
_WRITE = _words(r"answers?", r"repl(?:y|ies)", r"responds?", r"tells?", r"explains?", r"summari[sz]es?", "summary",
                "shorter", "short", r"translates?", r"rewrites?", r"re-?writes?", r"writes?", r"lists?", r"makes?",
                r"changes?", r"turns?", "gives? me", r"puts?", "convert")
_SHOW = re.compile(r"^(?:and |then )?(?:shows?|displays?|prints? out)\b", re.IGNORECASE)
_THEN = re.compile(r"\s*(?:->|→|;|,? (?:and )?then |, )\s*", re.IGNORECASE)


def plan_by_rules(text: str) -> Plan:
    """A plan from keywords alone. Each step works on the result just before it."""
    steps: list[dict] = []
    documents = None      # the number of the documents step
    results: list[int] = []   # what the next step works on

    def add(use: str, needs=(), words: str = "") -> int:
        steps.append({"use": use, "needs": list(needs), "text": words})
        return len(steps)

    for part in _parts(text):
        for clause in filter(None, (piece.strip(" .") for piece in _THEN.split(part))):
            about_documents = bool(_DOCUMENTS.search(clause))
            if (_REPEAT.search(clause) and about_documents or _WHOLE.search(clause) or _ACTION.search(clause)
                    or _words(r"folders?").search(clause)):
                add("unclear", (), f"I cannot tell how to do this: {clause}")
                continue
            if _SHOW.search(clause) and results and not (_FIND.search(clause) or "where" in clause.lower()):
                add("output", results[-1:], clause)
                continue
            asks, gives = bool(_ASK.search(clause)), bool(_GIVE.search(clause))
            finds = about_documents and bool(_FIND.search(clause))
            writes = bool(_WRITE.search(clause)) and not gives
            if about_documents and documents is None and not gives:
                documents = add("documents", (), clause)
            if (asks or gives) and not finds:
                number = add("input", (), "Question" if asks else clause)
                inputs = [item for item in results if steps[item - 1]["use"] == "input"]
                results = [*inputs, number]
            elif finds or (_SHOW.search(clause) and about_documents):
                if not results:
                    results = [add("input", (), "Question")]
                if not writes:
                    results = [add("search_documents", results[-1:], clause)]
            if writes:
                from_documents = documents is not None and not any(
                    steps[item - 1]["use"] in ("model", "search_documents") for item in results)
                results = [add("model", [*([documents] if from_documents else []), *results], clause)]
            elif not (asks or gives or finds or about_documents):
                add("unclear", (), f"What should happen here: {clause}?")
    if len(steps) > MAX_STEPS:
        raise DraftFailed(f"Write at most {MAX_STEPS} steps")
    return _checked(steps)
