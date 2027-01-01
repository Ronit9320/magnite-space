"""Blueprint projects: the store tables, project folders and the /blueprints/projects routes."""
from __future__ import annotations

from contextlib import ExitStack
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import shutil
import sqlite3
import stat
import tempfile
import time
from types import SimpleNamespace
import unittest
import zipfile
from unittest.mock import patch

from backend.blueprints import projects
from backend.blueprints.schemas import Blueprint
from backend.blueprints.store import BlueprintStore
from backend.database import connection
from backend.routes.blueprints import blueprint_runner
from test_blueprint_triggers import inbox_graph
from test_blueprint_workflows import WorkflowTestCase
import test_blueprints
from test_blueprints import MODEL_ID, blueprint, edge, node

STRING = {"type": "string"}


def simple(name="Order count"):
    return Blueprint.model_validate(blueprint(
        node("request", "input", "input", outputs={"value": STRING}),
        node("result", "output", "output", inputs={"value": STRING}, outputs={"value": STRING}),
        edges=[edge("request", "result")], name=name))


class ProjectStoreTests(unittest.TestCase):
    def setUp(self):
        resources = ExitStack()
        self.addCleanup(resources.close)
        self.root = Path(resources.enter_context(tempfile.TemporaryDirectory())).resolve()
        self.workspace = self.root / "tool-workspace"
        self.store = BlueprintStore(str(self.root / "blueprints.db"))
        self.store.ensure_builtin_projects(self.workspace)

    def builtin(self, kind):
        return next(row["id"] for row in self.store.projects() if row["builtin"] == kind)

    def test_builtin_projects_exist_once(self):
        self.store.ensure_builtin_projects(self.workspace)
        kinds = [row["builtin"] for row in self.store.projects()]
        self.assertEqual(sorted(kind for kind in kinds if kind), ["examples", "workflows"])
        self.assertEqual(len(kinds), 2)
        workflows = self.store.project(self.builtin("workflows"))
        self.assertEqual((workflows["name"], workflows["folder"]), ("My workflows", str(self.workspace)))
        examples = self.store.project(self.builtin("examples"))
        self.assertEqual((examples["name"], examples["folder"]), ("Examples", str(self.workspace / "examples")))

    def test_existing_blueprints_land_in_my_workflows(self):
        self.store.save(simple("One"))
        self.store.save(simple("Two"))
        projects = {summary.project_id for summary in self.store.revisions(50, 0)}
        self.assertEqual(projects, {self.builtin("workflows")})

    def test_blueprint_without_mapping_still_listed(self):
        saved = self.store.save(simple(), project_id=self.store.create_project("Tickets", "", "blue", "/tmp/t"))
        with connection(self.store.path) as conn:
            conn.execute("DELETE FROM blueprint_projects WHERE blueprint_id = ?", (saved.id,))
        listed = {summary.id: summary.project_id for summary in self.store.revisions(50, 0)}
        self.assertEqual(listed[saved.id], self.builtin("workflows"))
        self.assertEqual(self.store.project_of(saved.id), self.builtin("workflows"))
        self.assertIn(saved.id, [w.id for w in self.store.workflows(self.builtin("workflows"))])

    def test_mapping_to_a_missing_project_falls_back_home(self):
        saved = self.store.save(simple())
        with connection(self.store.path) as conn:
            conn.execute("UPDATE blueprint_projects SET project_id = 'gone' WHERE blueprint_id = ?", (saved.id,))
            conn.execute("INSERT OR IGNORE INTO blueprint_projects VALUES (?, 'gone')", (saved.id,))
        listed = {summary.id: summary.project_id for summary in self.store.revisions(50, 0)}
        self.assertEqual(listed[saved.id], self.builtin("workflows"))
        self.assertEqual(self.store.project_of(saved.id), self.builtin("workflows"))
        self.assertIn(saved.id, [w.id for w in self.store.workflows(self.builtin("workflows"))])

    def test_builtin_folders_follow_the_data_folder(self):
        before = {row["builtin"]: row["updated_at"] for row in self.store.projects()}
        moved = self.root / "moved" / "tool-workspace"
        self.store.ensure_builtin_projects(moved)
        rows = {row["builtin"]: row for row in self.store.projects()}
        self.assertEqual(rows["workflows"]["folder"], str(moved))
        self.assertEqual(rows["examples"]["folder"], str(moved / "examples"))
        self.assertEqual({kind: row["updated_at"] for kind, row in rows.items()}, before)

    def test_save_with_project_assigns_first_revision_only(self):
        p = self.store.create_project("Tickets", "", "blue", "/tmp/p")
        q = self.store.create_project("Invoices", "", "green", "/tmp/q")
        saved = self.store.save(simple(), project_id=p)
        self.store.save(simple("Renamed"), saved.id, expected_revision=1, project_id=q)
        self.assertEqual(self.store.project_of(saved.id), p)
        self.assertEqual([w.name for w in self.store.workflows(p)], ["Renamed"])
        self.assertEqual(self.store.workflows(q), [])

    def test_seeded_examples_belong_to_examples(self):
        saved = self.store.save(simple("Example"))
        self.store.mark_seeded("a-summarize", saved.id)
        self.store.ensure_builtin_projects(self.workspace)
        self.assertEqual(self.store.project_of(saved.id), self.builtin("examples"))

    def test_assign_moves_a_workflow(self):
        p = self.store.create_project("Tickets", "", "blue", "/tmp/p")
        saved = self.store.save(simple())
        self.store.assign(saved.id, p)
        self.assertEqual(self.store.project_of(saved.id), p)
        self.assertEqual([w.project_id for w in self.store.workflows(p)], [p])

    def test_delete_project_moves_workflows_home(self):
        p = self.store.create_project("Tickets", "", "blue", "/tmp/p")
        saved = self.store.save(simple(), project_id=p)
        self.assertTrue(self.store.delete_project(p))
        self.assertIsNone(self.store.project(p))
        self.assertEqual(self.store.project_of(saved.id), self.builtin("workflows"))
        self.assertFalse(self.store.delete_project(p))
        with self.assertRaises(ValueError):
            self.store.delete_project(self.builtin("workflows"))
        with self.assertRaises(ValueError):
            self.store.delete_project(self.builtin("examples"))

    def test_deleting_a_blueprint_removes_its_mapping(self):
        p = self.store.create_project("Tickets", "", "blue", "/tmp/p")
        saved = self.store.save(simple(), project_id=p)
        self.assertTrue(self.store.delete(saved.id, 1))
        with connection(self.store.path) as conn:
            rows = conn.execute("SELECT * FROM blueprint_projects WHERE blueprint_id = ?", (saved.id,)).fetchall()
        self.assertEqual(rows, [])

    def test_duplicate_name_rejected(self):
        self.store.create_project("Tickets", "", "blue", "/tmp/a")
        with self.assertRaises(sqlite3.IntegrityError):
            self.store.create_project("tickets", "", "blue", "/tmp/b")

    def test_update_project_changes_fields(self):
        p = self.store.create_project("Tickets", "", "blue", "/tmp/a")
        before = self.store.project(p)["updated_at"]
        self.assertTrue(self.store.update_project(p, name="Support", tint="green", folder="/tmp/b"))
        row = self.store.project(p)
        self.assertEqual((row["name"], row["tint"], row["folder"]), ("Support", "green", "/tmp/b"))
        self.assertGreaterEqual(row["updated_at"], before)
        self.assertFalse(self.store.update_project("missing", name="X"))


