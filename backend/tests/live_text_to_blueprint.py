"""Trial: can a local model turn a person's words into a blueprint? Scores three ways against the same wordings.

From the repository folder, with the backend installed (pip install -e "backend[ml]"):

    macOS, Linux:          .venv/bin/python backend/tests/live_text_to_blueprint.py
    Windows (PowerShell):  .venv\\Scripts\\python backend\\tests\\live_text_to_blueprint.py

It uses Qwen3-0.6B unless told otherwise, and never downloads anything without --download. For a larger model:

    --model Qwen/Qwen3-1.7B --download                                 Transformers: about 4 GB of graphics memory
    --model unsloth/Qwen3-4B-GGUF:Qwen3-4B-Q4_K_M.gguf --download      GGUF: about 3 GB, needs llama-cpp-python
    --model C:\\models\\some-model.gguf                                  a file or a model folder you already have

There are two sets of wordings to score: the usual one, and --set fresh, written after the rules and the prompt were
finished. Run both; add --no-run to only make the blueprints, which takes about half the time.

Results go to magnite-text-to-blueprint/<model> in your home folder: report.md to read, results.jsonl with every
plan. A run that stops (or is refused for low memory) carries on where it was: start it again. Only one model is
loaded at a time, under the memory guard. Not part of test discovery."""

from __future__ import annotations

import argparse
from contextlib import suppress
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory
from threading import Event
import time

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "src"))

CASES = HERE / "text_to_blueprint_cases.json"
STYLES = ("clear", "beginner", "messy")
SETS = ("practice", "test", "fresh")
METHODS = {"rules": "Keyword rules, no model", "whole": "One model call", "each": "One call per step"}
REFUSED = 75   # the worker stopped because memory was short; nothing was scored
MB = 1024 * 1024

# What is in Knowledge for the trial. Only the first is chosen; the second must never be read.
CHOSEN, OTHER = "contract.pdf", "office-party.pdf"
DOCUMENTS = {
    CHOSEN: ["The monthly rent is 1,200 euros, paid on the first day of each month. The deposit is two months' rent.",
             "Either side can end this contract by giving 60 days' written notice.",
             "The landlord pays for repairs to the heating, the roof and the water pipes. The tenant pays for small "
             "repairs under 50 euros.",
             "Pets are allowed if the tenant tells the landlord first. Smoking is not allowed indoors."],
    OTHER: ["The office party is on 12 December. Rent a costume for 1,500 euros at most.",
            "Pets, questions about notice and repairs: ask the party team."],
}


# ---- judging ----

def shapes(blueprint) -> list[str]:
    """What each Output shows, written as what feeds it: model(input1, search(input1))."""
    nodes = {node.id: node for node in blueprint.nodes}
    inputs = {node.id: f"input{number}" for number, node in
              enumerate((node for node in blueprint.nodes if node.kind == "input"), 1)}

    def show(node_id: str) -> str:
        if node_id in inputs:
            return inputs[node_id]
        feeds = sorted(show(edge.source.node) for edge in blueprint.edges if edge.target.node == node_id)
        if nodes[node_id].kind == "output":
            return feeds[0]
        return {"knowledge": "search"}.get(nodes[node_id].kind, nodes[node_id].kind) + f"({', '.join(feeds)})"

    return sorted(show(node.id) for node in blueprint.nodes if node.kind == "output")


def judge(case: dict, plan, draft) -> tuple[str, str]:
    """(result, why). Results: right, asked (when it should), needless question, no plan, silently wrong."""
    if draft is None:
        return "no plan", "No usable plan"
    if draft.blueprint is None:
        asked = " / ".join(question.message for question in draft.questions)
        return ("asked" if case.get("asks") else "needless question"), asked
    if case.get("asks"):
        return "silently wrong", f"Built {' + '.join(shapes(draft.blueprint))} instead of asking"
    found = shapes(draft.blueprint)
    if found not in [sorted(wanted) for wanted in case["builds"]]:
        return "silently wrong", f"Built {' + '.join(found)}, expected {' + '.join(case['builds'][0])}"
    told = "\n".join(step.text for step in plan.steps if step.use == "model")
    missing = [pattern for pattern in case["says"] if not re.search(pattern, told, re.IGNORECASE)]
    if missing:
        return "silently wrong", f"No model step says {' or '.join(missing)}: {told!r}"
    return "right", ""


