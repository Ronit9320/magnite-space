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


    def test_a_child_with_too_many_outputs_is_refused_and_the_map_still_loads(self):
        from test_blueprints import blueprint, edge, node
        S = {"type": "string"}
        outputs = [node(f"out{i}", "output", "output", inputs={"value": S}, outputs={"value": S}) for i in range(17)]
        wide = self.save(blueprint(node("text", "input", "input", outputs={"value": S}), *outputs,
                                   edges=[edge("text", f"out{i}") for i in range(17)], name="Wide"))
        process_id = self.ids["Example C · Process one email"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/answer_step/child?expected_revision=1",
                                   json={"blueprint_id": wide["id"], "revision": 1})
        self.assertEqual(response.status_code, 422, response.text)
        self.assertEqual(self.client.get(f"/blueprints/{process_id}").status_code, 200)
        self.assertEqual(len(self.map()["blueprints"]), 10)

    def test_a_request_from_an_older_view_of_the_caller_is_a_conflict(self):
        process_id = self.ids["Example C · Process one email"]
        current = self.client.get(f"/blueprints/{process_id}").json()["blueprint"]
        for item in current["nodes"]:
            if item["id"] == "rules_step":
                item["name"] = "Rules, renamed"
        self.client.put(f"/blueprints/{process_id}?expected_revision=1", json=current)
        rules_id = self.ids["Example C · Apply rules"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/triage_step/child?expected_revision=1",
                                   json={"blueprint_id": rules_id, "revision": 1})
        self.assertIn(response.status_code, (409, 422))
        triage_id = self.ids["Example C · Triage one email"]
        triage = self.client.get(f"/blueprints/{triage_id}").json()["blueprint"]
        self.client.put(f"/blueprints/{triage_id}?expected_revision=1", json={**triage, "name": "Triage v2"})
        stale = self.client.put(f"/blueprints/{process_id}/nodes/triage_step/child?expected_revision=1",
                                json={"blueprint_id": triage_id, "revision": 2})
        self.assertEqual(stale.status_code, 409, stale.text)

    def test_pinning_the_same_revision_saves_nothing(self):
        process_id = self.ids["Example C · Process one email"]
        response = self.client.put(f"/blueprints/{process_id}/nodes/rules_step/child?expected_revision=1",
                                   json={"blueprint_id": self.ids["Example C · Apply rules"], "revision": 1})
        self.assertEqual((response.status_code, response.json()["revision"]), (200, 1))
        self.assertEqual(self.client.get(f"/blueprints/{process_id}").json()["revision"], 1)


if __name__ == "__main__":
    unittest.main()
