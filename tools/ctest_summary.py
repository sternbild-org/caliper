#!/usr/bin/env python3
"""Summarize the JUnit files of ctest runs for the GitHub job summary.

Usage: ctest_summary.py <folder with ctest --output-junit files>

A test that ctest reports as skipped or disabled did not run. It is never counted as passed.
The script writes a table of passed, failed and not run tests, lists each test that did not run
with its reason, and prints one ::notice:: workflow command with the count and each skipped test.
It always prints the table to standard output and appends it to GITHUB_STEP_SUMMARY when set. It
rejects missing evidence, empty doctest selections and a passing result that prints a suite skip.
CTest decides assertion failures.
"""
import os
import re
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

NOT_RUN_LABEL = "NOT RUN ON THIS RUNNER"


def reported_skip(name: str, output: str) -> str:
    """Match suite skip signals, not counts of inapplicable cases or CMake probes."""
    for line in output.splitlines():
        text = line.strip().removeprefix("-- ")
        if text.startswith((f"{name} skipped:", "SKIP:")) or re.match(
            r"\[caliper-tests\] skipped \d+ of \d+ test cases: [1-9]\d* no GPU", text
        ):
            return text
    return ""


def read_results(folder: Path) -> dict[str, tuple[str, str]]:
    """Keep the latest result for each test and retain any pass that contradicts a skip."""
    results: dict[str, tuple[str, str]] = {}
    for path in sorted(folder.glob("*.xml"), key=lambda p: (p.stat().st_mtime, p.name)):
        for case in ET.parse(path).getroot().iter("testcase"):
            name = case.get("name", "")
            status = case.get("status", "")
            skipped = case.find("skipped")
            output = case.findtext("system-out") or ""
            if re.search(r"^\[doctest\] test cases:\s*0\s*\|", output, re.M):
                raise ValueError(f"{name} ran zero doctest cases")
            if name in results and results[name][0] == "failed" and results[name][1]:
                continue
            if status == "fail" or case.find("failure") is not None or case.find("error") is not None:
                results[name] = ("failed", "")
            elif skipped is not None or status in ("notrun", "disabled", "skipped"):
                results[name] = ("not run", _reason(case, skipped, status))
            elif reason := reported_skip(name, output):
                results[name] = ("failed", f"{name}: CTest reported a pass for a skip: {reason}")
            else:
                results[name] = ("passed", "")
    return results


CMAKE_PROBE_SKIP_RE = re.compile(r"^(Check for working|Detecting)\b.*-\s*skipped$", re.IGNORECASE)


def _reason(case: ET.Element, skipped: ET.Element | None, status: str) -> str:
    """The line of the test's own output that says why it skipped, else the CTest rule that skipped it."""
    if status == "disabled":
        return "disabled in CTest"
    output = case.findtext("system-out") or ""
    for line in reversed(output.splitlines()):
        stripped = line.strip()
        if not stripped or stripped.startswith("[doctest]"):
            continue
        cleaned = re.sub(r"^--\s+", "", stripped)
        if CMAKE_PROBE_SKIP_RE.match(cleaned):
            continue
        if re.search(r"\bskipped\b", cleaned, re.IGNORECASE) or cleaned.upper().startswith("SKIP:"):
            return cleaned
    rule = skipped.get("message", "") if skipped is not None else ""
    return rule or "skipped"


def _escape_workflow_data(text: str) -> str:
    return text.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def cell(text: str) -> str:
    return text.replace("|", "\\|")


def render(results: dict[str, tuple[str, str]]) -> str:
    counts = {"passed": 0, "failed": 0, "not run": 0}
    for state, _ in results.values():
        counts[state] += 1
    lines = [
        "### CTest Results",
        "",
        "| Result | Tests |",
        "|---|---|",
        f"| Passed | {counts['passed']} |",
        f"| Failed | {counts['failed']} |",
        f"| {NOT_RUN_LABEL} | {counts['not run']} |",
        "",
    ]
    failed = sorted(n for n, (s, _) in results.items() if s == "failed")
    if failed:
        lines += ["#### Failed Tests", "", "| Test |", "|---|", *[f"| {cell(n)} |" for n in failed], ""]
    not_run = sorted((n, r) for n, (s, r) in results.items() if s == "not run")
    if not_run:
        lines += [
            "#### Tests Not Run",
            "",
            "These tests did not run on this runner and are not counted as passed. The GPU tests run in the local gate on a Mac with Metal before each merge.",
            "",
            "| Test | Reason |",
            "|---|---|",
            *[f"| {cell(n)} | {cell(r)} |" for n, r in not_run],
            "",
        ]
    return "\n".join(lines)


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    folder = Path(argv[1])
    results = read_results(folder) if folder.is_dir() else {}
    if not results or all(state == "not run" for state, _ in results.values()):
        print("::error title=CTest results::No test ran. Check the selection and JUnit files.")
        return 1
    text = render(results)
    print(text)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as out:
            out.write(text + "\n")
    not_run_items = sorted((n, r) for n, (s, r) in results.items() if s == "not run")
    if not_run_items:
        notice_lines = [
            f"{len(not_run_items)} of {len(results)} CTest tests did not run on this runner and are not counted as passed:",
            *(f"- {name}: {reason}" for name, reason in not_run_items),
        ]
        notice_data = _escape_workflow_data("\n".join(notice_lines))
    else:
        notice_data = _escape_workflow_data(
            f"0 of {len(results)} CTest tests did not run on this runner and are not counted as passed."
        )
    print(f"::notice title=Tests {NOT_RUN_LABEL.lower()}::{notice_data}")
    # The CTest step already fails on ordinary failures. A contradictory
    # pass only becomes visible when the summary reads the JUnit output.
    errors = [reason for state, reason in results.values() if state == "failed" and reason]
    for reason in errors:
        print(f"::error::{_escape_workflow_data(reason)}")
    return int(bool(errors))


if __name__ == "__main__":
    sys.exit(main(sys.argv))