# ---- the worker: one process, one model ----

class Refused(RuntimeError):
    """Not enough memory now. Try again later; this says nothing about the model's answers."""


def memory_problem(message: str) -> bool:
    return bool(re.search(r"MiB is (needed|available)|out of memory|not enough free memory|failed to allocate",
                          message, re.IGNORECASE))


def find_model(name: str, download: bool):
    """A ModelSnapshot for a folder, a .gguf file, a Hub name, or a Hub name and file (owner/repo:file.gguf)."""
    from backend.blueprints.schemas import ModelSnapshot

    path = Path(name).expanduser()
    if not path.exists():
        from huggingface_hub import hf_hub_download, snapshot_download

        repo, _, file = name.partition(":")
        try:
            path = Path(hf_hub_download(repo, file, local_files_only=not download) if file else snapshot_download(
                repo, local_files_only=not download,
                allow_patterns=["*.safetensors", "*.json", "*.txt", "*.model", "*.jinja"]))
        except Exception as exc:
            raise SystemExit(f"Cannot open {name}: {type(exc).__name__}. Add --download to fetch it, or give a "
                             "folder or .gguf file you already have.") from exc
    kind = "gguf" if path.suffix.lower() == ".gguf" else "transformers"
    return ModelSnapshot(id="local:trial", ref=name, path=str(path.resolve() if kind == "transformers" else path),
                         format=kind)


def code_version(cases: str) -> str:
    """Scores from before a change to the prompt, the rules, the compiler or these wordings are not reused."""
    digest = hashlib.sha256(json.dumps(json.loads(CASES.read_text(encoding="utf-8"))[cases], sort_keys=True).encode())
    for name in ("plan.py", "draft.py", "constrain.py"):
        digest.update((HERE.parent / "src/backend/blueprints" / name).read_bytes().replace(b"\r\n", b"\n"))
    return digest.hexdigest()[:12]


def search_file(out: Path) -> Path:
    """Made again when the wordings or the documents change, so every sample question has its vector."""
    content = CASES.read_bytes().replace(b"\r\n", b"\n") + json.dumps(DOCUMENTS).encode()
    return out / f"search-{hashlib.sha256(content).hexdigest()[:12]}.npz"


def read_results(out: Path, cases: str) -> dict:
    found, version = {}, code_version(cases)
    with suppress(FileNotFoundError):
        for line in (out / "results.jsonl").read_text(encoding="utf-8").splitlines():
            with suppress(ValueError):   # A line cut off when the computer stopped is scored again.
                record = json.loads(line)
                if record["version"] == version and record["key"].startswith(cases + "/"):
                    found[record["key"]] = record
    return found


def work_list(options) -> list[tuple[dict, str, str]]:
    cases = json.loads(CASES.read_text(encoding="utf-8"))[options.set]
    return [(case, style, method) for method in options.methods for case in cases for style in options.styles]


def embed_worker(options, out: Path) -> None:
    """Embed the sample documents and questions alone, so the trial never holds two models."""
    import numpy as np

    from backend.rag import embeddings
    from backend.rag.schemas import RagConfig

    cases = json.loads(CASES.read_text(encoding="utf-8"))
    questions = sorted({text for kind in SETS for case in cases[kind] for text in case.get("inputs", [])})
    model = RagConfig().model
    try:
        vectors = {f"doc:{name}": embeddings.embed_documents(chunks, model) for name, chunks in DOCUMENTS.items()}
        vectors["questions"] = np.stack([np.asarray(embeddings.embed_query(text, model)).reshape(-1) for text in questions])
    except Exception as exc:
        raise (Refused if memory_problem(str(exc)) else RuntimeError)(str(exc)) from exc
    np.savez(search_file(out), names=np.array(questions), **vectors)