class ProjectFolderTests(unittest.TestCase):
    def setUp(self):
        resources = ExitStack()
        self.addCleanup(resources.close)
        self.root = Path(resources.enter_context(tempfile.TemporaryDirectory())).resolve()
        self.home = self.root / "magnite"
        (self.home / "models").mkdir(parents=True)
        (self.home / "tool-workspace").mkdir()
        self.user = self.root / "user"
        self.user.mkdir()
        resources.enter_context(patch.dict(os.environ, {"MAGNITE_HOME": str(self.home), "HOME": str(self.user),
                                                        "USERPROFILE": str(self.user)}))

    def test_slug_rules(self):
        self.assertEqual(projects.slug("Ticket triage!"), "ticket-triage")
        self.assertEqual(projects.slug("   "), "project")
        self.assertEqual(projects.slug("Café -- Notes__2"), "caf-notes-2")
        self.assertEqual(len(projects.slug("a" * 100)), 60)
        self.assertEqual(projects.slug("a" * 59 + " b"), "a" * 59)

    def test_default_parent_is_in_the_user_folder(self):
        self.assertEqual(projects.default_parent(), self.user / "Magnite" / "projects")

    def test_free_folder_suffixes(self):
        parent = self.root / "projects"
        self.assertEqual(projects.free_folder(parent, "Ticket triage"), parent / "ticket-triage")
        (parent / "ticket-triage").mkdir(parents=True)
        self.assertEqual(projects.free_folder(parent, "Ticket triage"), parent / "ticket-triage-2")
        (parent / "ticket-triage-2").write_text("a file also takes the name")
        self.assertEqual(projects.free_folder(parent, "Ticket triage"), parent / "ticket-triage-3")

    def test_check_folder_rejects(self):
        (self.root / "notes.txt").write_text("x")
        for bad in ("relative/folder", str(self.root / "notes.txt"), str(self.home / "models"),
                    str(self.home / "models" / "new"), str(self.home), str(self.home.parent), "/", ""):
            with self.subTest(folder=bad), self.assertRaises(ValueError):
                projects.check_folder(bad)
        self.assertEqual(projects.check_folder(str(self.home / "tool-workspace" / "x")),
                         self.home / "tool-workspace" / "x")
        self.assertEqual(projects.check_folder(str(self.root / "new" / "deeper")), self.root / "new" / "deeper")
        self.assertEqual(projects.check_folder("~/Magnite/projects/a"), self.user / "Magnite" / "projects" / "a")

    def test_check_folder_follows_symlinks_into_the_data_folder(self):
        link = self.root / "link"
        try:
            link.symlink_to(self.home / "models", target_is_directory=True)
        except (OSError, NotImplementedError):
            self.skipTest("symlinks are not available")
        for bad in (str(link), str(link / "new")):
            with self.subTest(folder=bad), self.assertRaises(ValueError):
                projects.check_folder(bad)

    @unittest.skipIf(os.name == "nt" or (hasattr(os, "geteuid") and os.geteuid() == 0), "POSIX permissions")
    def test_check_folder_rejects_a_folder_without_write_permission(self):
        locked = self.root / "locked"
        locked.mkdir()
        locked.chmod(stat.S_IRUSR | stat.S_IXUSR)
        self.addCleanup(locked.chmod, stat.S_IRWXU)
        with self.assertRaises(ValueError):
            projects.check_folder(str(locked / "project"))

    def test_manifest_round_trip(self):
        folder = self.root / "made" / "here"
        projects.prepare_folder(folder, "abc123", "Tickets")
        self.assertEqual(projects.read_manifest(folder), {"magnite_project": 1, "id": "abc123", "name": "Tickets"})
        projects.prepare_folder(folder, "abc123", "Support")
        self.assertEqual(projects.read_manifest(folder)["name"], "Support")
        (folder / projects.MANIFEST).write_text("{not json")
        self.assertIsNone(projects.read_manifest(folder))
        (folder / projects.MANIFEST).write_text("[1, 2]")
        self.assertIsNone(projects.read_manifest(folder))
        self.assertIsNone(projects.read_manifest(self.root / "missing"))


class ProjectApiTestCase(WorkflowTestCase):
    def setUp(self):
        self.user = Path(tempfile.mkdtemp()).resolve()
        self.addCleanup(__import__("shutil").rmtree, self.user, True)
        patcher = patch.dict(os.environ, {"HOME": str(self.user), "USERPROFILE": str(self.user)})
        patcher.start()
        self.addCleanup(patcher.stop)
        super().setUp()

    def create(self, name="Ticket triage", status=201, **fields):
        response = self.client.post("/blueprints/projects", json={"name": name, **fields})
        self.assertEqual(response.status_code, status, response.text)
        return response.json()

    def listing(self):
        response = self.client.get("/blueprints/projects")
        self.assertEqual(response.status_code, 200, response.text)
        return {item["name"]: item for item in response.json()}

    def save_in(self, project_id, graph=None):
        response = self.client.post(f"/blueprints?project_id={project_id}", json=graph or blueprint(
            node("request", "input", "input", outputs={"value": STRING}),
            node("result", "output", "output", inputs={"value": STRING}, outputs={"value": STRING}),
            edges=[edge("request", "result")]))
        self.assertEqual(response.status_code, 201, response.text)
        return response.json()

    def approve_until_done(self, response, timeout=10):
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            run = self.client.get(path).json()
            if run["status"] not in ("queued", "running"):
                return run
            for item in self.client.get(path + "/approvals").json():
                if item["status"] == "pending":
                    self.client.post(f"{path}/approvals/{item['id']}/decision", json={
                        "decision": "approve_once", "fingerprint": item["fingerprint"]})
            time.sleep(0.02)
        self.fail("The run did not finish")


