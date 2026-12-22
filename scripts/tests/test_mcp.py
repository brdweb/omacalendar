#!/usr/bin/env python3
"""Integration tests for scripts/omacalendar-mcp against a sandboxed daemon."""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
MCP_SCRIPT = ROOT / "scripts" / "omacalendar-mcp"


def _send(proc: subprocess.Popen[bytes], payload: dict) -> dict:
  assert proc.stdin is not None and proc.stdout is not None
  proc.stdin.write((json.dumps(payload) + "\n").encode("utf-8"))
  proc.stdin.flush()
  line = proc.stdout.readline()
  if not line:
    stderr = proc.stderr.read().decode("utf-8", errors="replace") if proc.stderr else ""
    raise AssertionError(f"MCP server exited unexpectedly; stderr={stderr}")
  return json.loads(line.decode("utf-8"))


class McpServerTest(unittest.TestCase):
  daemon_bin: str = ""

  def setUp(self) -> None:
    self.tmp = Path(tempfile.mkdtemp(prefix="omacalendar-mcp-test-"))
    for name in ("data", "config", "cache", "runtime"):
      d = self.tmp / name
      d.mkdir(mode=0o700)
    self.env = os.environ.copy()
    self.env["XDG_DATA_HOME"] = str(self.tmp / "data")
    self.env["XDG_CONFIG_HOME"] = str(self.tmp / "config")
    self.env["XDG_CACHE_HOME"] = str(self.tmp / "cache")
    self.env["XDG_RUNTIME_DIR"] = str(self.tmp / "runtime")
    self.env["QT_QPA_PLATFORM"] = "offscreen"
    self.env["DBUS_SESSION_BUS_ADDRESS"] = ""
    self.socket_path = self.tmp / "runtime" / "omacalendar" / "daemon.sock"
    self.daemon = subprocess.Popen(
        [self.daemon_bin],
        env=self.env,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    deadline = time.monotonic() + 10.0
    while time.monotonic() < deadline and not self.socket_path.exists():
      if self.daemon.poll() is not None:
        raise AssertionError("omacalendard exited early")
      time.sleep(0.05)
    self.assertTrue(self.socket_path.exists(), "daemon socket was not created")

  def tearDown(self) -> None:
    self.daemon.terminate()
    try:
      self.daemon.wait(timeout=5)
    except subprocess.TimeoutExpired:
      self.daemon.kill()
    shutil.rmtree(self.tmp, ignore_errors=True)

  def _start_mcp(self, *extra: str) -> subprocess.Popen[bytes]:
    return subprocess.Popen(
        [sys.executable, str(MCP_SCRIPT), "--socket", str(self.socket_path), *extra],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        env=self.env,
    )

  def test_read_only_gating_and_resources(self) -> None:
    proc = self._start_mcp()
    try:
      init = _send(proc, {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
      self.assertEqual(init["result"]["serverInfo"]["name"], "omacalendar-mcp")
      tools = _send(proc, {"jsonrpc": "2.0", "id": 2, "method": "tools/list"})["result"]["tools"]
      names = {t["name"] for t in tools}
      self.assertIn("get_today", names)
      self.assertIn("list_tasks", names)
      self.assertNotIn("create_event", names)
      self.assertNotIn("create_task", names)

      blocked = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 3,
              "method": "tools/call",
              "params": {"name": "create_task", "arguments": {"title": "Blocked"}},
          },
      )
      self.assertTrue(blocked["result"]["isError"])
      self.assertIn("read-only", blocked["result"]["content"][0]["text"])

      status = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 4,
              "method": "resources/read",
              "params": {"uri": "omacalendar://status"},
          },
      )
      parsed = json.loads(status["result"]["contents"][0]["text"])
      self.assertTrue(parsed["health"]["ok"])
    finally:
      proc.terminate()
      proc.wait(timeout=5)

  def test_allow_writes_round_trip(self) -> None:
    proc = self._start_mcp("--allow-writes")
    try:
      tools = _send(proc, {"jsonrpc": "2.0", "id": 1, "method": "tools/list"})["result"]["tools"]
      names = {t["name"] for t in tools}
      self.assertIn("create_event", names)
      self.assertIn("create_task", names)

      created = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 2,
              "method": "tools/call",
              "params": {
                  "name": "create_event",
                  "arguments": {
                      "summary": "MCP Meeting",
                      "allDay": True,
                      "startDate": "2026-12-25",
                  },
              },
          },
      )
      self.assertFalse(created["result"]["isError"], created)
      search = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 3,
              "method": "tools/call",
              "params": {"name": "search_events", "arguments": {"query": "MCP Meeting"}},
          },
      )
      self.assertFalse(search["result"]["isError"])
      self.assertIn("MCP Meeting", search["result"]["content"][0]["text"])

      task_res = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 4,
              "method": "tools/call",
              "params": {"name": "create_task", "arguments": {"title": "MCP Task"}},
          },
      )
      self.assertFalse(task_res["result"]["isError"])
      task_data = json.loads(task_res["result"]["content"][0]["text"])
      done_res = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 5,
              "method": "tools/call",
              "params": {
                  "name": "complete_task",
                  "arguments": {"taskId": task_data["id"], "completed": True},
              },
          },
      )
      self.assertFalse(done_res["result"]["isError"])
      self.assertTrue(json.loads(done_res["result"]["content"][0]["text"])["completed"])

      event_id = json.loads(created["result"]["content"][0]["text"])["id"]
      upd_res = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 6,
              "method": "tools/call",
              "params": {
                  "name": "update_event",
                  "arguments": {"eventId": event_id, "patch": {"summary": "MCP Meeting Updated"}},
              },
          },
      )
      self.assertFalse(upd_res["result"]["isError"], upd_res)
      self.assertIn("Updated", upd_res["result"]["content"][0]["text"])

      rem_task = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 7,
              "method": "tools/call",
              "params": {
                  "name": "create_task",
                  "arguments": {"title": "Reminder Task", "dueDate": "2026-12-26"},
              },
          },
      )
      self.assertFalse(rem_task["result"]["isError"], rem_task)
      rems = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 8,
              "method": "tools/call",
              "params": {"name": "list_reminders", "arguments": {}},
          },
      )
      self.assertFalse(rems["result"]["isError"], rems)
      rem_items = json.loads(rems["result"]["content"][0]["text"])["reminders"]
      task_rems = [r for r in rem_items if r.get("kind") == "task"]
      self.assertTrue(task_rems, rem_items)
      rid = task_rems[0]["id"]
      snz = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 9,
              "method": "tools/call",
              "params": {"name": "snooze_reminder", "arguments": {"reminderId": rid, "minutes": 10, "kind": "task"}},
          },
      )
      self.assertFalse(snz["result"]["isError"], snz)
      dis = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 10,
              "method": "tools/call",
              "params": {"name": "dismiss_reminder", "arguments": {"reminderId": rid, "kind": "task"}},
          },
      )
      self.assertFalse(dis["result"]["isError"], dis)

      del_res = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 11,
              "method": "tools/call",
              "params": {"name": "delete_event", "arguments": {"eventId": event_id}},
          },
      )
      self.assertFalse(del_res["result"]["isError"], del_res)

      bad_ev = _send(
          proc,
          {
              "jsonrpc": "2.0",
              "id": 12,
              "method": "tools/call",
              "params": {"name": "create_event", "arguments": {"summary": "Missing dates"}},
          },
      )
      self.assertTrue(bad_ev["result"]["isError"])
      self.assertIn("invalid_params", bad_ev["result"]["content"][0]["text"])
    finally:
      proc.terminate()
      proc.wait(timeout=5)


def main() -> int:
  parser = argparse.ArgumentParser()
  parser.add_argument("--daemon", required=True)
  args, remaining = parser.parse_known_args()
  McpServerTest.daemon_bin = args.daemon
  suite = unittest.defaultTestLoader.loadTestsFromTestCase(McpServerTest)
  result = unittest.TextTestRunner(verbosity=2).run(suite)
  return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
  raise SystemExit(main())