def prepare_search(out: Path, home: str):
    """A Knowledge library with both documents. Returns the chosen document's id."""
    import numpy as np

    from backend.rag import embeddings
    from backend.rag.schemas import RagConfig
    from backend.rag.store import RagStore, set_rag_store

    saved = np.load(search_file(out))
    known = dict(zip(saved["names"].tolist(), saved["questions"]))
    store, model = RagStore(home), RagConfig().model
    store.set_config(RagConfig(model=model))   # Not the larger search model a new library may prefer here.
    ids = {name: store.add_document(name, "pdf", name, model, chunks, saved[f"doc:{name}"], 1.0, 512, 64).id
           for name, chunks in DOCUMENTS.items()}
    set_rag_store(store)
    # A text that was not embedded in advance (a model wrote the query) is matched by its words only.
    embeddings.embed_query = lambda text, *_args: known.get(text, np.zeros_like(saved["questions"][0]))
    embeddings.is_available = lambda: True
    return ids[CHOSEN]


def run_blueprint(blueprint, case: dict, session, model, stop, chosen: str) -> dict:
    """Run it through the real engine with the case's inputs. Nothing is repaired first."""
    from backend.blueprints.execute import ExecutionContext, run_subgraph
    from backend.blueprints.schemas import Bindings, ChildSnapshot, Problems, RunRequest

    bindings = Bindings(models={node.id: model for node in blueprint.nodes if node.kind == "model"})
    typed = case["inputs"]
    names = [node.id for node in blueprint.nodes if node.kind == "input"]
    inputs = {name: typed[min(number, len(typed) - 1)] for number, name in enumerate(names)}

    def refuse(*_args, **_options):
        raise ValueError("The trial approves nothing")

    context = ExecutionContext(request=RunRequest(mode="local"), bindings=bindings, children={}, session=session,
                               stop=stop, approve=refuse)
    started = time.monotonic()
    try:
        outputs, steps = run_subgraph(ChildSnapshot(blueprint_id="trial", revision=1, blueprint=blueprint,
                                                    bindings=bindings), inputs, context, owner="trial")
    except Problems as exc:
        if memory_problem(exc.issues[0].message):
            raise Refused(exc.issues[0].message) from exc
        return {"ran": False, "error": exc.issues[0].message}
    read = {row["document_id"] for step in steps for row in step.outputs.get("results", [])}
    shown = [str(value) for value in outputs.values()]
    return {"ran": bool(shown) and all(value.strip() for value in shown), "shown": shown,
            "read_other_documents": bool(read - {chosen}), "seconds": round(time.monotonic() - started, 2),
            "answer_ok": bool(re.search(case["finds"], "\n".join(shown))) if "finds" in case else None}