class ProjectRouteTests(ProjectApiTestCase):
    def test_builtins_are_listed_first(self):
        names = list(self.listing())
        self.assertEqual(names[:2], ["My workflows", "Examples"])
        workflows = self.listing()["My workflows"]
        self.assertEqual((workflows["builtin"], workflows["folder"]),
                         ("workflows", str(self.home / "tool-workspace")))

    def test_builtin_folders_exist_from_the_start(self):
        listing = self.listing()
        self.assertEqual([listing[name]["folder_exists"] for name in ("My workflows", "Examples")], [True, True])

    def test_a_blocked_builtin_folder_does_not_stop_blueprints(self):
        import shutil
        from backend.routes import blueprints as routes
        shutil.rmtree(self.home / "tool-workspace")
        (self.home / "tool-workspace").write_text("a file in the way")
        routes.make_builtin_folders(self.home / "tool-workspace")
        self.assertFalse(self.listing()["My workflows"]["folder_exists"])

    def test_create_lists_and_writes_the_manifest(self):
        created = self.create(description="Sort support mail", tint="blue")
        folder = self.user / "Magnite" / "projects" / "ticket-triage"
        self.assertEqual((created["folder"], created["workflows"], created["workflow_count"]),
                         (str(folder), [], 0))
        self.assertTrue(created["folder_exists"])
        self.assertEqual(projects.read_manifest(folder)["id"], created["id"])
        listed = self.listing()["Ticket triage"]
        self.assertEqual((listed["workflow_count"], listed["tint"], listed["description"], listed["last_run"]),
                         (0, "blue", "Sort support mail", None))
        self.assertEqual(list(self.listing())[2], "Ticket triage")

    def test_same_slug_gets_a_numbered_folder(self):
        self.create("Ticket triage")
        second = self.create("Ticket  triage!")
        self.assertTrue(second["folder"].endswith("ticket-triage-2"))

    def test_duplicate_name_conflicts(self):
        self.create("Tickets")
        response = self.client.post("/blueprints/projects", json={"name": "tickets"})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertIn("name", response.json()["detail"])
        self.assertEqual(self.client.post("/blueprints/projects", json={"name": "My Workflows"}).status_code, 409)

    def test_bad_input_is_refused(self):
        for body in ({"name": "  "}, {"name": "x" * 81}, {"name": "A", "tint": "pink"}, {"name": "A", "extra": 1},
                     {"name": "A", "folder": "relative/path"}, {"name": "A", "folder": str(self.home / "models")}):
            with self.subTest(body=body):
                self.assertEqual(self.client.post("/blueprints/projects", json=body).status_code, 422)
        self.assertNotIn("A", self.listing())

    def test_chosen_folder_is_used(self):
        folder = self.user / "Work" / "invoices"
        created = self.create("Invoices", folder=str(folder))
        self.assertEqual(created["folder"], str(folder))
        self.assertTrue((folder / projects.MANIFEST).is_file())

    def test_unknown_project_is_404(self):
        for method, path in (("GET", "/blueprints/projects/nope"), ("PUT", "/blueprints/projects/nope"),
                             ("DELETE", "/blueprints/projects/nope")):
            with self.subTest(method=method):
                response = self.client.request(method, path, json={} if method == "PUT" else None)
                self.assertEqual(response.status_code, 404, response.text)
        self.assertEqual(self.client.post("/blueprints?project_id=nope", json=blueprint(
            node("request", "input", "input", outputs={"value": STRING}))).status_code, 404)

    def test_saved_blueprint_joins_the_project_and_can_move(self):
        project = self.create()
        saved = self.save_in(project["id"])
        detail = self.client.get(f"/blueprints/projects/{project['id']}").json()
        self.assertEqual([w["id"] for w in detail["workflows"]], [saved["id"]])
        self.assertEqual(detail["workflow_count"], 1)
        listed = {b["id"]: b["project_id"] for b in self.client.get("/blueprints").json()}
        self.assertEqual(listed[saved["id"]], project["id"])
        other = self.create("Invoices")
        moved = self.client.put(f"/blueprints/{saved['id']}/project", json={"project_id": other["id"]})
        self.assertEqual(moved.status_code, 200, moved.text)
        self.assertEqual(moved.json()["project_id"], other["id"])
        self.assertEqual(self.client.get(f"/blueprints/projects/{project['id']}").json()["workflows"], [])
        self.assertEqual(self.client.put(f"/blueprints/{saved['id']}/project", json={"project_id": "nope"}).status_code,
                         404)
        self.assertEqual(self.client.put("/blueprints/nope/project", json={"project_id": other["id"]}).status_code,
                         404)

    def test_new_blueprint_by_put_takes_the_project(self):
        project = self.create()
        blueprint_id = "a" * 32
        response = self.client.put(f"/blueprints/{blueprint_id}?expected_revision=0&project_id={project['id']}",
                                   json=inbox_graph())
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(blueprint_runner().store.project_of(blueprint_id), project["id"])

    def test_patch_renames_and_repoints_without_copying(self):
        project = self.create()
        old = Path(project["folder"])
        (old / "keep.txt").write_text("mine")
        new = self.user / "Elsewhere" / "tickets"
        response = self.client.put(f"/blueprints/projects/{project['id']}",
                                     json={"name": "Support", "tint": "green", "folder": str(new)})
        self.assertEqual(response.status_code, 200, response.text)
        body = response.json()
        self.assertEqual((body["name"], body["tint"], body["folder"]), ("Support", "green", str(new)))
        self.assertEqual(projects.read_manifest(new)["name"], "Support")
        self.assertEqual((old / "keep.txt").read_text(), "mine")
        self.assertFalse((new / "keep.txt").exists())
        self.create("Invoices")
        self.assertEqual(self.client.put(f"/blueprints/projects/{project['id']}",
                                           json={"name": "invoices"}).status_code, 409)
        self.assertEqual(self.client.put(f"/blueprints/projects/{project['id']}",
                                           json={"folder": "relative"}).status_code, 422)

    def test_run_writes_into_the_project_folder(self):
        project = self.create()
        folder = Path(project["folder"])
        (folder / "inbox").mkdir()
        (folder / "inbox" / "a.txt").write_text("hello")
        (folder / "out").mkdir()
        saved = self.save_in(project["id"], inbox_graph())
        run = self.approve_until_done(self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"folder": "inbox", "only": ["a.txt"]}}))
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertTrue((folder / "out" / "report.json").is_file())
        self.assertEqual(run["snapshot"]["request"]["working_directory"], str(folder))
        listed = self.listing()["Ticket triage"]
        self.assertEqual((listed["last_run"]["id"], listed["last_run"]["status"]), (run["id"], "passed"))
        runs = self.client.get(f"/blueprints/runs?project_id={project['id']}").json()
        self.assertEqual([item["id"] for item in runs], [run["id"]])
        self.assertEqual(self.client.get("/blueprints/runs?project_id=" + self.listing()["Examples"]["id"]).json(), [])

    def test_missing_folder_is_reported_and_can_be_located(self):
        project = self.create()
        folder = Path(project["folder"])
        saved = self.save_in(project["id"], inbox_graph())
        moved = self.user / "Moved" / "tickets"
        moved.parent.mkdir()
        folder.rename(moved)
        self.assertFalse(self.listing()["Ticket triage"]["folder_exists"])
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"folder": "inbox", "only": []}})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertIn("Locate", response.json()["detail"])
        self.assertFalse(folder.exists())  # Not recreated somewhere surprising.
        opened = self.client.post("/blueprints/projects/open", json={"folder": str(moved)})
        self.assertEqual(opened.status_code, 200, opened.text)
        self.assertEqual((opened.json()["id"], opened.json()["folder"]), (project["id"], str(moved)))
        self.assertTrue(self.listing()["Ticket triage"]["folder_exists"])

    def test_node_test_in_a_missing_folder_conflicts(self):
        project = self.create()
        saved = self.save_in(project["id"], inbox_graph())
        Path(project["folder"]).rename(self.user / "gone")
        read = next(n for n in inbox_graph()["nodes"] if n["id"] == "read")
        response = self.client.post(f"/blueprints/{saved['id']}/node-tests", json={
            "name": "Inbox", "node": read, "inputs": {"folder": "inbox", "names": []}})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertIn("Locate", response.json()["detail"])

    def test_trigger_watches_inside_the_project_folder(self):
        project = self.create()
        folder = Path(project["folder"])
        (folder / "inbox").mkdir()
        (folder / "out").mkdir()
        saved = self.save_in(project["id"], inbox_graph())
        response = self.client.put(f"/blueprints/{saved['id']}/trigger", json={
            "kind": "folder", "watch": {"folder": "inbox", "pattern": "*.txt", "settle_s": 5},
            "folder_input": "folder", "names_input": "only"})
        self.assertEqual(response.status_code, 200, response.text)
        stored = json.loads(blueprint_runner().store.trigger(saved["id"]))
        self.assertEqual(stored["working_directory"], str(folder))
        folder.rename(self.user / "gone")
        response = self.client.put(f"/blueprints/{saved['id']}/trigger", json={
            "kind": "schedule", "schedule": {"every_minutes": 5}, "inputs": {"folder": "inbox", "only": []}})
        self.assertEqual(response.status_code, 409, response.text)

    def relocate(self, project, name="moved"):
        """The person moves the folder, then points the project at it (Locate folder)."""
        moved = self.user / name
        Path(project["folder"]).rename(moved)
        response = self.client.put(f"/blueprints/projects/{project['id']}", json={"folder": str(moved)})
        self.assertEqual(response.status_code, 200, response.text)
        return moved

    def test_schedule_follows_a_relocated_project(self):
        project = self.create()
        saved = self.save_in(project["id"])
        response = self.client.put(f"/blueprints/{saved['id']}/trigger", json={
            "kind": "schedule", "schedule": {"every_minutes": 5}, "inputs": {"request": "hi"}})
        self.assertEqual(response.status_code, 200, response.text)
        moved = self.relocate(project)
        started = blueprint_runner().scheduler.tick(datetime.now(timezone.utc) + timedelta(minutes=6))
        self.assertEqual(len(started), 1)
        self.approve_until_done(self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"request": "x"}}))
        stored = json.loads(blueprint_runner().store.trigger(saved["id"]))
        self.assertEqual((stored["working_directory"], stored["last_error"]), (str(moved), None))

    def test_folder_watch_follows_a_relocated_project(self):
        project = self.create()
        for name in ("inbox", "out"):
            (Path(project["folder"]) / name).mkdir()
        (Path(project["folder"]) / "inbox" / "old.txt").write_text("already here")
        saved = self.save_in(project["id"], inbox_graph())
        response = self.client.put(f"/blueprints/{saved['id']}/trigger", json={
            "kind": "folder", "watch": {"folder": "inbox", "pattern": "*.txt", "settle_s": 5},
            "folder_input": "folder", "names_input": "only", "allow_read": True, "allow_write_in": "out"})
        self.assertEqual(response.status_code, 200, response.text)
        moved = self.relocate(project)
        (moved / "inbox" / "new.txt").write_text("hello")
        scheduler, now = blueprint_runner().scheduler, datetime.now(timezone.utc)
        self.assertEqual(scheduler.tick(now), [])
        started = scheduler.tick(now + timedelta(seconds=6))
        self.assertEqual(len(started), 1)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            run = self.client.get(f"/blueprints/runs/{started[0]}").json()
            if run["status"] not in ("queued", "running"):
                break
            time.sleep(0.02)
        self.assertEqual(run["status"], "passed", run)
        written = (moved / "out" / "report.json").read_text()
        self.assertIn("hello", written)
        self.assertNotIn("already here", written)  # Files handled before the move are not new after it.
        self.assertFalse(Path(project["folder"]).exists())

    def test_standing_approvals_do_not_follow_a_workflow_into_another_project(self):
        first, second = self.create(), self.create("Other")
        for project in (first, second):
            (Path(project["folder"]) / "inbox").mkdir()
        saved = self.save_in(first["id"], inbox_graph())
        body = {"kind": "folder", "watch": {"folder": "inbox", "pattern": "*.txt", "settle_s": 5},
                "folder_input": "folder", "names_input": "only", "allow_read": True}
        self.assertEqual(self.client.put(f"/blueprints/{saved['id']}/trigger", json=body).status_code, 200)
        self.client.put(f"/blueprints/{saved['id']}/project", json={"project_id": second["id"]})
        (Path(second["folder"]) / "inbox" / "private.txt").write_text("not approved")
        scheduler, now = blueprint_runner().scheduler, datetime.now(timezone.utc)
        self.assertEqual(scheduler.tick(now) + scheduler.tick(now + timedelta(seconds=6)), [])
        view = self.client.get(f"/blueprints/{saved['id']}/trigger").json()
        self.assertIn("another project", view["last_error"])
        # Saving it again there is the person's approval for the new folder.
        response = self.client.put(f"/blueprints/{saved['id']}/trigger", json=body)
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(response.json()["folder"], str(Path(second["folder"]) / "inbox"))

    def test_trigger_in_a_missing_folder_reports_it_and_can_be_turned_off(self):
        project = self.create()
        saved = self.save_in(project["id"])
        body = {"kind": "schedule", "schedule": {"every_minutes": 5}, "inputs": {"request": "hi"}}
        self.assertEqual(self.client.put(f"/blueprints/{saved['id']}/trigger", json=body).status_code, 200)
        Path(project["folder"]).rename(self.user / "gone")
        started = blueprint_runner().scheduler.tick(datetime.now(timezone.utc) + timedelta(minutes=6))
        self.assertEqual(started, [])
        self.assertIn("Locate", self.client.get(f"/blueprints/{saved['id']}/trigger").json()["last_error"])
        off = self.client.put(f"/blueprints/{saved['id']}/trigger", json=body | {"enabled": False})
        self.assertEqual(off.status_code, 200, off.text)
        self.assertFalse(off.json()["settings"]["enabled"])
        on = self.client.put(f"/blueprints/{saved['id']}/trigger", json=body)
        self.assertEqual(on.status_code, 409, on.text)

    def test_opening_a_copied_folder_makes_a_second_project(self):
        project = self.create()
        copy = self.user / "Copies" / "ticket-triage"
        shutil.copytree(project["folder"], copy)
        opened = self.client.post("/blueprints/projects/open", json={"folder": str(copy)})
        self.assertEqual(opened.status_code, 200, opened.text)
        self.assertNotEqual(opened.json()["id"], project["id"])
        self.assertEqual((opened.json()["name"], opened.json()["folder"]), ("Ticket triage (2)", str(copy)))
        self.assertEqual(self.listing()["Ticket triage"]["folder"], project["folder"])
        self.assertEqual(projects.read_manifest(copy)["id"], opened.json()["id"])

    def test_locate_repairs_a_project_whose_folder_lost_its_manifest(self):
        project = self.create()
        shutil.rmtree(project["folder"])
        fresh = self.user / "Fresh"
        fresh.mkdir()
        located = self.client.put(f"/blueprints/projects/{project['id']}", json={"folder": str(fresh)})
        self.assertEqual(located.status_code, 200, located.text)
        self.assertEqual((located.json()["id"], located.json()["folder_exists"]), (project["id"], True))
        self.assertEqual(projects.read_manifest(fresh)["id"], project["id"])

    def test_builtin_folders_stay_with_their_projects(self):
        listing = self.listing()
        workflows, examples = listing["My workflows"], listing["Examples"]
        response = self.client.put(f"/blueprints/projects/{workflows['id']}",
                                     json={"folder": str(self.user / "elsewhere")})
        self.assertEqual(response.status_code, 409, response.text)
        self.assertFalse((self.user / "elsewhere").exists())
        self.assertEqual(self.client.put(f"/blueprints/projects/{workflows['id']}",
                                           json={"tint": "blue"}).status_code, 200)
        for folder in (workflows["folder"], examples["folder"]):
            with self.subTest(folder=folder):
                self.create("Claim", status=409, folder=folder)
                self.assertFalse((Path(folder) / projects.MANIFEST).exists())
        project = self.create()
        self.assertEqual(self.client.put(f"/blueprints/projects/{project['id']}",
                                           json={"folder": workflows["folder"]}).status_code, 409)
        Path(workflows["folder"]).mkdir(parents=True, exist_ok=True)
        opened = self.client.post("/blueprints/projects/open", json={"folder": workflows["folder"]})
        self.assertEqual(opened.status_code, 200, opened.text)
        self.assertEqual((opened.json()["id"], opened.json()["folder"]), (workflows["id"], workflows["folder"]))

    def test_open_adopts_a_folder_without_a_manifest(self):
        folder = self.user / "Research" / "Paper notes"
        folder.mkdir(parents=True)
        opened = self.client.post("/blueprints/projects/open", json={"folder": str(folder)})
        self.assertEqual(opened.status_code, 200, opened.text)
        self.assertEqual((opened.json()["name"], opened.json()["folder"]), ("Paper notes", str(folder)))
        self.assertEqual(projects.read_manifest(folder)["id"], opened.json()["id"])
        again = self.client.post("/blueprints/projects/open", json={"folder": str(folder)})
        self.assertEqual(again.json()["id"], opened.json()["id"])  # Opening twice finds the same project.
        other = self.user / "Other" / "Paper notes"
        other.mkdir(parents=True)
        third = self.client.post("/blueprints/projects/open", json={"folder": str(other)})
        self.assertEqual(third.json()["name"], "Paper notes (2)")
        for bad in (str(self.user / "missing"), "relative", str(self.home)):
            with self.subTest(folder=bad):
                self.assertEqual(self.client.post("/blueprints/projects/open", json={"folder": bad}).status_code, 422)

    def test_open_with_an_unknown_manifest_creates_a_project(self):
        folder = self.user / "Shared"
        projects.prepare_folder(folder, "f" * 32, "From a friend")
        opened = self.client.post("/blueprints/projects/open", json={"folder": str(folder)}).json()
        self.assertEqual(opened["name"], "From a friend")
        self.assertEqual(projects.read_manifest(folder)["id"], opened["id"])

    def test_delete_keeps_the_folder_and_moves_workflows_home(self):
        project = self.create()
        saved = self.save_in(project["id"])
        response = self.client.delete(f"/blueprints/projects/{project['id']}")
        self.assertEqual(response.status_code, 204, response.text)
        self.assertTrue(Path(project["folder"]).is_dir())
        workflows = self.listing()["My workflows"]["id"]
        self.assertEqual(blueprint_runner().store.project_of(saved["id"]), workflows)
        self.assertNotIn("Ticket triage", self.listing())

    def test_builtins_cannot_be_deleted(self):
        for name in ("My workflows", "Examples"):
            with self.subTest(name=name):
                response = self.client.delete(f"/blueprints/projects/{self.listing()[name]['id']}")
                self.assertEqual(response.status_code, 409, response.text)

    def test_delete_during_an_active_run_conflicts(self):
        project = self.create()
        folder = Path(project["folder"])
        (folder / "inbox").mkdir()
        (folder / "inbox" / "a.txt").write_text("hello")
        saved = self.save_in(project["id"], inbox_graph())
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"folder": "inbox", "only": ["a.txt"]}})
        self.assertEqual(response.status_code, 202, response.text)
        path = f"/blueprints/runs/{response.json()['id']}"
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline and not self.client.get(path + "/approvals").json():
            time.sleep(0.02)  # Waiting on an approval: the run is active.
        conflict = self.client.delete(f"/blueprints/projects/{project['id']}")
        self.assertEqual(conflict.status_code, 409, conflict.text)
        self.client.post(path + "/cancel")
        self.approve_until_done(response)
        self.assertEqual(self.client.delete(f"/blueprints/projects/{project['id']}").status_code, 204)

    def test_my_workflows_run_creates_its_folder_as_before(self):
        saved = self.save(inbox_graph())
        workspace = self.home / "tool-workspace"
        __import__("shutil").rmtree(workspace, ignore_errors=True)
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"folder": ".", "only": []}})
        self.assertEqual(response.status_code, 202, response.text)
        self.assertTrue(workspace.is_dir())
        self.client.post(f"/blueprints/runs/{response.json()['id']}/cancel")
        self.approve_until_done(response)


