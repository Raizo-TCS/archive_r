# SPDX-License-Identifier: MIT
"""Reconcile registered test items with events from one run, using only the standard library."""

import argparse
import csv
import os
from collections import Counter
from pathlib import Path

HERE = Path(__file__).resolve().parent
LOGS = HERE.parent / "build" / "logs"
GROUPS = ("core", "ruby", "python")
STATES = ("passed", "failed", "skipped", "not_run")


def group_of(suite):
    return suite if suite in ("ruby", "python") else "core"


def load_plan(path):
    plan = {}
    suite = None
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        if line.startswith("[") and line.endswith("]"):
            suite = line[1:-1]
            if not suite or suite in plan:
                raise ValueError(f"Invalid or duplicate suite {line}")
            plan[suite] = []
        elif not suite or line in plan[suite] or "\t" in line:
            raise ValueError(f"Invalid or duplicate test item {suite} / {line}")
        else:
            plan[suite].append(line)
    if not plan or not all(plan.values()):
        raise ValueError("Empty test plan or suite")
    return plan


def collect(path, plan):
    """An exit code alone can only establish the result of a single-item suite."""
    results = {}
    exits = set()
    issues = []
    if not path.exists():
        return results, [f"Missing {path.name}"]
    for number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        fields = line.split("\t")
        if len(fields) != 3 or fields[1] not in plan:
            issues.append(f"{path.name}:{number} invalid event {line!r}")
            continue
        status, suite, name = fields
        if suite in exits:
            issues.append(f"{suite} emitted events after completion")
            continue
        if status == "exit":
            exits.add(suite)
            if name != "0":
                issues.append(f"{suite} exited with {name}")
            key = (suite, "main")
            if plan[suite] == ["main"] and key not in results:
                results[key] = "passed" if name == "0" else "failed"
            continue
        key = (suite, name)
        if name not in plan[suite] or status not in ("started", "passed", "failed", "skipped"):
            issues.append(f"Unexpected event {line!r}")
        elif key in results and (results[key] != "started" or status == "started"):
            issues.append(f"Duplicate result {suite} / {name}")
        else:
            results[key] = status
    for key, status in results.items():
        if status == "started":
            results[key] = "failed"
            issues.append(f"Interrupted item {key[0]} / {key[1]}")
    for suite in plan:
        if suite not in exits and suite != "sample":
            issues.append(f"No exit status for {suite}")
    return results, issues


def report(plan, groups, logs, output):
    rows = []
    issues = []
    for group in groups:
        suites = {s: items for s, items in plan.items() if group_of(s) == group}
        if not suites:
            issues.append(f"No registered tests for {group}")
        results, errors = collect(logs / f"{group}-items.log", suites)
        issues.extend(errors)
        for suite, items in suites.items():
            component = "examples" if suite == "sample" else group
            for item in items:
                rows.append((component, suite, item, results.get((suite, item), "not_run")))

    logs.mkdir(parents=True, exist_ok=True)
    with (logs / f"{output}.csv").open("w", newline="", encoding="utf-8") as stream:
        writer = csv.writer(stream)
        writer.writerow(("component", "suite", "item", "status"))
        writer.writerows(rows)

    counts = {}
    for component, _, _, status in rows:
        counts.setdefault(component, Counter())[status] += 1
    counts["Total"] = Counter(row[-1] for row in rows)
    table = ["| Component | Planned | Passed | Failed | Skipped | Not run |", "|---|---:|---:|---:|---:|---:|"]
    for component, values in counts.items():
        numbers = [sum(values.values())] + [values[key] for key in STATES]
        table.append(f"| {component} | " + " | ".join(map(str, numbers)) + " |")
    for _, suite, item, status in rows:
        if status in ("failed", "not_run", "skipped"):
            print(f"{status}: {suite} / {item}")
    for message in issues:
        print(f"Report error: {message}")
    print("\n".join(table))
    if os.getenv("GITHUB_STEP_SUMMARY") and output == "test-items":
        with open(os.environ["GITHUB_STEP_SUMMARY"], "a", encoding="utf-8") as summary:
            print("### Test items", *table, sep="\n", file=summary)
            if issues:
                print(f"\n{len(issues)} reporting or process errors. See the job log.", file=summary)
    return not (issues or counts["Total"]["failed"] or counts["Total"]["not_run"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("groups", nargs="+", choices=GROUPS)
    parser.add_argument("--partial", action="store_true", help="Write a component-specific CSV")
    args = parser.parse_args()
    groups = list(dict.fromkeys(args.groups))
    output = "-".join(groups) + "-items" if args.partial else "test-items"
    raise SystemExit(0 if report(load_plan(HERE / "test_items.txt"), groups, LOGS, output) else 1)