def model_worker(options, out: Path) -> None:
    from backend.blueprints import draft as drafting
    from backend.blueprints.plan import compile_plan
    from backend.blueprints.runtime import BlueprintSession, check_gguf, graphics_memory
    from backend.blueprints.schemas import ModelNode, Problems
    from backend.rag.memguard import (
        MemoryGuard, MemoryLimits, available_memory_mb, limits_from_env, release_accelerator_memory, total_memory_mb,
    )

    done = read_results(out, options.set)
    version = code_version(options.set)
    todo = [item for item in work_list(options) if f"{options.set}/{item[2]}/{item[0]['id']}/{item[1]}" not in done]
    needs_model = not options.no_run or any(method != "rules" for _case, _style, method in todo)
    if not todo:
        return
    model = find_model(options.model, options.download) if needs_model else None
    chosen = prepare_search(out, os.environ["MAGNITE_HOME"]) if not options.no_run else CHOSEN
    session, stop, trips = BlueprintSession(), Event(), []
    base = limits_from_env()
    # A chat model needs more room than the guard's usual limit, which is meant for embedding models.
    limits = base if "MAGNITE_RAG_MAX_MB" in os.environ else MemoryLimits(
        max(base.max_footprint_mb, int(total_memory_mb() * 0.55)), base.min_available_mb, base.max_swap_growth_mb)
    guard = MemoryGuard(limits)

    def tripped(exc):
        trips.append(str(exc))
        stop.set()

    def check():
        if stop.is_set():
            raise Refused(trips[0] if trips else "Stopped")

    class Session:
        """The run's model session, giving cached graphics memory back after every answer."""

        def generate(self, *args, **options):
            try:
                return session.generate(*args, **options)
            finally:
                release_accelerator_memory()

    released = Session()
    run_cache = {}
    for record in done.values():
        if record.get("run") is not None:
            run_cache[record["case"], json.dumps(record["blueprint"], sort_keys=True)] = record["run"]
    try:
        with guard.watch(tripped, interval=1.0), (out / "results.jsonl").open("a", encoding="utf-8") as results:
            load_seconds = None
            if model is not None:
                hello = ModelNode(id="hello", kind="model", operation="generate", inputs={"text": {"type": "string"}},
                                  outputs={"text": {"type": "string"}}, binding={"model_id": "local:trial"},
                                  response="text", max_tokens=4, system_prompt="")
                from backend.blueprints.schemas import Bindings

                if model.format == "gguf":
                    try:
                        check_gguf(hello, model, None, int(available_memory_mb() * MB) + graphics_memory())
                    except ValueError as exc:
                        raise Refused(str(exc)) from exc
                started = time.monotonic()
                try:
                    session.generate(hello, {"text": "Hello"}, Bindings(models={"hello": model}), stop)
                except Problems as exc:
                    # Whatever it said to "Hello" does not matter; that it loaded does.
                    if exc.issues[0].code != "invalid_model_output":
                        raise (Refused if memory_problem(exc.issues[0].message) else RuntimeError)(
                            exc.issues[0].message) from exc
                check()
                load_seconds = round(time.monotonic() - started, 1)
            for number, (case, style, method) in enumerate(todo, 1):
                words = case[style]
                plan = draft = error = None
                started = time.monotonic()
                try:
                    plan = (drafting.plan_by_rules(words) if method == "rules" else
                            {"whole": drafting.plan_whole, "each": drafting.plan_by_step}[method](
                                words, released, model, stop))
                    draft = compile_plan(plan, model_id="local:trial", documents=[chosen])
                except drafting.DraftFailed as exc:
                    error = str(exc)
                except Problems as exc:
                    if memory_problem(exc.issues[0].message):
                        raise Refused(exc.issues[0].message) from exc
                    error = exc.issues[0].message
                check()   # A stopped answer is not an answer: it is asked again after the restart.
                seconds = round(time.monotonic() - started, 2)
                result, why = judge(case, plan, draft)
                blueprint = draft.blueprint.model_dump(mode="json", exclude_none=True) if draft and draft.blueprint else None
                run = None
                if blueprint is not None and "inputs" in case and not options.no_run:
                    # Document ids are new on every start, so the same blueprint is recognised without them.
                    for node in blueprint["nodes"]:
                        node.pop("documents", None)
                    cache = case["id"], json.dumps(blueprint, sort_keys=True)
                    if cache not in run_cache:
                        run_cache[cache] = run_blueprint(draft.blueprint, case, released, model, stop, chosen)
                        check()
                    run = run_cache[cache]
                record = {"key": f"{options.set}/{method}/{case['id']}/{style}", "version": version,
                          "method": method, "case": case["id"], "style": style, "words": words, "result": result,
                          "why": error or why, "seconds": seconds, "load_seconds": load_seconds,
                          "plan": plan.model_dump() if plan else None, "blueprint": blueprint, "run": run}
                guard.check()
                record["peak_mb"] = round(guard.peak_footprint_mb)
                if "torch" in sys.modules and sys.modules["torch"].cuda.is_available():
                    record["graphics_mb"] = round(sys.modules["torch"].cuda.max_memory_reserved() / MB)
                results.write(json.dumps(record, ensure_ascii=False) + "\n")
                results.flush()
                print(f"[{number}/{len(todo)}] {method:5} {style:8} {case['id']:17} {seconds:6.1f} s  {result}", flush=True)
    finally:
        session.close()