def child_graph(name="Child"):
    return blueprint(
        node("request", "input", "input", outputs={"value": STRING}),
        node("result", "output", "output", inputs={"value": STRING}, outputs={"value": STRING}),
        edges=[edge("request", "result")], name=name)


def parent_graph(child):
    return blueprint(
        node("request", "input", "input", outputs={"value": STRING}),
        node("call", "workflow", "run-blueprint", inputs={"request": STRING}, outputs={"result": STRING},
             blueprint_id=child["id"], revision=child["revision"]),
        node("result", "output", "output", inputs={"value": STRING}, outputs={"value": STRING}),
        edges=[edge("request", "call", in_port="request"), edge("call", "result", out_port="result")],
        name="Parent")


class ProjectArchiveTests(ProjectApiTestCase):
    def export(self, project_id):
        response = self.client.get(f"/blueprints/projects/{project_id}/export")
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(response.headers["content-type"], "application/zip")
        path = self.user / f"export-{project_id}.zip"
        path.write_bytes(response.content)
        return path

    def import_zip(self, path, status=201):
        response = self.client.post("/blueprints/projects/import", json={"path": str(path)})
        self.assertEqual(response.status_code, status, response.text)
        return response.json()

    def test_unreadable_archives_say_why(self):
        project = self.create()
        (Path(project["folder"]) / "a.txt").write_text("hello " * 100)
        self.save_in(project["id"], child_graph())
        good = self.export(project["id"]).read_bytes()

        def patched(change):
            """Every entry's flag bits or compression method, in the local headers and the central directory."""
            data = bytearray(good)
            for signature, offset in ((b"PK\x03\x04", 6), (b"PK\x01\x02", 8)):
                at = data.find(signature)
                while at >= 0:
                    change(data, at + offset)
                    at = data.find(signature, at + 4)
            return bytes(data)

        def encrypt(data, at):
            data[at] |= 1

        def unsupported(data, at):
            data[at + 2:at + 4] = (97).to_bytes(2, "little")

        with zipfile.ZipFile(self.user / f"export-{project['id']}.zip") as archive:
            entry = archive.getinfo("files/a.txt")
        start = entry.header_offset + 30 + len(entry.filename)   # Its compressed bytes.
        damaged = good[:start] + b"\xff" * entry.compress_size + good[start + entry.compress_size:]
        deep = self.user / "deep.zip"
        with zipfile.ZipFile(deep, "w") as archive:
            archive.writestr("magnite-project.json", "[" * 200000)
        nested = self.user / "nested.zip"
        with zipfile.ZipFile(nested, "w") as archive:
            archive.writestr("magnite-project.json", '{"magnite_project": 1, "name": "x"}')
            archive.writestr("workflows/a.json", "[" * 200000)
        listed = self.client.get("/blueprints/projects").json()
        before = sorted(p.name for p in (self.user / "Magnite" / "projects").iterdir())
        cases = {"encrypted": (patched(encrypt), "password"), "unsupported": (patched(unsupported), "compression"),
                 "damaged": (damaged, "damaged"), "cut short": (good[:len(good) // 2], "zip"),
                 "deep manifest": (deep.read_bytes(), ""), "deep workflow": (nested.read_bytes(), "")}
        for name, (data, reason) in cases.items():
            with self.subTest(name):
                path = self.user / "bad.zip"
                path.write_bytes(data)
                detail = self.import_zip(path, status=422)["detail"]
                self.assertIn("cannot be imported", detail)
                self.assertIn(reason, detail)
        self.assertEqual(sorted(p.name for p in (self.user / "Magnite" / "projects").iterdir()), before)
        self.assertEqual(self.client.get("/blueprints/projects").json(), listed)

    def test_round_trip_keeps_workflows_and_files(self):
        project = self.create(description="Sort mail", tint="purple")
        folder = Path(project["folder"])
        (folder / "inbox" / "deep").mkdir(parents=True)
        (folder / "inbox" / "deep" / "a.txt").write_text("hello")
        (folder / "labels.csv").write_text("a,b\n")
        child = self.save_in(project["id"], child_graph())
        self.save_in(project["id"], parent_graph(child))
        archive = self.export(project["id"])
        with zipfile.ZipFile(archive) as zf:
            names = set(zf.namelist())
        self.assertIn("magnite-project.json", names)
        self.assertIn("files/inbox/deep/a.txt", names)
        self.assertNotIn("files/magnite-project.json", names)
        self.assertIn(f"workflows/{child['id']}.json", names)

        imported = self.import_zip(archive)
        self.assertEqual((imported["name"], imported["description"], imported["tint"]),
                         ("Ticket triage (2)", "Sort mail", "purple"))
        self.assertNotEqual(imported["id"], project["id"])
        new_folder = Path(imported["folder"])
        self.assertEqual(new_folder, self.user / "Magnite" / "projects" / "ticket-triage-2")
        self.assertEqual((new_folder / "inbox" / "deep" / "a.txt").read_text(), "hello")
        self.assertEqual((new_folder / "labels.csv").read_text(), "a,b\n")
        self.assertEqual(projects.read_manifest(new_folder)["id"], imported["id"])
        self.assertEqual(sorted(w["name"] for w in imported["workflows"]), ["Child", "Parent"])
        new_ids = {w["name"]: w["id"] for w in imported["workflows"]}
        self.assertNotIn(child["id"], new_ids.values())
        parent = self.client.get(f"/blueprints/{new_ids['Parent']}").json()["blueprint"]
        call = next(n for n in parent["nodes"] if n["id"] == "call")
        self.assertEqual((call["blueprint_id"], call["revision"]), (new_ids["Child"], 1))

    def test_symlinks_are_not_exported(self):
        project = self.create()
        folder = Path(project["folder"])
        (self.user / "secret.txt").write_text("outside")
        try:
            (folder / "link.txt").symlink_to(self.user / "secret.txt")
        except (OSError, NotImplementedError):
            self.skipTest("symlinks are not available")
        with zipfile.ZipFile(self.export(project["id"])) as zf:
            self.assertNotIn("files/link.txt", zf.namelist())

    @unittest.skipIf(os.name == "nt", "Windows file names cannot contain a colon")
    def test_names_with_a_colon_round_trip(self):
        project = self.create()
        (Path(project["folder"]) / "meeting 10:30.txt").write_text("notes")
        imported = self.import_zip(self.export(project["id"]))
        self.assertEqual((Path(imported["folder"]) / "meeting 10:30.txt").read_text(), "notes")

    @unittest.skipIf(os.name == "nt", "Windows file names cannot contain a backslash")
    def test_export_refuses_names_import_cannot_restore(self):
        project = self.create()
        (Path(project["folder"]) / "a\\b.txt").write_text("x")
        response = self.client.get(f"/blueprints/projects/{project['id']}/export")
        self.assertEqual(response.status_code, 422, response.text)
        self.assertIn("a\\b.txt", response.json()["detail"])

    def test_files_dated_before_1980_export(self):
        project = self.create()
        old = Path(project["folder"]) / "old.txt"
        old.write_text("from an archive")
        os.utime(old, (0, 0))
        with zipfile.ZipFile(self.export(project["id"])) as zf:
            self.assertEqual(zf.read("files/old.txt"), b"from an archive")

    def test_too_large_a_folder_is_refused(self):
        project = self.create()
        (Path(project["folder"]) / "big.bin").write_bytes(b"x" * 2048)
        with patch.object(projects, "ARCHIVE_LIMIT", 1024):
            response = self.client.get(f"/blueprints/projects/{project['id']}/export")
        self.assertEqual(response.status_code, 413, response.text)
        self.assertIn("MB", response.json()["detail"])

    def test_missing_project_and_missing_folder(self):
        self.assertEqual(self.client.get("/blueprints/projects/nope/export").status_code, 404)
        project = self.create()
        self.save_in(project["id"], child_graph())
        __import__("shutil").rmtree(project["folder"])
        with zipfile.ZipFile(self.export(project["id"])) as zf:
            self.assertEqual([n for n in zf.namelist() if n.startswith("files/")], [])

    def write_zip(self, members, name="crafted.zip"):
        path = self.user / name
        with zipfile.ZipFile(path, "w") as zf:
            for member, data in members.items():
                zf.writestr(member, data)
        return path

    def manifest(self, name="Crafted"):
        return json.dumps({"magnite_project": 1, "id": "c" * 32, "name": name})

    def test_path_traversal_is_refused_and_nothing_is_written(self):
        before = self.listing()
        for bad in ("files/../evil.txt", "../evil.txt", "/abs/evil.txt", "files/a\\..\\evil.txt"):
            with self.subTest(member=bad):
                path = self.write_zip({"magnite-project.json": self.manifest(), bad: "x"})
                response = self.import_zip(path, status=422)
                self.assertIn("detail", response)
        self.assertFalse((self.user / "evil.txt").exists())
        self.assertFalse((self.user / "Magnite" / "projects" / "crafted").exists())
        self.assertEqual(list(self.listing()), list(before))

    def test_bad_archives_are_refused(self):
        not_zip = self.user / "not.zip"
        not_zip.write_text("plain text")
        cases = {
            "not a zip": not_zip,
            "no manifest": self.write_zip({"files/a.txt": "x"}, "a.zip"),
            "bad workflow": self.write_zip({"magnite-project.json": self.manifest(),
                                            "workflows/x.json": "{\"version\": 1}"}, "b.zip"),
            "missing file": self.user / "missing.zip",
        }
        for label, path in cases.items():
            with self.subTest(case=label):
                self.import_zip(path, status=422)
        self.assertFalse((self.user / "Magnite" / "projects" / "crafted").exists())
        self.assertNotIn("Crafted", self.listing())

    def test_import_name_clash_gets_a_suffix(self):
        self.create("Crafted")
        imported = self.import_zip(self.write_zip({"magnite-project.json": self.manifest(),
                                                   "files/notes/a.txt": "hi"}))
        self.assertEqual(imported["name"], "Crafted (2)")
        self.assertEqual((Path(imported["folder"]) / "notes" / "a.txt").read_text(), "hi")

    def test_oversized_archive_is_refused(self):
        path = self.write_zip({"magnite-project.json": self.manifest(), "files/big.bin": b"x" * 4096})
        with patch.object(projects, "ARCHIVE_LIMIT", 1024):
            self.import_zip(path, status=413)
        self.assertNotIn("Crafted", self.listing())


class ProjectExampleTests(ProjectApiTestCase):
    def test_seeded_examples_belong_to_examples(self):
        saved = self.client.post("/blueprints/examples").json()["saved"]
        self.assertEqual(len(saved), 9)
        listing = self.listing()
        self.assertEqual(listing["Examples"]["workflow_count"], 9)
        self.assertEqual(listing["My workflows"]["workflow_count"], 0)
        store = blueprint_runner().store
        examples = listing["Examples"]["id"]
        self.assertTrue(all(store.project_of(blueprint_id) == examples for blueprint_id in store.seeded().values()))

    def test_builtin_project_runs_keep_the_tool_workspace(self):
        # The seeded examples name paths such as examples/inbox from the tool workspace.
        workspace = self.home / "tool-workspace"
        (workspace / "inbox").mkdir(parents=True)
        saved = self.save(inbox_graph())
        examples = self.listing()["Examples"]["id"]
        self.client.put(f"/blueprints/{saved['id']}/project", json={"project_id": examples})
        response = self.client.post(f"/blueprints/{saved['id']}/runs", json={
            "mode": "local", "revision": saved["revision"], "inputs": {"folder": "inbox", "only": []}})
        self.assertEqual(response.status_code, 202, response.text)
        run = self.client.get(f"/blueprints/runs/{response.json()['id']}").json()
        self.assertEqual(run["snapshot"]["request"]["working_directory"], str(workspace))
        self.client.post(f"/blueprints/runs/{response.json()['id']}/cancel")
        self.approve_until_done(response)

    def test_templates_are_listed(self):
        response = self.client.get("/blueprints/projects/templates")
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(response.json(), [
            {"id": "ask", "name": "Ask my documents", "workflows": 1, "needs": ["documents", "model_id"]},
            {"id": "a", "name": "Summarize one file", "workflows": 1, "needs": []},
            {"id": "b", "name": "Literature table", "workflows": 2, "needs": []},
            {"id": "c", "name": "Support inbox triage", "workflows": 6, "needs": []}])

    def register_model(self):
        return test_blueprints.BlueprintApiTests.register_model(self)

    def knowledge(self, *documents):
        store = SimpleNamespace(list_documents=lambda: [SimpleNamespace(id=item) for item in documents])
        return patch("backend.rag.store.get_rag_store", return_value=store)

    def refused(self, **fields):
        before = set(self.listing())
        folder = self.home / "refused"
        response = self.client.post("/blueprints/projects",
                                    json={"name": "Contracts", "folder": str(folder), "template": "ask", **fields})
        self.assertEqual(response.status_code, 422, response.text)
        self.assertEqual(set(self.listing()), before)
        self.assertFalse(folder.exists())
        return response.text

    def test_ask_my_documents_is_ready_to_run(self):
        self.register_model()
        with self.knowledge("doc-1", "doc-2"):
            created = self.create("Contracts", template="ask", documents=["doc-2"], model_id=MODEL_ID)
        self.assertEqual([w["name"] for w in created["workflows"]], ["Ask my documents"])
        saved = self.client.get(f"/blueprints/{created['workflows'][0]['id']}").json()
        nodes = {item["id"]: item for item in saved["blueprint"]["nodes"]}
        self.assertEqual([item["kind"] for item in nodes.values()], ["input", "knowledge", "model", "output"])
        self.assertEqual(nodes["passages"]["documents"], ["doc-2"])
        self.assertEqual(nodes["reply"]["binding"]["model_id"], MODEL_ID)
        wires = {(e["source"]["node"], e["target"]["node"], e["target"]["port"]) for e in saved["blueprint"]["edges"]}
        self.assertEqual(wires, {("question", "passages", "query"), ("question", "reply", "question"),
                                 ("passages", "reply", "passages"), ("reply", "answer", "value")})
        passages = ([{"document": "contract", "document_id": "doc-2", "chunk": 0, "text": "It ends in May.",
                      "score": 0.8}], "[1] contract: It ends in May.")
        seen = {}

        class Session:
            def generate(self, item, inputs, bindings, stop, feedback=()):
                seen.update(inputs)
                return {"answer": "In May."}

            def close(self):
                pass

        with patch("backend.blueprints.execute.search", return_value=passages) as search, \
                patch("backend.blueprints.runner.BlueprintSession", Session), \
                patch("backend.blueprints.runner.check_runtime", return_value={}):
            started = self.client.post(f"/blueprints/{saved['id']}/runs", json={
                "mode": "local", "revision": 1, "inputs": {"question": "When does it end?"}})
            self.assertEqual(started.status_code, 202, started.text)
            run, _ = test_blueprints.BlueprintApiTests.terminal(self, f"/blueprints/runs/{started.json()['id']}")
        self.assertEqual(run["results"], {"answer": "In May."}, run.get("error"))
        self.assertEqual(search.call_args.args, ("When does it end?", None, None, ["doc-2"]))
        self.assertEqual(seen, {"question": "When does it end?", "passages": "[1] contract: It ends in May."})

    def test_ask_my_documents_checks_its_choices_before_making_anything(self):
        self.register_model()
        with self.knowledge("doc-1"):
            self.assertIn("document", self.refused(model_id=MODEL_ID))
            self.assertIn("model", self.refused(documents=["doc-1"]))
            self.refused(documents=[], model_id=MODEL_ID)
            self.assertIn("no longer in Knowledge", self.refused(documents=["doc-1", "gone"], model_id=MODEL_ID))
            self.assertIn("not registered", self.refused(documents=["doc-1"], model_id="huggingface:none"))
            self.refused(template="a", documents=["doc-1"])
            (self.home / "model-snapshot" / "modules.json").write_text("[]", encoding="utf-8")
            self.assertIn("cannot write text", self.refused(documents=["doc-1"], model_id=MODEL_ID))

    def test_checkpoints_say_which_can_write_text(self):
        def listed():
            # The machine's own Hugging Face cache is listed too.
            return next(m["generates"] for m in self.client.get("/blueprints/checkpoints").json() if m["id"] == MODEL_ID)

        weights = self.register_model()
        self.assertIs(listed(), True)
        (weights / "modules.json").write_text("[]", encoding="utf-8")
        self.assertIs(listed(), False)

    def test_template_c_copies_six_linked_workflows_and_samples(self):
        self.client.post("/blueprints/examples")
        seeded = set(blueprint_runner().store.seeded().values())
        created = self.create("Inbox", template="c")
        names = {w["name"]: w["id"] for w in created["workflows"]}
        self.assertEqual(len(names), 6)
        self.assertTrue(set(names.values()).isdisjoint(seeded))
        process = self.client.get(f"/blueprints/{names['Example C · Process one email']}").json()["blueprint"]
        children = {(n["blueprint_id"], n["revision"]) for n in process["nodes"] if n["kind"] == "workflow"}
        self.assertEqual(children, {(names["Example C · Triage one email"], 1), (names["Example C · Apply rules"], 1),
                                    (names["Example C · Answer one email"], 1)})
        morning = self.client.get(f"/blueprints/{names['Example C · Morning inbox']}").json()["blueprint"]
        self.assertIn(names["Example C · Process one email"],
                      {n.get("blueprint_id") for n in morning["nodes"] if n["kind"] == "workflow"})
        folder = Path(created["folder"])
        self.assertTrue((folder / "examples" / "inbox" / "001-double-charge.txt").is_file())
        self.assertTrue((folder / "examples" / "scripts" / "notify.sh").is_file())
        self.assertFalse((folder / "examples" / "papers").exists())
        cases = self.client.get(f"/blueprints/{names['Example C · Triage one email']}/evaluation-cases").json()
        self.assertEqual(len(cases["cases"]), 3)
        self.assertEqual(self.listing()["Examples"]["workflow_count"], 9)  # The examples themselves are untouched.

    def test_template_a_and_b(self):
        first = self.create("Summaries", template="a")
        self.assertEqual([w["name"] for w in first["workflows"]], ["Example A · Summarize one file"])
        self.assertTrue((Path(first["folder"]) / "examples" / "documents" / "report.md").is_file())
        second = self.create("Reading", template="b")
        names = {w["name"]: w["id"] for w in second["workflows"]}
        table = self.client.get(f"/blueprints/{names['Example B · Literature table']}").json()["blueprint"]
        self.assertEqual({(n["blueprint_id"], n["revision"]) for n in table["nodes"] if n["kind"] == "workflow"},
                         {(names["Example B · Read one paper"], 1)})
        self.assertEqual(self.client.post("/blueprints/projects", json={"name": "X", "template": "d"}).status_code, 422)


if __name__ == "__main__":
    unittest.main()
