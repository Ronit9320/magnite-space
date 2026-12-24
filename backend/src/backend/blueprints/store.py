from __future__ import annotations

from datetime import datetime, timezone
import json
from pathlib import Path
import sqlite3
from uuid import uuid4

from backend.blueprints.schemas import (
    ACTIVE_RUNS, Blueprint, BlueprintSummary, Revision, Run, RunSnapshot, RunSummary, RunSurface, Step,
)
from backend.database import connection, open_or_quarantine
from backend.tooling.approvals import SCHEMA as APPROVAL_SCHEMA, close_approvals


_SCHEMA = """
BEGIN IMMEDIATE;
CREATE TABLE revisions (
    id TEXT NOT NULL,
    revision INTEGER NOT NULL,
    updated_at TEXT NOT NULL,
    name TEXT NOT NULL,
    blueprint TEXT NOT NULL,
    PRIMARY KEY (id, revision)
);
CREATE TABLE runs (
    id TEXT PRIMARY KEY,
    blueprint_id TEXT NOT NULL,
    status TEXT NOT NULL,
    created_at TEXT NOT NULL,
    summary TEXT NOT NULL,
    snapshot TEXT NOT NULL,
    results TEXT NOT NULL DEFAULT '{}'
);
CREATE INDEX runs_by_blueprint ON runs (blueprint_id, created_at DESC);
CREATE TABLE steps (
    run_id TEXT NOT NULL,
    position INTEGER NOT NULL,
    node_id TEXT NOT NULL,
    state TEXT NOT NULL,
    PRIMARY KEY (run_id, node_id)
);
CREATE TABLE events (
    sequence INTEGER PRIMARY KEY,
    run_id TEXT NOT NULL,
    kind TEXT NOT NULL,
    payload TEXT NOT NULL
);
CREATE INDEX events_by_run ON events (run_id, sequence);
PRAGMA user_version = 1;
COMMIT;
"""


# Added in Phase 5. IF NOT EXISTS keeps older data folders valid without a storage version change.
_EXTRA_SCHEMA = """
CREATE TABLE IF NOT EXISTS triggers (blueprint_id TEXT PRIMARY KEY, record TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS evaluation_cases (blueprint_id TEXT PRIMARY KEY, cases TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS evaluations (
    id TEXT PRIMARY KEY,
    blueprint_id TEXT NOT NULL,
    revision INTEGER NOT NULL,
    created_at TEXT NOT NULL,
    report TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS evaluations_by_blueprint ON evaluations (blueprint_id, created_at DESC);
CREATE TABLE IF NOT EXISTS seeded_examples (name TEXT PRIMARY KEY, blueprint_id TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS projects (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL,
    description TEXT NOT NULL DEFAULT '',
    tint TEXT NOT NULL,
    folder TEXT NOT NULL,
    builtin TEXT UNIQUE,
    created_at TEXT NOT NULL,
    updated_at TEXT NOT NULL
);
CREATE UNIQUE INDEX IF NOT EXISTS projects_by_name ON projects (lower(name));
CREATE TABLE IF NOT EXISTS blueprint_projects (blueprint_id TEXT PRIMARY KEY, project_id TEXT NOT NULL);
CREATE INDEX IF NOT EXISTS blueprint_projects_by_project ON blueprint_projects (project_id);
"""

# Built-in projects: every blueprint without a project row belongs to "My workflows"; the bundled
# examples belong to "Examples". Older app versions ignore both tables and still list every blueprint.
_BUILTINS = (("workflows", "My workflows", "orange", ""), ("examples", "Examples", "slate", "examples"))
_PROJECT_FIELDS = ("name", "description", "tint", "folder")

# Latest revision of each blueprint with its project (the workflows project when it has no row).
# A blueprint with no mapping, or one naming a project that no longer exists, belongs to My workflows.
_LATEST = """SELECT rev.id, rev.revision, rev.updated_at, rev.name,
       COALESCE(p.id, (SELECT id FROM projects WHERE builtin = 'workflows')) AS project_id
FROM revisions AS rev LEFT JOIN blueprint_projects AS bp ON bp.blueprint_id = rev.id
     LEFT JOIN projects AS p ON p.id = bp.project_id
WHERE NOT EXISTS (SELECT 1 FROM revisions WHERE id = rev.id AND revision > rev.revision)"""