def worker(options) -> int:
    from backend.rag.memguard import MemoryGuardTripped, apply_mps_limits

    if options.worker == "model":   # The usual cap is for embedding models; the guard below still watches everything.
        os.environ.setdefault("PYTORCH_MPS_HIGH_WATERMARK_RATIO", "0.65")
    apply_mps_limits()
    out = Path(options.out)
    with TemporaryDirectory(prefix="magnite-text-trial-", ignore_cleanup_errors=True) as home:
        os.environ["MAGNITE_HOME"] = home
        try:
            (embed_worker if options.worker == "embed" else model_worker)(options, out)
        except (Refused, MemoryGuardTripped) as exc:
            print(f"Stopped to protect memory: {exc}", flush=True)
            return REFUSED
    return 0


# ---- the report ----

def report(options, out: Path) -> str:
    records = list(read_results(out, options.set).values())
    cases = json.loads(CASES.read_text(encoding="utf-8"))[options.set]
    buildable = {case["id"] for case in cases if not case.get("asks")}
    expected = len(work_list(options))
    lines = [f"# Words to blueprint: {options.model}", "",
             f"{sum(record['method'] in options.methods and record['style'] in options.styles for record in records)} of {expected} "
             f"scored, '{options.set}' wordings. Version {code_version(options.set)}.", "",
             "| Method | Wording | Valid blueprint | Ran | Did what it said | Asked when it should | Needless question | No plan | **Silently wrong** |",
             "|---|---|---|---|---|---|---|---|---|"]
    for method in options.methods:
        for style in options.styles:
            mine = [record for record in records if (record["method"], record["style"]) == (method, style)]
            builds = [record for record in mine if record["case"] in buildable]
            asks = [record for record in mine if record["case"] not in buildable]

            def count(items, *results):
                return sum(record["result"] in results for record in items)

            tried = [record["run"] for record in builds if record["run"]]
            ran = f"{sum(run['ran'] for run in tried)}/{len(builds)}" if tried else "-"   # "-": not run
            lines.append(f"| {METHODS[method]} | {style} | {sum(bool(record['blueprint']) for record in builds)}/{len(builds)} "
                         f"| {ran} | {count(builds, 'right')}/{len(builds)} "
                         f"| {count(asks, 'asked')}/{len(asks)} | {count(builds, 'needless question')} "
                         f"| {count(mine, 'no plan')} | **{count(mine, 'silently wrong')}/{len(mine)}** |")
    lines += ["", "Speed and memory", ""]
    for method in options.methods:
        times = sorted(record["seconds"] for record in records if record["method"] == method)
        if times:
            lines.append(f"- {METHODS[method]}: middle {times[len(times) // 2]:.1f} s, slowest {times[-1]:.1f} s per blueprint")
    loads = [record["load_seconds"] for record in records if record.get("load_seconds")]
    if loads:
        lines.append(f"- Loading the model: {min(loads):.0f} to {max(loads):.0f} s")
    if records:
        lines.append(f"- Most memory used by the process: {max(record['peak_mb'] for record in records)} MB")
        graphics = [record["graphics_mb"] for record in records if record.get("graphics_mb")]
        if graphics:
            lines.append(f"- Most graphics memory: {max(graphics)} MB")
    with suppress(FileNotFoundError):
        lines.append(f"- Refused for low memory and tried again: "
                     f"{len((out / 'refusals.log').read_text(encoding='utf-8').splitlines())} times")
    for method in options.methods:
        failed = [record for record in records if record["method"] == method
                  and (record["result"] not in ("right", "asked") or (record["run"] and not record["run"]["ran"]))]
        lines += ["", f"## Failures: {METHODS[method]} ({len(failed)})", ""]
        for record in sorted(failed, key=lambda item: (STYLES.index(item["style"]), item["result"], item["case"])):
            words = " ".join(record["words"].split())
            run = record["run"]
            extra = f" Run failed: {run.get('error', 'empty result')}" if run and not run["ran"] else ""
            lines.append(f"- **{record['result']}**, {record['style']}: \"{words}\" → {record['why']}{extra}")
    return "\n".join(lines) + "\n"


