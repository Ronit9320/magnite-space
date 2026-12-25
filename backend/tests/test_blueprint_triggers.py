"""Triggers: schedules, folder watches, and the standing approvals their runs carry."""

from __future__ import annotations

from datetime import datetime, timedelta, timezone
import time
import unittest
from unittest.mock import patch

from backend.blueprints.triggers import Trigger
from backend.routes.blueprints import blueprint_runner
from test_blueprints import blueprint, edge, node
from test_blueprint_workflows import WorkflowTestCase

S = {"type": "string"}
A = {"type": "array"}
NAMES = {"type": "array", "items": S}


def echo_graph():
    return blueprint(node("note", "input", "input", outputs={"value": S}),
                     node("result", "output", "output", inputs={"value": S}, outputs={"value": S}),
                     edges=[edge("note", "result")], name="Echo")


def inbox_graph(overwrite=False):
    return blueprint(
        node("folder", "input", "input", outputs={"value": S}, input_type="folder"),
        node("only", "input", "input", outputs={"value": NAMES}),
        node("read", "files", "read-files", inputs={"folder": S, "names": NAMES}, outputs={"files": A},
             pattern="*.txt"),
        node("path", "transform", "constant", outputs={"value": S}, parameters={"value": "out/report.json"}),
        node("write", "files", "write-file", inputs={"value": A, "path": S}, outputs={"receipt": {"type": "object"}},
             format="json", overwrite=overwrite, keep_both=not overwrite),
        node("result", "output", "output", inputs={"value": {"type": "object"}}, outputs={"value": {"type": "object"}}),
        edges=[edge("folder", "read", in_port="folder"), edge("only", "read", in_port="names"),
               edge("read", "write", out_port="files"), edge("path", "write", in_port="path"),
               edge("write", "result", out_port="receipt")], name="Inbox")


class TriggerTestCase(WorkflowTestCase):
    def put(self, saved, settings):
        return self.client.put(f"/blueprints/{saved['id']}/trigger", json=settings)

    def trigger(self, saved) -> Trigger:
        return Trigger.model_validate_json(blueprint_runner().store.trigger(saved["id"]))

    def store(self, trigger: Trigger):
        blueprint_runner().store.put_trigger(trigger.blueprint_id, trigger.model_dump_json())

    def tick(self, at):
        return blueprint_runner().scheduler.tick(at)

    def run_of(self, run_id, timeout=8):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            run = self.client.get(f"/blueprints/runs/{run_id}").json()
            if run["status"] not in ("queued", "running"):
                return run
            time.sleep(0.02)
        self.fail("The run did not finish")


class ScheduleTests(TriggerTestCase):
    def test_every_n_minutes_runs_when_due_with_the_saved_inputs(self):
        saved = self.save(echo_graph())
        response = self.put(saved, {"kind": "schedule", "schedule": {"every_minutes": 30}, "inputs": {"note": "hi"}})
        self.assertEqual(response.status_code, 200, response.text)
        created = self.trigger(saved).created_at
        self.assertEqual(self.tick(created + timedelta(minutes=10)), [])
        started = self.tick(created + timedelta(minutes=31))
        self.assertEqual(len(started), 1)
        run = self.run_of(started[0])
        self.assertEqual((run["status"], run["results"]["result"]), ("passed", "hi"))
        self.assertEqual(self.tick(created + timedelta(minutes=40)), [])

    def test_a_daily_time_missed_while_closed_runs_once(self):
        saved = self.save(echo_graph())
        self.put(saved, {"kind": "schedule", "schedule": {"daily_at": "07:00"}, "inputs": {"note": "morning"}})
        trigger = self.trigger(saved)
        local = datetime.now().astimezone()
        seven = local.replace(hour=7, minute=0, second=0, microsecond=0)
        trigger.created_at = (seven - timedelta(days=2)).astimezone(timezone.utc)
        self.store(trigger)
        at = (seven + timedelta(hours=3)).astimezone(timezone.utc)
        started = self.tick(at)
        self.assertEqual(len(started), 1)
        self.run_of(started[0])
        self.assertEqual(self.tick(at + timedelta(minutes=5)), [])

    def test_mistakes_are_reported_when_saved(self):
        saved = self.save(echo_graph())
        missing = self.put(saved, {"kind": "schedule", "schedule": {"every_minutes": 30}})
        self.assertEqual(missing.status_code, 422)
        self.assertIn("note", missing.text)
        self.assertEqual(self.put(saved, {"kind": "schedule", "schedule": {"every_minutes": 1},
                                          "inputs": {"note": "x"}}).status_code, 422)
        self.assertEqual(self.put(saved, {"kind": "schedule", "schedule": {"daily_at": "7am"},
                                          "inputs": {"note": "x"}}).status_code, 422)
        self.assertEqual(self.client.get(f"/blueprints/{saved['id']}/trigger").status_code, 404)

    def test_deleting_the_trigger_stops_it(self):
        saved = self.save(echo_graph())
        self.put(saved, {"kind": "schedule", "schedule": {"every_minutes": 5}, "inputs": {"note": "x"}})
        self.assertEqual(self.client.delete(f"/blueprints/{saved['id']}/trigger").status_code, 204)
        self.assertEqual(self.tick(datetime.now(timezone.utc) + timedelta(days=1)), [])


