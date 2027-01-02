"""Plans: a short list of plain steps, and the compiler that turns one into a blueprint.

A plan names what each step does and which earlier steps it needs. Ordinary code makes the nodes and wires, so
whoever writes the plan (a person, rules or a model) never sees a port. The compiler guesses nothing beyond three
fixed rules, and labels what they add:

1. A model step that uses documents gets a search, with the question as its query.
2. That model also receives the question.
3. If exactly one result is left unused, it becomes the Output.

Anything else that is missing or unclear becomes a question, and a plan with questions has no blueprint."""

from __future__ import annotations

from dataclasses import dataclass, field
import re
from typing import Annotated, Literal

from pydantic import Field

from backend.blueprints.examples import e, graph, n, output
from backend.blueprints.graph import graph_for
from backend.blueprints.schemas import Blueprint, Contract, Text

MAX_STEPS = 24
VERBS = ("input", "documents", "search_documents", "model", "output", "unclear")
S = {"type": "string"}
ROWS = {"type": "array", "items": {"type": "object"}}

PLAIN = "Reply in plain text only. Do not return JSON."
PASSAGES_ONLY = ("Use only the passages. If the passages do not contain the answer, reply: "
                 "I could not find that in your documents.")


class PlanStep(Contract):
    use: Literal["input", "documents", "search_documents", "model", "output", "unclear"]
    # The numbers of the earlier steps it needs, counted from 1.
    needs: Annotated[list[int], Field(max_length=MAX_STEPS)] = Field(default_factory=list)
    # input, output: a short name. model: the instruction. unclear: the question for the user.
    text: Annotated[Text, Field(max_length=4000)] = ""


class Plan(Contract):
    steps: list[PlanStep] = Field(min_length=1, max_length=MAX_STEPS)


@dataclass(frozen=True)
class Question:
    step: int | None
    message: str


@dataclass(frozen=True)
class Added:
    """Something Magnite added that the plan did not say: a whole node, or a wire into one."""
    node: str
    reason: str


@dataclass
class Draft:
    blueprint: Blueprint | None = None
    questions: list[Question] = field(default_factory=list)
    added: list[Added] = field(default_factory=list)
    # Node id → the plan step it came from. Nodes Magnite added are not in it.
    steps: dict[str, int] = field(default_factory=dict)


def _title(text: str, fallback: str) -> str:
    line = " ".join(text.split())
    return (line if len(line) <= 60 else line[:57].rstrip() + "...") or fallback


def _port(name: str, taken) -> str:
    """A port name from a step's name; names with no Latin letters become "text"."""
    base = re.sub(r"[^a-z0-9]+", "_", name.lower()).strip("_")[:40].rstrip("_")
    if not re.match(r"[a-z]", base):
        base = "text"
    port, number = base, 2
    while port in taken:
        port, number = f"{base}_{number}", number + 1
    return port


