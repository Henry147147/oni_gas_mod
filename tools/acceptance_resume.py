"""Continue a stopped release after a launcher-only change.

The game package stays on the original commit. The current checkout must
contain the same game inputs, commands, checks and thresholds. No finished
or failed step can be retried here.
"""
from __future__ import annotations

import ast
import hashlib
import json
from pathlib import Path


LAUNCHER_FILES = {
    "tools/game_slot.sh", "tools/game_slot_ready.py", "tools/acceptance_suite.py",
    "tools/acceptance_resume.py", "tools/tests/test_game_slot_ready.py",
    "tools/tests/test_acceptance_suite.py", "tools/tests/test_acceptance_resume.py",
    "docs/performance-acceptance.md",
}


def checked_code(source: str) -> str:
    """Compare the executable plan and validators, including all module constants.

    Ignore CLI parsing and launch orchestration. The one call site that checks
    HEAD before a game now uses the pinned runner revision. Package checks
    still use the original revision.
    """
    tree = ast.parse(source.replace("verify_source(self.layout, self.runner_revision)",
                                    "verify_source(self.layout, self.revision)"))
    tree.body = [n for n in tree.body if not (isinstance(n, ast.FunctionDef)
                                              and n.name in ("parser", "main", "slot"))]
    for node in tree.body:
        if isinstance(node, ast.ClassDef) and node.name == "Suite":
            node.body = [n for n in node.body if not (isinstance(n, ast.FunctionDef)
                                                      and n.name in ("__init__", "run"))]
    return ast.dump(tree)


def check_history(previous: dict, current: dict, steps: list) -> list[dict]:
    for key in ("kind", "revision", "tier", "platforms", "tag", "tool", "source", "gpu_display",
                "proton", "linux_game", "windows_game", "frozen_save", "tier_steps", "requested_steps"):
        if previous[key] != current[key]:
            raise ValueError(f"Changed run input: {key}")
    records = previous["steps"]
    if (previous.get("finished") or previous["failed"] or previous["skipped"] or previous["tier_passed"]
            or previous["tool_changes"] or current["tool_changes"] or not 0 < len(records) < len(steps)):
        raise ValueError("Expected an interrupted, clean run with only passing steps")
    for step, row in zip(steps, records):
        if (row["name"] != step.name or row["kind"] != step.kind or row["platform"] != step.platform
                or row["status"] != "passed" or not row["checks"]
                or not all(ok is True for ok in row["checks"].values())):
            raise ValueError(f"Invalid completed step at {step.name}")
    if any(s.kind in ("offline", "build") for s in steps[len(records):]):
        raise ValueError("Finish the builds before switching launchers")
    return records


def restore(suite, digest: str, runner: str, tools) -> None:
    layout = suite.layout
    raw = layout.summary.read_bytes()
    if hashlib.sha256(raw).hexdigest() != digest:
        raise ValueError("Summary digest changed")
    old = json.loads(raw)
    records = check_history(old, suite.summary, suite.steps)
    changed = tools.git("diff", "--name-only", "--no-renames", suite.revision, runner, "--").splitlines()
    if set(changed) - LAUNCHER_FILES:
        raise ValueError("Changes outside the launcher: " + ", ".join(sorted(set(changed) - LAUNCHER_FILES)))
    if "tools/acceptance_suite.py" in changed:
        before = tools.git("show", suite.revision + ":tools/acceptance_suite.py")
        if checked_code(before) != checked_code(Path(suite.summary["tool"]).read_text()):
            raise ValueError("Acceptance plan, commands or checks changed")
    if tools.sha256(tools.SHARED / tools.FROZEN_SAVE) != old["frozen_save"]["sha256"]:
        raise ValueError("Frozen save changed")
    for platform, build in old["packages"].items():
        folder = layout.packages / platform
        tools.verify_package(folder, suite.revision)
        if (build["package"] != str(folder) or build["passed"] is not True
                or tools.sha256(folder / "package-manifest.json") != build["manifest_sha256"]):
            raise ValueError(f"Changed {platform} package")
    for row in records:
        if row["kind"] == "build":
            if row["build"] != old["packages"][row["platform"]]:
                raise ValueError("Build receipt does not match the package")
            continue
        folder = layout.runs / row["name"]
        log = layout.runs / (row["name"] + ".log")
        receipt = tools.read_json(folder / "result.json")
        if (row["output"] != str(folder) or row["log"] != str(log) or not log.is_file()
                or row["returncode"] != 0 or receipt["source_revision"] != suite.revision
                or receipt["source_dirty"] is not False or receipt["exit_code"] != 0
                or not receipt["status"].startswith("passed-")):
            raise ValueError(f"Missing or inconsistent evidence for {row['name']}")
        if receipt.get("moono") and receipt["moono_player"]["path"] != str(suite.infra.moono):
            raise ValueError("Moono player changed")
    for step in suite.steps[len(records):]:
        if (layout.runs / step.name).exists() or (layout.runs / (step.name + ".log")).exists():
            raise ValueError(f"Pending step already has output: {step.name}")
    # Exclusive creation also refuses a second attempt to take over this checkpoint.
    backup = layout.runs / f"summary-before-{digest}.json"
    with backup.open("xb") as stream:
        stream.write(raw)
    suite.records = {r["name"]: r for r in records}
    suite.packages = old["packages"]
    suite.runner_revision = runner
    suite.summary["started"] = old["started"]
    suite.summary["continuations"] = [*old.get("continuations", []), {
        "resumed": tools.now(), "completed_steps": len(records), "previous_summary": backup.name,
        "previous_sha256": digest, "previous_tool_revision": old["tool_revision"],
        "tool_revision": runner, "changed_files": changed}]
    print(f"[acceptance] Retained {len(records)} passed steps, launcher {runner}, package {suite.revision}", flush=True)
