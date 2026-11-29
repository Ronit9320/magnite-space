"""The connections map between saved blueprints, and re-pinning or replacing a child from it."""

from __future__ import annotations

import unittest

from test_blueprint_workflows import WorkflowTestCase


class ConnectionTests(WorkflowTestCase):
    def setUp(self):
        super().setUp()
        self.assertEqual(self.client.post("/blueprints/examples").status_code, 200)
        self.ids = {item["name"]: item["id"] for item in self.client.get("/blueprints").json()}

    def map(self):
        response = self.client.get("/blueprints/connections")
        self.assertEqual(response.status_code, 200, response.text)
        return response.json()

    def link(self, parent, node_id):
        return next(link for link in self.map()["links"]
                     if link["parent_id"] == self.ids[parent] and link["node_id"] == node_id)

    def test_lists_every_call_between_the_examples(self):
        data = self.map()
        self.assertEqual(len(data["blueprints"]), 9)
        pairs = {(link["parent_id"], link["child_id"]) for link in data["links"]}
        process, morning = self.ids["Example C · Process one email"], self.ids["Example C · Morning inbox"]
        self.assertEqual(len(data["links"]), 5)
        self.assertIn((morning, process), pairs)
        self.assertIn((process, self.ids["Example C · Apply rules"]), pairs)
        self.assertTrue(all(link["status"] == "current" for link in data["links"]))
        by_id = {item["id"]: item for item in data["blueprints"]}
        self.assertEqual((by_id[process]["calls"], by_id[process]["called_by"]), (3, 1))

    def test_a_newer_child_shows_as_outdated_and_re_pinning_updates_it(self):
        rules_id = self.ids["Example C · Apply rules"]
        rules = self.client.get(f"/blueprints/{rules_id}").json()
        self.client.put(f"/blueprints/{rules_id}?expected_revision=1",
                        json={**rules["blueprint"], "name": "Example C · Apply rules (v2)"})
        link = self.link("Example C · Process one email", "rules_step")
        self.assertEqual((link["status"], link["pinned"], link["latest"]), ("outdated", 1, 2))
        process_id = self.ids["Example C · Process one email"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/rules_step/child?expected_revision=1",
                                   json={"blueprint_id": rules_id, "revision": 2})
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual(response.json()["revision"], 2)
        link = self.link("Example C · Process one email", "rules_step")
        self.assertEqual((link["status"], link["pinned"]), ("current", 2))
        # A request made from an older view of the caller is refused (an identical retry still succeeds).
        stale = self.client.put(f"/blueprints/{process_id}/nodes/rules_step/child?expected_revision=1",
                                json={"blueprint_id": rules_id, "revision": 1})
        self.assertEqual(stale.status_code, 409)

    def test_replacing_with_an_incompatible_child_explains_and_keeps_the_revision(self):
        process_id = self.ids["Example C · Process one email"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/rules_step/child?expected_revision=1",
                                   json={"blueprint_id": self.ids["Example A · Summarize one file"], "revision": 1})
        self.assertEqual(response.status_code, 422)
        self.assertIn("Open the blueprint", response.text)
        self.assertEqual(self.client.get(f"/blueprints/{process_id}").json()["revision"], 1)

    def test_a_call_that_would_loop_is_refused(self):
        process_id = self.ids["Example C · Process one email"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/triage_step/child?expected_revision=1",
                                   json={"blueprint_id": self.ids["Example C · Morning inbox"], "revision": 1})
        self.assertEqual(response.status_code, 422)
        self.assertIn("call each other", response.text)

    def test_a_deleted_child_shows_as_missing(self):
        self.client.delete(f"/blueprints/{self.ids['Example B · Read one paper']}?expected_revision=1")
        link = self.link("Example B · Literature table", "each")
        self.assertEqual((link["status"], link["latest"]), ("missing", None))


if __name__ == "__main__":
    unittest.main()
