"""Replay task 13's recognized screen sequence against the Korean Tales task graph."""

import json
import unittest
from pathlib import Path

RESOURCE = Path(__file__).resolve().parents[1] / "resource"
WAIT = "Tales@RA@PNS-SkipToCalc-CalcOrNextDay"
SETTLEMENT = "Tales@RA@PNS-FinishCalc"
START_TODAY = "Tales@RA@PNS-SkipToCalc-StartToday"
RETRIES = 20  # retry_times in the 2026-11-29 task 13 trace


class TalesTransitionTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        common = json.loads((RESOURCE / "tasks/RA/plugin/Tales.json").read_text())
        korean = json.loads((RESOURCE / "global/YoStarKR/resource/tasks/RA/Tales.json").read_text())
        cls.tasks = {name: common.get(name, {}) | korean.get(name, {}) for name in common.keys() | korean.keys()}

    def task(self, name):
        task = self.tasks[name]
        return self.task(task["baseTask"]) | task if "baseTask" in task else task

    def replay(self, screens):
        # Screens are matcher results, not pixels. Each successful JustReturn
        # dispatch starts a fresh ProcessTask retry budget on its next list.
        successors = self.task(WAIT)["next"]
        fallback = self.task(WAIT).get("onErrorNext")
        misses = clicks = 0
        for frame, screen in enumerate(screens, 1):
            for name in successors:
                task = self.task(name)
                if name != screen and task.get("algorithm") != "JustReturn":
                    continue
                clicks += task.get("action", "DoNothing").startswith("Click")
                if name != WAIT:
                    return name, frame, clicks
                misses = 0
                break
            else:
                misses += 1
                if misses > RETRIES:
                    if not fallback:
                        return "RetryFailed", frame, clicks
                    successors, fallback = fallback, None
                    misses = 0
        return "StillWaiting", len(screens), clicks

    def test_recorded_transitions(self):
        # The first recorded wait enters this dispatcher from NextDay.
        for target, waits, clicks in [(START_TODAY, (1, 4, 5), 1), (SETTLEMENT, (1, 2), 0)]:
            for count in waits:
                with self.subTest(target=target, waits=count):
                    self.assertEqual(self.replay([None] * (count - 1) + [target]), (target, count, clicks))

    def test_97_unrecognized_screens(self):
        self.assertEqual(self.replay([None] * 97), ("RetryFailed", 42, 0))
        recovery = "Tales@RA@PNS-RecoverSettlement"
        self.assertEqual(self.replay([None] * 21 + [recovery]), (recovery, 22, 0))

    def test_recovery_after_missed_day_transition(self):
        recovery = "Tales@RA@PNS-RecoverSettlement"
        for predecessor in (WAIT, "Tales@RA@PNS-SkipToCalc", START_TODAY, "Tales@RA@PNS-SkipToCalc-ConfirmToSkipDay"):
            self.assertEqual(self.task(predecessor)["onErrorNext"], [recovery])
        title = self.task(recovery)
        self.assertEqual(title["text"], ["생존주기완료"])
        self.assertTrue(title["fullMatch"])
        self.assertEqual(title.get("action", "DoNothing"), "DoNothing")
        for successor in title["next"]:
            self.assertFalse(self.task(successor)["cache"])
        self.assertFalse(title.get("onErrorNext"))

    def test_existing_screen_checks(self):
        self.assertEqual(self.task(WAIT)["next"], [SETTLEMENT, START_TODAY])
        self.assertEqual(self.task(SETTLEMENT)["algorithm"], "OcrDetect")
        self.assertEqual(self.task(SETTLEMENT)["text"], ["탭하여", "계", "속"])
        self.assertEqual(self.task(START_TODAY)["template"],
                         ["Tales@RA@StartTodayConfirmHollow.png", "Tales@RA@StartTodayConfirmYellow.png"])


if __name__ == "__main__":
    unittest.main()