class DaylightSavingTests(unittest.TestCase):
    @unittest.skipUnless(hasattr(time, "tzset"), "switching the local time zone needs time.tzset (POSIX)")
    def test_a_daily_time_runs_once_across_the_autumn_change(self):
        import os
        from unittest.mock import patch
        from backend.blueprints.triggers import Schedule, TriggerSettings, due

        with patch.dict(os.environ, {"TZ": "Europe/Berlin"}):
            time.tzset()
            try:
                settings = TriggerSettings(kind="schedule", schedule=Schedule(daily_at="09:00"))
                last = datetime(2026, 10, 24, 7, 0, tzinfo=timezone.utc)  # 09:00 CEST
                trigger = Trigger(blueprint_id="b", settings=settings, created_at=last, working_directory="/",
                                  last_run_at=last)
                early = datetime(2026, 10, 25, 1, 30, tzinfo=timezone.utc)  # 02:30 CET, after the change
                self.assertFalse(due(trigger, early))
                self.assertTrue(due(trigger, datetime(2026, 10, 25, 8, 0, 30, tzinfo=timezone.utc)))  # 09:00 CET
            finally:
                time.tzset()


class FolderTriggerTests(TriggerTestCase):
    def setUp(self):
        super().setUp()
        self.work = self.home / "tool-workspace"
        (self.work / "inbox").mkdir(parents=True)
        (self.work / "out").mkdir()
        (self.work / "inbox" / "old.txt").write_text("already here")

    def settings(self, **extra):
        return {"kind": "folder", "watch": {"folder": "inbox", "pattern": "*.txt", "settle_s": 5},
                "folder_input": "folder", "names_input": "only", **extra}

    def test_only_new_settled_files_run_with_standing_approvals(self):
        saved = self.save(inbox_graph())
        response = self.put(saved, self.settings(allow_read=True, allow_write_in="out"))
        self.assertEqual(response.status_code, 200, response.text)
        self.assertEqual([grant["kind"] for grant in response.json()["standing"]], ["read-files", "write"])
        now = datetime.now(timezone.utc)
        self.assertEqual(self.tick(now), [])  # Nothing new.
        (self.work / "inbox" / "new.txt").write_text("hello")
        self.assertEqual(self.tick(now), [])  # Seen, still settling.
        started = self.tick(now + timedelta(seconds=6))
        self.assertEqual(len(started), 1, self.trigger(saved).model_dump())
        run = self.run_of(started[0])
        self.assertEqual(run["status"], "passed", run.get("error"))
        self.assertEqual(run["snapshot"]["request"]["inputs"]["only"], ["new.txt"])
        written = (self.work / "out" / "report.json").read_text()
        self.assertIn("hello", written)
        self.assertNotIn("already here", written)
        approvals = self.client.get(f"/blueprints/runs/{started[0]}/approvals").json()
        self.assertEqual([(a["kind"], a["decision"]) for a in approvals],
                         [("read-files", "standing"), ("write", "standing")])
        self.assertEqual(self.tick(now + timedelta(seconds=20)), [])  # Handled once.

    def test_actions_outside_the_standing_approvals_wait_for_a_person(self):
        saved = self.save(inbox_graph())
        self.put(saved, self.settings(allow_read=True))
        now = datetime.now(timezone.utc)
        (self.work / "inbox" / "new.txt").write_text("hello")
        self.tick(now)
        started = self.tick(now + timedelta(seconds=6))
        path = f"/blueprints/runs/{started[0]}"
        deadline = time.monotonic() + 8
        pending = []
        while not pending and time.monotonic() < deadline:
            pending = [a for a in self.client.get(path + "/approvals").json() if a["status"] == "pending"]
            time.sleep(0.02)
        self.assertEqual(pending[0]["kind"], "write")
        expires = datetime.fromisoformat(pending[0]["expires_at"])
        self.assertGreater(expires - datetime.fromisoformat(pending[0]["created_at"]), timedelta(hours=11))
        self.client.post(path + "/cancel")

    def test_replacing_a_file_always_asks(self):
        saved = self.save(inbox_graph(overwrite=True))
        (self.work / "out" / "report.json").write_text("old")
        self.put(saved, self.settings(allow_read=True, allow_write_in="out"))
        now = datetime.now(timezone.utc)
        (self.work / "inbox" / "new.txt").write_text("hello")
        self.tick(now)
        started = self.tick(now + timedelta(seconds=6))
        path = f"/blueprints/runs/{started[0]}"
        deadline = time.monotonic() + 8
        pending = []
        while not pending and time.monotonic() < deadline:
            pending = [a for a in self.client.get(path + "/approvals").json() if a["status"] == "pending"]
            time.sleep(0.02)
        self.assertEqual(pending[0]["kind"], "write")  # The graph overwrites report.json: a person decides.
        self.client.post(path + "/cancel")

    def test_output_folder_inside_the_watched_folder_is_refused(self):
        saved = self.save(inbox_graph())
        (self.work / "inbox" / "done").mkdir()
        response = self.put(saved, self.settings(allow_write_in="inbox/done"))
        self.assertEqual(response.status_code, 422)
        self.assertIn("outside the watched folder", response.text)

    def test_a_missing_folder_keeps_what_was_handled(self):
        saved = self.save(inbox_graph())
        self.put(saved, self.settings(allow_read=True))
        inbox = self.work / "inbox"
        inbox.rename(self.work / "away")
        self.assertEqual(self.tick(datetime.now(timezone.utc)), [])
        trigger = self.trigger(saved)
        self.assertIn("not available", trigger.last_error)
        self.assertIn("old.txt", trigger.seen)
        (self.work / "away").rename(inbox)
        now = datetime.now(timezone.utc)
        self.assertEqual(self.tick(now) + self.tick(now + timedelta(seconds=10)), [])  # old.txt is not new.

    def test_folder_input_must_take_text_and_exist(self):
        saved = self.save(inbox_graph())
        self.assertEqual(self.put(saved, self.settings(watch={"folder": "missing"})).status_code, 422)
        self.assertEqual(self.put(saved, self.settings(folder_input="only", names_input=None,
                                                       inputs={"folder": "x"})).status_code, 422)