class _Compiler:
    def __init__(self, plan: Plan, model_id: str, documents: list[str]):
        self.steps = dict(enumerate(plan.steps, 1))
        self.model_id = model_id
        self.documents = documents
        self.draft = Draft()
        self.nodes: list[dict] = []
        self.edges: list[dict] = []
        self.values: dict[int, tuple[str, str]] = {}   # step → the node and port that carry its value
        self.searches: dict[tuple[str, str], str] = {}  # the query's node and port → the search node
        self.queries: dict[str, tuple[str, str]] = {}   # the search node → its query's node and port
        self.used: set[int] = set()
        self.shown: dict[int, int] = {}   # an output step → the one step whose result it shows

    def numbers(self, use: str) -> list[int]:
        return [number for number, step in self.steps.items() if step.use == use]

    def ask(self, step: int | None, message: str) -> None:
        if step is None or step not in [question.step for question in self.draft.questions]:
            self.draft.questions.append(Question(step, message))

    def add_node(self, node: dict, step: int | None, reason: str = "") -> None:
        self.nodes.append(node)
        if step is not None:
            self.draft.steps[node["id"]] = step
        else:
            self.draft.added.append(Added(node["id"], reason))

    def add_search(self, query: tuple[str, str], step: int | None, name: str, owner: int) -> str:
        """The search for this query, made once however many steps need it."""
        if query not in self.searches:
            node_id = f"step{step}" if step is not None else f"search{owner}"
            self.add_node(n(node_id, "knowledge", "search", name, {"query": S}, {"results": ROWS, "context": S},
                            documents=self.documents), step,
                          "Added by Magnite: finds the parts of your documents this question is about")
            self.edges.append(e(query[0], node_id, out_port=query[1], in_port="query"))
            self.searches[query] = node_id
            self.queries[node_id] = query
        return self.searches[query]

    def question_for(self, number: int, needs: list[int]) -> int | None:
        """The one Input a step's search asks about: among the steps it needs, else the plan's only Input."""
        named = [need for need in needs if self.steps[need].use == "input"]
        if not named:
            named = [item for item in self.numbers("input") if item < number]
        if len(named) == 1:
            return named[0]
        self.ask(number, "Which step is the question to look up in your documents?" if named else
                 "Search finds only the parts of a document that match a question. What question should it look up?")
        return None

    def input(self, number: int, step: PlanStep, needs: list[int]) -> None:
        node_id = f"step{number}"
        self.add_node(n(node_id, "input", "input", _title(step.text, "Input"), outputs={"value": S}), number)
        self.values[number] = (node_id, "value")

    def search_documents(self, number: int, step: PlanStep, needs: list[int]) -> None:
        asked = [need for need in needs if self.steps[need].use != "documents"]
        if not asked:
            question = self.question_for(number, [])
            if question is None:
                return
            asked = [question]
        if len(asked) > 1 or self.steps[asked[0]].use == "search_documents":
            self.ask(number, "Which step is the question to look up in your documents?")
            return
        self.used.add(asked[0])
        if asked[0] not in self.values:
            return
        found = self.add_search(self.values[asked[0]], number, _title(step.text, "Search documents"), number)
        self.values[number] = (found, "context")

    def model(self, number: int, step: PlanStep, needs: list[int]) -> None:
        if not step.text.strip():
            self.ask(number, "What should this step do?")
            return
        if not needs:
            self.ask(number, "What should this step work on?")
            return
        sources = {need: self.values[need] for need in needs if need in self.values}
        passages = [need for need in sources if self.steps[need].use == "search_documents"]
        searches = {sources[need][0] for need in passages}
        if not passages and any(self.steps[need].use == "documents" for need in needs):
            question = self.question_for(number, needs)
            if question is None or question not in self.values:
                return
            self.used.add(question)
            searches = {self.add_search(self.values[question], None, "Search documents", number)}
        self.used.update(needs)
        self.used.update(self.draft.steps[search] for search in searches if search in self.draft.steps)
        node_id = f"step{number}"
        inputs: dict[str, dict] = {}
        wires: list[dict] = []

        def connect(source: tuple[str, str], name: str) -> None:
            port = _port(name, inputs)
            inputs[port] = S
            wires.append(e(source[0], node_id, out_port=source[1], in_port=port))

        given = [source for need, source in sources.items() if need not in passages]
        missing = [self.queries[search] for search in sorted(searches) if self.queries[search] not in given]
        names = {node["id"]: node["name"] for node in self.nodes}
        for source in dict.fromkeys([*missing, *given]):
            asked = any(self.queries[search] == source for search in searches)
            kind = next(node["kind"] for node in self.nodes if node["id"] == source[0])
            connect(source, "question" if asked else names[source[0]] if kind == "input" else "text")
        for search in sorted(searches):
            connect((search, "context"), "passages")
        prompt = [step.text.strip(), *([PASSAGES_ONLY] if searches else []), PLAIN]
        self.add_node(n(node_id, "model", "generate", _title(step.text, "Write the answer"), inputs, {"answer": S},
                        binding={"model_id": self.model_id}, response="text", max_tokens=512,
                        system_prompt="\n\n".join(prompt)), number)
        if missing and passages:
            self.draft.added.append(Added(node_id, "Added by Magnite: this step also receives the question"))
        self.edges.extend(wires)
        self.values[number] = (node_id, "answer")

    def output(self, number: int, step: PlanStep, needs: list[int]) -> None:
        if any(self.steps[need].use == "documents" for need in needs):
            self.ask(number, "A whole document cannot be shown as the result. Which step's result should be shown?")
            return
        if needs and all(self.steps[need].use == "input" for need in needs):
            self.ask(number, "This would only show what you typed. What should happen to it first?")
            return
        self.used.update(needs)
        if len(needs) == 1:
            self.shown[number] = needs[0]
        for index, need in enumerate(needs):
            if need in self.values:
                self.show(need, f"step{number}" + (f"-{index + 1}" if index else ""), step, number)

    def show(self, result: int, node_id: str, step: PlanStep | None, number: int | None) -> None:
        source, port = self.values[result]
        self.add_node(output(node_id, _title(step.text if step else "", "Result"), S), number,
                      "Added by Magnite: shows the result")
        self.edges.append(e(source, node_id, out_port=port))
        self.used.add(result)

    def finish(self) -> None:
        """Rule 3, then everything that leads nowhere."""
        # Two steps can share one search, so look at nodes: a result counts once, and as used if either is.
        used = {self.values[number] for number in self.used if number in self.values}
        unused = list({value: number for number, value in self.values.items()
                       if value not in used and self.steps[number].use in ("model", "search_documents")}.values())
        waiting = [number for number in self.numbers("output") if not self.steps[number].needs]
        if len(unused) == 1 and len(waiting) <= 1:
            if waiting:
                self.show(unused[0], f"step{waiting[0]}", self.steps[waiting[0]], waiting[0])
            else:
                self.show(unused[0], "result", None, None)
        elif waiting:
            for number in waiting:
                self.ask(number, "Which step's result should be shown here?")
        elif unused:
            steps = ", ".join(str(number) for number in unused)
            self.ask(None, f"The results of steps {steps} are not used. Which should be shown?")
        for number in self.numbers("input"):
            if number not in self.used:
                name = _title(self.steps[number].text, "")
                self.ask(number, f"No other step uses this{f' ({name})' if name else ''}. What is it for?")
        for number in self.numbers("documents"):
            if number not in self.used and not self.searches:
                self.ask(number, "No other step uses your documents. Which step should read them?")

    def run(self) -> Draft:
        for number, step in self.steps.items():
            if step.use == "unclear":
                self.ask(number, step.text.strip() or "This step is not clear. What should happen here?")
                continue
            # An Input and the documents start from the user, so they need no other step.
            needs = [] if step.use in ("input", "documents") else list(dict.fromkeys(step.needs))
            wrong = [need for need in needs if not 1 <= need < number]
            if wrong:
                self.ask(number, f"This step uses step {wrong[0]}, which does not come before it. "
                                 "Which earlier step should it use?")
                continue
            if step.use == "documents":
                continue
            # Needing a step that shows a result means needing that result.
            needs = list(dict.fromkeys(self.shown.get(need, need) for need in needs))
            if any(self.steps[need].use == "output" for need in needs):
                self.ask(number, "Which step's result should this step use?")
                continue
            getattr(self, step.use)(number, step, needs)
        if not self.draft.questions:   # After a question, later steps are often unused only because of it.
            self.finish()
        if self.searches and not self.documents:
            self.ask(None, "Choose the documents to search.")
        if self.draft.questions:
            return Draft(questions=self.draft.questions)
        self.draft.blueprint = Blueprint.model_validate(graph("Untitled blueprint", self.nodes, self.edges))
        graph_for(self.draft.blueprint)   # Raises on a compiler mistake, never on what the plan says.
        return self.draft


def compile_plan(plan: Plan, *, model_id: str, documents: list[str] = ()) -> Draft:
    """The blueprint for a plan, or the questions that must be answered first. Searches read only `documents`."""
    return _Compiler(plan, model_id, list(documents)).run()