def now() -> datetime:
    return datetime.now(timezone.utc)


def _init_db(conn: sqlite3.Connection) -> None:
    version = conn.execute("PRAGMA user_version").fetchone()[0]
    if version == 0:
        conn.executescript(_SCHEMA)
    elif version != 1:
        raise RuntimeError(f"Unsupported blueprints.db storage version: {version}")
    conn.executescript(APPROVAL_SCHEMA)
    conn.executescript(_EXTRA_SCHEMA)


class RevisionConflict(ValueError):
    pass


class BlueprintStore:
    def __init__(self, path: str):
        self.path = path
        open_or_quarantine(path, _init_db, hint="Saved blueprints and run history are no longer listed.")

    def save(self, blueprint: Blueprint, blueprint_id: str | None = None,
             *, expected_revision: int | None = None, project_id: str | None = None) -> Revision | None:
        with connection(self.path) as conn:
            conn.execute("BEGIN IMMEDIATE")
            revision = 1
            if blueprint_id is None:
                blueprint_id = uuid4().hex
            else:
                latest = conn.execute("SELECT MAX(revision) FROM revisions WHERE id = ?",
                                      (blueprint_id,)).fetchone()[0]
                if latest is None and expected_revision != 0:
                    return None
                latest = latest or 0
                if expected_revision is not None and latest != expected_revision:
                    if latest == expected_revision + 1:
                        row = conn.execute("SELECT blueprint, updated_at FROM revisions WHERE id = ? AND revision = ?",
                                           (blueprint_id, latest)).fetchone()
                        if Blueprint.model_validate_json(row["blueprint"]) == blueprint:
                            return Revision(id=blueprint_id, revision=latest, updated_at=row["updated_at"],
                                            blueprint=blueprint)
                    raise RevisionConflict("The blueprint was edited. Reload its latest revision and retry.")
                revision = latest + 1
            updated_at = now()
            conn.execute("INSERT INTO revisions VALUES (?, ?, ?, ?, ?)",
                         (blueprint_id, revision, updated_at.isoformat(), blueprint.name,
                          blueprint.model_dump_json(exclude_none=True)))
            if revision == 1 and project_id is not None:
                # Only a new blueprint takes a project here; later saves never move it.
                conn.execute("INSERT OR REPLACE INTO blueprint_projects VALUES (?, ?)", (blueprint_id, project_id))
        return Revision(id=blueprint_id, revision=revision, updated_at=updated_at, blueprint=blueprint)

    def delete(self, blueprint_id: str, expected_revision: int) -> bool:
        with connection(self.path) as conn:
            conn.execute("BEGIN IMMEDIATE")
            latest = conn.execute("SELECT MAX(revision) FROM revisions WHERE id = ?",
                                  (blueprint_id,)).fetchone()[0]
            if latest is None:
                return False
            if latest != expected_revision:
                raise RevisionConflict("The blueprint was edited. Reload its latest revision and retry.")
            conn.execute("DELETE FROM revisions WHERE id = ?", (blueprint_id,))
            for table in ("triggers", "evaluation_cases", "evaluations", "blueprint_projects"):
                conn.execute(f"DELETE FROM {table} WHERE blueprint_id = ?", (blueprint_id,))
        return True

    # ---- Phase 5: triggers, evaluation cases and reports, seeded examples ----

    def trigger(self, blueprint_id: str) -> str | None:
        with connection(self.path) as conn:
            row = conn.execute("SELECT record FROM triggers WHERE blueprint_id = ?", (blueprint_id,)).fetchone()
        return row["record"] if row else None

    def triggers(self) -> list[str]:
        with connection(self.path) as conn:
            return [row["record"] for row in conn.execute("SELECT record FROM triggers ORDER BY blueprint_id")]

    def put_trigger(self, blueprint_id: str, record: str) -> None:
        with connection(self.path) as conn:
            conn.execute("INSERT INTO triggers VALUES (?, ?) ON CONFLICT(blueprint_id) DO UPDATE SET "
                         "record = excluded.record", (blueprint_id, record))

    def delete_trigger(self, blueprint_id: str) -> bool:
        with connection(self.path) as conn:
            return conn.execute("DELETE FROM triggers WHERE blueprint_id = ?", (blueprint_id,)).rowcount > 0

    def cases(self, blueprint_id: str) -> str | None:
        with connection(self.path) as conn:
            row = conn.execute("SELECT cases FROM evaluation_cases WHERE blueprint_id = ?",
                               (blueprint_id,)).fetchone()
        return row["cases"] if row else None

    def put_cases(self, blueprint_id: str, cases: str) -> None:
        with connection(self.path) as conn:
            conn.execute("INSERT INTO evaluation_cases VALUES (?, ?) ON CONFLICT(blueprint_id) DO UPDATE SET "
                         "cases = excluded.cases", (blueprint_id, cases))

    def evaluation(self, evaluation_id: str) -> str | None:
        with connection(self.path) as conn:
            row = conn.execute("SELECT report FROM evaluations WHERE id = ?", (evaluation_id,)).fetchone()
        return row["report"] if row else None

    def evaluations(self, blueprint_id: str, limit: int = 20) -> list[str]:
        with connection(self.path) as conn:
            return [row["report"] for row in conn.execute(
                "SELECT report FROM evaluations WHERE blueprint_id = ? ORDER BY created_at DESC LIMIT ?",
                (blueprint_id, limit))]

    def interrupt_evaluations(self) -> None:
        """At start-up: an evaluation still marked running stopped with the backend."""
        with connection(self.path) as conn:
            for row in conn.execute("SELECT id, report FROM evaluations").fetchall():
                report = json.loads(row["report"])
                if report.get("status") == "running":
                    report.update(status="failed", error="The backend stopped before the evaluation finished",
                                  finished_at=now().isoformat())
                    conn.execute("UPDATE evaluations SET report = ? WHERE id = ?", (json.dumps(report), row["id"]))

    def put_evaluation(self, evaluation_id: str, blueprint_id: str, revision: int, created_at: str,
                       report: str, *, only_existing: bool = False) -> None:
        with connection(self.path) as conn:
            if only_existing:
                # A blueprint deleted during its evaluation takes the report with it.
                conn.execute("UPDATE evaluations SET report = ? WHERE id = ?", (report, evaluation_id))
                return
            conn.execute("INSERT INTO evaluations VALUES (?, ?, ?, ?, ?) ON CONFLICT(id) DO UPDATE SET "
                         "report = excluded.report", (evaluation_id, blueprint_id, revision, created_at, report))

    def seeded(self) -> dict[str, str]:
        with connection(self.path) as conn:
            return {row["name"]: row["blueprint_id"] for row in conn.execute("SELECT * FROM seeded_examples")}

    def mark_seeded(self, name: str, blueprint_id: str) -> None:
        with connection(self.path) as conn:
            conn.execute("INSERT OR IGNORE INTO seeded_examples VALUES (?, ?)", (name, blueprint_id))

    # ---- Projects ----

    def ensure_builtin_projects(self, workspace: Path) -> None:
        """Create "My workflows" and "Examples" once and put the seeded examples in Examples. Safe to repeat.
        The built-in folders follow the current data folder, which may have moved since the last start."""
        with connection(self.path) as conn:
            conn.execute("BEGIN IMMEDIATE")
            stamp = now().isoformat()
            for builtin, name, tint, sub in _BUILTINS:
                folder = workspace / sub if sub else workspace
                if conn.execute("SELECT 1 FROM projects WHERE builtin = ?", (builtin,)).fetchone():
                    conn.execute("UPDATE projects SET folder = ? WHERE builtin = ? AND folder != ?",
                                 (str(folder), builtin, str(folder)))
                    continue
                # A user project may already hold the name (renamed built-in, older data): keep both apart.
                taken = {row[0] for row in conn.execute("SELECT lower(name) FROM projects")}
                label, number = name, 2
                while label.lower() in taken:
                    label, number = f"{name} ({number})", number + 1
                conn.execute("INSERT INTO projects VALUES (?, ?, '', ?, ?, ?, ?, ?)",
                             (uuid4().hex, label, tint, str(folder), builtin, stamp, stamp))
            examples = conn.execute("SELECT id FROM projects WHERE builtin = 'examples'").fetchone()[0]
            conn.execute("""INSERT OR IGNORE INTO blueprint_projects (blueprint_id, project_id)
                            SELECT blueprint_id, ? FROM seeded_examples""", (examples,))

    def projects(self) -> list[sqlite3.Row]:
        """Built-ins first (My workflows, Examples), then the most recently changed."""
        with connection(self.path) as conn:
            return conn.execute(
                """SELECT * FROM projects ORDER BY CASE builtin WHEN 'workflows' THEN 0 WHEN 'examples' THEN 1
                   ELSE 2 END, updated_at DESC, rowid DESC""").fetchall()

    def project(self, project_id: str) -> sqlite3.Row | None:
        with connection(self.path) as conn:
            return conn.execute("SELECT * FROM projects WHERE id = ?", (project_id,)).fetchone()

    def builtin_project(self, builtin: str) -> str | None:
        with connection(self.path) as conn:
            row = conn.execute("SELECT id FROM projects WHERE builtin = ?", (builtin,)).fetchone()
        return row[0] if row else None

    def create_project(self, name: str, description: str, tint: str, folder: str) -> str:
        """Raises sqlite3.IntegrityError when another project has the name (case ignored)."""
        project_id, stamp = uuid4().hex, now().isoformat()
        with connection(self.path) as conn:
            conn.execute("INSERT INTO projects VALUES (?, ?, ?, ?, ?, NULL, ?, ?)",
                         (project_id, name, description, tint, folder, stamp, stamp))
        return project_id

    def update_project(self, project_id: str, **fields) -> bool:
        changes = {key: value for key, value in fields.items() if key in _PROJECT_FIELDS and value is not None}
        assignments = ", ".join(f"{key} = ?" for key in changes)
        with connection(self.path) as conn:
            return conn.execute(
                f"UPDATE projects SET {assignments + ', ' if assignments else ''}updated_at = ? WHERE id = ?",
                (*changes.values(), now().isoformat(), project_id)).rowcount > 0

    def delete_project(self, project_id: str) -> bool:
        """Remove the project row; its blueprints move to My workflows. Built-ins raise ValueError."""
        with connection(self.path) as conn:
            conn.execute("BEGIN IMMEDIATE")
            row = conn.execute("SELECT builtin FROM projects WHERE id = ?", (project_id,)).fetchone()
            if row is None:
                return False
            if row["builtin"] is not None:
                raise ValueError("Built-in projects cannot be deleted")
            conn.execute("DELETE FROM blueprint_projects WHERE project_id = ?", (project_id,))
            conn.execute("DELETE FROM projects WHERE id = ?", (project_id,))
        return True

    def project_of(self, blueprint_id: str) -> str | None:
        with connection(self.path) as conn:
            row = conn.execute(
                """SELECT COALESCE((SELECT p.id FROM blueprint_projects AS bp JOIN projects AS p ON p.id = bp.project_id
                                    WHERE bp.blueprint_id = ?),
                                   (SELECT id FROM projects WHERE builtin = 'workflows'))""",
                (blueprint_id,)).fetchone()
        return row[0]

    def assign(self, blueprint_id: str, project_id: str) -> None:
        with connection(self.path) as conn:
            conn.execute("INSERT OR REPLACE INTO blueprint_projects VALUES (?, ?)", (blueprint_id, project_id))

    def workflows(self, project_id: str) -> list[BlueprintSummary]:
        """Latest revision of each blueprint in the project, newest first."""
        with connection(self.path) as conn:
            rows = conn.execute(
                f"""SELECT * FROM ({_LATEST}) WHERE project_id = ?
                    ORDER BY updated_at DESC, name""", (project_id,)).fetchall()
        return [BlueprintSummary(**dict(row)) for row in rows]

    def latest_rows(self, limit: int) -> list[sqlite3.Row]:
        """id, revision, name and the stored graph of each blueprint's latest revision, in one query."""
        with connection(self.path) as conn:
            return conn.execute(
                """SELECT id, revision, name, blueprint FROM revisions AS rev
                   WHERE NOT EXISTS (SELECT 1 FROM revisions WHERE id = rev.id AND revision > rev.revision)
                   ORDER BY name, id LIMIT ?""", (limit,)).fetchall()

    def revision_keys(self) -> set[tuple[str, int]]:
        with connection(self.path) as conn:
            return {(row["id"], row["revision"]) for row in conn.execute("SELECT id, revision FROM revisions")}

    def revisions(self, limit: int, offset: int) -> list[BlueprintSummary]:
        # Newest first. Saves within one clock tick (about 15 ms on Windows) tie on updated_at, so the
        # later write, by rowid, wins the tie.
        with connection(self.path) as conn:
            rows = conn.execute(
                f"{_LATEST} ORDER BY rev.updated_at DESC, rev.rowid DESC LIMIT ? OFFSET ?", (limit, offset)).fetchall()
        return [BlueprintSummary(**dict(row)) for row in rows]

    def revision(self, blueprint_id: str, revision: int | None = None) -> Revision | None:
        with connection(self.path) as conn:
            if revision is None:
                row = conn.execute(
                    "SELECT * FROM revisions WHERE id = ? ORDER BY revision DESC LIMIT 1",
                    (blueprint_id,)).fetchone()
            else:
                row = conn.execute("SELECT * FROM revisions WHERE id = ? AND revision = ?",
                                   (blueprint_id, revision)).fetchone()
        if row is None:
            return None
        return Revision(id=row["id"], revision=row["revision"], updated_at=row["updated_at"],
                        blueprint=Blueprint.model_validate_json(row["blueprint"]))

    def create_run(self, run: RunSummary, snapshot: RunSnapshot, steps: list[Step]) -> None:
        with connection(self.path) as conn:
            conn.execute(
                "INSERT INTO runs (id, blueprint_id, status, created_at, summary, snapshot) VALUES (?, ?, ?, ?, ?, ?)",
                (run.id, run.blueprint_id, run.status, run.created_at.isoformat(),
                 run.model_dump_json(), snapshot.model_dump_json(exclude_none=True)))
            conn.executemany("INSERT INTO steps VALUES (?, ?, ?, ?)", [
                (run.id, i, step.node_id, step.model_dump_json()) for i, step in enumerate(steps)
            ])
            self._event(conn, run.id, "run", run.model_dump_json())

    def transition(self, run: RunSummary, steps: list[Step], *, run_event: bool = False,
                   results_json: str | None = None) -> None:
        with connection(self.path) as conn:
            conn.execute("BEGIN IMMEDIATE")
            for step in steps:
                conn.execute("UPDATE steps SET state = ? WHERE run_id = ? AND node_id = ?",
                             (step.model_dump_json(), run.id, step.node_id))
                payload = step.model_dump_json(exclude={"inputs", "outputs"})
                self._event(conn, run.id, "node", payload)
            if run_event:
                if run.status not in ACTIVE_RUNS:
                    code = run.error.code if run.error else None
                    close_approvals(conn, run.id, interrupted=code == "interrupted",
                                    unsaved=code == "storage_unavailable")
                conn.execute("UPDATE runs SET status = ?, summary = ?, results = COALESCE(?, results) WHERE id = ?",
                             (run.status, run.model_dump_json(), results_json, run.id))
                self._event(conn, run.id, "run", run.model_dump_json())

    @staticmethod
    def _event(conn, run_id, kind, payload):
        conn.execute("INSERT INTO events (run_id, kind, payload) VALUES (?, ?, ?)",
                     (run_id, kind, payload))

    @staticmethod
    def _steps(conn, run_id: str) -> list[Step]:
        rows = conn.execute("SELECT state FROM steps WHERE run_id = ? ORDER BY position", (run_id,))
        return [Step.model_validate_json(row["state"]) for row in rows]

    def run(self, run_id: str) -> Run | None:
        with connection(self.path) as conn:
            conn.execute("BEGIN")
            row = conn.execute("SELECT * FROM runs WHERE id = ?", (run_id,)).fetchone()
            if row is None:
                return None
            steps = self._steps(conn, run_id)
        summary = RunSummary.model_validate_json(row["summary"])
        return Run(**summary.model_dump(), snapshot=RunSnapshot.model_validate_json(row["snapshot"]),
                   steps=steps, results=json.loads(row["results"]))

    def summary(self, run_id: str) -> RunSummary | None:
        with connection(self.path) as conn:
            row = conn.execute("SELECT summary FROM runs WHERE id = ?", (run_id,)).fetchone()
        return RunSummary.model_validate_json(row["summary"]) if row is not None else None

    def counts(self) -> dict:
        """Totals for the profile: saved workflows, runs, and tool tasks among them."""
        with connection(self.path) as conn:
            blueprints = conn.execute("SELECT COUNT(DISTINCT id) FROM revisions").fetchone()[0]
            row = conn.execute(
                """SELECT COUNT(*),
                          SUM(CASE WHEN json_extract(summary, '$.tool_chat') THEN 1 ELSE 0 END),
                          SUM(CASE WHEN status = 'passed' THEN 1 ELSE 0 END),
                          MIN(created_at)
                   FROM runs""").fetchone()
        runs, tasks, passed, first = row[0] or 0, row[1] or 0, row[2] or 0, row[3]
        return {"blueprints": blueprints, "runs": runs - tasks, "tool_tasks": tasks,
                "passed": passed, "first": first}

    def history(self, blueprint_id: str | None, limit: int, offset: int,
                surface: RunSurface | None = None, active: bool = False, *,
                project_id: str | None = None, tests: bool = True) -> list[RunSummary]:
        clauses, params = [], []
        if blueprint_id is not None:
            clauses.append("blueprint_id = ?")
            params.append(blueprint_id)
        if project_id is not None:
            clauses.append(f"blueprint_id IN (SELECT id FROM ({_LATEST}) WHERE project_id = ?)")
            params.append(project_id)
        if not tests:
            clauses.append("json_extract(summary, '$.test_node') IS NULL")
        if surface is not None:
            clauses.append("COALESCE(json_extract(summary, '$.surface'), 'blueprints') = ?")
            params.append(surface)
        if active:
            clauses.append("status IN (?, ?)")
            params.extend(ACTIVE_RUNS)
        where = "WHERE " + " AND ".join(clauses) if clauses else ""
        with connection(self.path) as conn:
            rows = conn.execute(
                f"SELECT summary FROM runs {where} ORDER BY created_at DESC, id LIMIT ? OFFSET ?",
                (*params, limit, offset)).fetchall()
        return [RunSummary.model_validate_json(row["summary"]) for row in rows]

    def interrupted(self) -> list[tuple[RunSummary, list[Step]]]:
        with connection(self.path) as conn:
            rows = conn.execute("SELECT id, summary FROM runs WHERE status IN (?, ?)", ACTIVE_RUNS).fetchall()
            return [(RunSummary.model_validate_json(row["summary"]), self._steps(conn, row["id"])) for row in rows]

    def events(self, run_id: str, after: int) -> tuple[list[sqlite3.Row], bool]:
        with connection(self.path) as conn:
            conn.execute("BEGIN")
            run = conn.execute("SELECT status FROM runs WHERE id = ?", (run_id,)).fetchone()
            rows = conn.execute(
                "SELECT sequence, kind, payload FROM events WHERE run_id = ? AND sequence > ? ORDER BY sequence",
                (run_id, after)).fetchall()
        return rows, run["status"] not in ACTIVE_RUNS
