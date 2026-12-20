"""Blueprint projects: the store tables, project folders and the /blueprints/projects routes."""
from __future__ import annotations

from contextlib import ExitStack
import os
from pathlib import Path
import sqlite3
import stat
import tempfile
import unittest
from unittest.mock import patch

from backend.blueprints import projects
from backend.blueprints.schemas import Blueprint
from backend.blueprints.store import BlueprintStore
from backend.database import connection
from test_blueprints import blueprint, edge, node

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
                    str(self.home / "models" / "new"), str(self.home), ""):
            with self.subTest(folder=bad), self.assertRaises(ValueError):
                projects.check_folder(bad)
        self.assertEqual(projects.check_folder(str(self.home / "tool-workspace" / "x")),
                         self.home / "tool-workspace" / "x")
        self.assertEqual(projects.check_folder(str(self.root / "new" / "deeper")), self.root / "new" / "deeper")
        self.assertEqual(projects.check_folder("~/Magnite/projects/a"), self.user / "Magnite" / "projects" / "a")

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


if __name__ == "__main__":
    unittest.main()