class WaitingRunTests(TriggerTestCase):
    """A scheduled run that waits for a person gives up its turn; the others go on."""

    def setUp(self):
        super().setUp()
        self.work = self.home / "tool-workspace"
        (self.work / "out").mkdir(parents=True)
        (self.work / "inbox").mkdir()

    def scheduled(self, graph, inputs):
        saved = self.save(graph)
        response = self.put(saved, {"kind": "schedule", "schedule": {"every_minutes": 5}, "inputs": inputs})
        self.assertEqual(response.status_code, 200, response.text)
        return saved

    def pending(self, run_id):
        path = f"/blueprints/runs/{run_id}/approvals"
        deadline = time.monotonic() + 8
        while time.monotonic() < deadline:
            if found := [a for a in self.client.get(path).json() if a["status"] == "pending"]:
                return found[0]
            time.sleep(0.02)
        self.fail("No approval was asked for")

    def decide(self, run_id, kind="approve_once"):
        item = self.pending(run_id)
        response = self.client.post(f"/blueprints/runs/{run_id}/approvals/{item['id']}/decision",
                                    json={"decision": kind, "fingerprint": item["fingerprint"]})
        self.assertEqual(response.status_code, 200, response.text)

    def test_a_waiting_run_does_not_hold_the_others(self):
        waiting = self.scheduled(inbox_graph(), {"folder": "inbox", "only": []})
        later = datetime.now(timezone.utc) + timedelta(minutes=6)
        first = self.tick(later)[0]
        self.pending(first)
        quick = self.scheduled(echo_graph(), {"note": "hi"})
        started = self.tick(later + timedelta(minutes=6))
        self.assertEqual(len(started), 1)            # The waiting trigger does not start again.
        self.assertEqual(self.run_of(started[0])["status"], "passed")
        self.assertEqual(self.client.get(f"/blueprints/runs/{first}").json()["status"], "running")
        self.decide(first)                            # Read, then write.
        self.decide(first)
        self.assertEqual(self.run_of(first)["status"], "passed")
        self.assertTrue((self.work / "out" / "report.json").is_file())
        self.assertNotEqual(waiting["id"], quick["id"])

    def test_an_approved_run_waits_for_its_turn_and_acts_once(self):
        self.scheduled(inbox_graph(), {"folder": "inbox", "only": []})
        run_id = self.tick(datetime.now(timezone.utc) + timedelta(minutes=6))[0]
        self.pending(run_id)
        runner = blueprint_runner()
        with runner._turn:                            # Another scheduled run is working.
            self.decide(run_id)
            time.sleep(0.4)
            steps = self.client.get(f"/blueprints/runs/{run_id}").json()["steps"]
            self.assertEqual(next(s for s in steps if s["node_id"] == "read")["status"], "running")
        self.decide(run_id)
        self.assertEqual(self.run_of(run_id)["status"], "passed")
        self.assertFalse(runner._turn.locked())

    def test_cancelling_a_waiting_run_leaves_the_turn_free(self):
        self.scheduled(inbox_graph(), {"folder": "inbox", "only": []})
        run_id = self.tick(datetime.now(timezone.utc) + timedelta(minutes=6))[0]
        self.pending(run_id)
        self.client.post(f"/blueprints/runs/{run_id}/cancel")
        self.assertEqual(self.run_of(run_id)["status"], "cancelled")
        runner = blueprint_runner()
        deadline = time.monotonic() + 5
        while runner.has_active() and time.monotonic() < deadline:
            time.sleep(0.02)
        self.assertFalse(runner.has_active() or runner._turn.locked())

    def test_waiting_scheduled_runs_do_not_use_up_a_persons_queue(self):
        with patch("backend.blueprints.runner._MAX_ACTIVE", 1):
            self.scheduled(inbox_graph(), {"folder": "inbox", "only": []})
            run_id = self.tick(datetime.now(timezone.utc) + timedelta(minutes=6))[0]
            self.pending(run_id)
            echo = self.save(echo_graph())
            self.assertEqual(self.finish(self.start(echo, {"note": "mine"}))["status"], "passed")
        self.client.post(f"/blueprints/runs/{run_id}/cancel")
        self.run_of(run_id)

    def test_a_waiting_run_frees_its_model(self):
        self.scheduled(inbox_graph(), {"folder": "inbox", "only": []})
        with patch("backend.blueprints.runner.BlueprintSession") as session:
            run_id = self.tick(datetime.now(timezone.utc) + timedelta(minutes=6))[0]
            self.pending(run_id)
            deadline = time.monotonic() + 5
            while not session.return_value.close.called and time.monotonic() < deadline:
                time.sleep(0.02)
            session.return_value.close.assert_called()
            self.client.post(f"/blueprints/runs/{run_id}/cancel")
            self.run_of(run_id)


if __name__ == "__main__":
    unittest.main()