# ---- the command ----

def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")   # Windows consoles may not be UTF-8.
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--model", default="Qwen/Qwen3-0.6B", help="Hub name, folder, .gguf file, or owner/repo:file.gguf")
    parser.add_argument("--download", action="store_true", help="allow downloading the model (and the small search model)")
    parser.add_argument("--methods", nargs="+", choices=METHODS, default=list(METHODS))
    parser.add_argument("--styles", nargs="+", choices=STYLES, default=list(STYLES))
    parser.add_argument("--set", choices=SETS, default="test",
                        help="which wordings: test and fresh are for scoring, practice is for changing the prompt")
    parser.add_argument("--no-run", action="store_true", help="only make the blueprints, do not run them")
    parser.add_argument("--report", action="store_true", help="only rewrite the report from saved results")
    parser.add_argument("--out", help="where results go")
    parser.add_argument("--tries", type=int, default=10, help="give up after this many low-memory refusals in a row")
    parser.add_argument("--worker", choices=("embed", "model"), help=argparse.SUPPRESS)
    options = parser.parse_args()
    if options.worker:
        return worker(options)

    name = re.sub(r"[^A-Za-z0-9._-]+", "-", options.model).strip("-.")[-80:]
    out = Path(options.out) if options.out else Path.home() / "magnite-text-to-blueprint" / name
    out.mkdir(parents=True, exist_ok=True)
    child = [sys.executable, str(Path(__file__).resolve()), *sys.argv[1:], "--out", str(out)]
    environment = {**os.environ, "PYTHONUTF8": "1", "TOKENIZERS_PARALLELISM": "false"}
    if not options.download:
        environment.update(HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1")
    phases = [] if options.report else [*(["embed"] if not options.no_run and not search_file(out).exists() else []), "model"]
    for phase in phases:
        refused, code = 0, REFUSED
        while code == REFUSED and refused < options.tries:
            scored = len(read_results(out, options.set))
            code = subprocess.run([*child, "--worker", phase], env=environment).returncode
            if code != REFUSED:
                break
            # Graphics memory grows with every new prompt length until the process ends, so stopping now and then
            # is normal on a small computer. Only stops that got nothing done count towards giving up.
            refused = 1 if len(read_results(out, options.set)) > scored else refused + 1
            with (out / "refusals.log").open("a", encoding="utf-8") as log:
                log.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {phase}, {len(read_results(out, options.set))} scored so far\n")
            if refused < options.tries:
                wait = 3 if refused == 1 else 20
                print(f"Waiting {wait} seconds, then carrying on. Closing other apps helps.", flush=True)
                time.sleep(wait)
        if code:
            print("Stopped. What was scored is saved; run the same command to carry on." if code == REFUSED
                  else f"The {phase} step failed (code {code}).", flush=True)
            return code
    text = report(options, out)
    (out / ("report.md" if options.set == "test" else f"report-{options.set}.md")).write_text(text, encoding="utf-8")
    print(f"\n{text}\nSaved in {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
