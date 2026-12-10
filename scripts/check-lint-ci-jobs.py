#!/usr/bin/env python3
"""Fail when a sub-target of `make lint` is not run by a job of the CI workflow.

`make lint` is what a contributor runs locally; the CI workflow runs its parts as separate jobs.
A check added to `lint` without a job would pass locally and never run on a pull request. This
script reads the prerequisites of `lint` from the Makefile and the `make <target>` commands of
every job in .github/workflows/ci.yml, and names each sub-target that no job runs.

A sub-target counts as run when a job runs it, or when it only groups other targets (it has
prerequisites or a recipe made of `$(MAKE) <target>` lines and nothing else) and every one of
those is run. A job step that runs `make ${{ matrix.<key> }}` runs every value of that key in the
job's matrix.

Run via `make lint-ci-check`; part of the `lint` composite target.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

import yaml

REPO_ROOT = Path(__file__).resolve().parent.parent
MAKEFILE = REPO_ROOT / "Makefile"
WORKFLOW = REPO_ROOT / ".github" / "workflows" / "ci.yml"

# `make` as the command itself (at the start of a line or after `;`, `&&`, `||`, `|`, optionally behind
# `VAR=value` assignments), never as an argument (`echo make x`); its words end at the line's end.
_MAKE_COMMAND_RE = re.compile(r"(?:^|[;&|])[ \t]*(?:\w+=\S*[ \t]+)*make((?:[ \t]+[^\s;&|]+)*)", re.MULTILINE)
_MATRIX_RE = re.compile(r"\$\{\{\s*matrix\.([\w-]+)\s*\}\}")
_SUB_MAKE_RE = re.compile(r"^@?\$\(MAKE\)((?:\s+\S+)+)$")
_TARGET_NAME_RE = re.compile(r"^[A-Za-z0-9][\w.-]*$")
_RULE_RE = re.compile(r"^([A-Za-z0-9][\w.-]*):(?!=)(.*)$")
# A target-specific variable (`target: VAR := value`), which adds no prerequisite.
_TARGET_VARIABLE_RE = re.compile(r"^\s*[\w.-]+\s*(?:[:+?!]|::)?=")


def makefile_rules(makefile_text: str) -> dict[str, tuple[list[str], list[str]]]:
    """Every explicit rule as target -> (prerequisites, recipe lines without the leading tab).

    Continued lines are joined first, and a target named by several rules collects the
    prerequisites and recipe lines of all of them, so neither a wrapped prerequisite list nor a
    second rule line can hide a part of a target.
    """
    rules: dict[str, tuple[list[str], list[str]]] = {}
    current: str | None = None
    for line in re.sub(r"\\\n", " ", makefile_text).splitlines():
        if line.startswith("\t"):
            if current is not None:
                rules[current][1].append(line.strip())
            continue
        match = _RULE_RE.match(line)
        if match:
            current = match.group(1)
            prerequisites = match.group(2).split("#")[0]
            rule = rules.setdefault(current, ([], []))
            if not _TARGET_VARIABLE_RE.match(prerequisites):
                rule[0].extend(prerequisites.split())
        elif line.strip() and not line.startswith("#"):
            current = None
    return rules


def _matrix_values(job: dict, key: str) -> list[str]:
    matrix = (job.get("strategy") or {}).get("matrix") or {}
    listed = matrix.get(key)
    values = [str(value) for value in listed] if isinstance(listed, list) else []
    return values + [str(entry[key]) for entry in matrix.get("include", []) if key in entry]


def targets_run_by_ci(workflow_text: str) -> set[str]:
    """Every make target a `run:` step of any job names, with matrix values filled in."""
    targets: set[str] = set()
    for job in (yaml.safe_load(workflow_text).get("jobs") or {}).values():
        for step in job.get("steps") or []:
            for command in _MAKE_COMMAND_RE.finditer(str(step.get("run", ""))):
                for word in re.findall(r"\$\{\{.*?\}\}|\S+", command.group(1)):
                    matrix = _MATRIX_RE.fullmatch(word)
                    if matrix:
                        targets.update(_matrix_values(job, matrix.group(1)))
                    elif _TARGET_NAME_RE.match(word):
                        targets.add(word)
    return targets


def _parts(rule: tuple[list[str], list[str]]) -> list[str]:
    """The targets a grouping rule stands for; empty when its recipe does anything else."""
    prerequisites, recipe = rule
    parts = list(prerequisites)
    for line in recipe:
        sub_make = _SUB_MAKE_RE.match(line)
        if not sub_make:
            return []
        parts += [word for word in sub_make.group(1).split() if not word.startswith("-")]
    return parts


def is_run(target: str, rules: dict, run_by_ci: set[str], seen: frozenset[str] = frozenset()) -> bool:
    """Whether CI runs `target` itself or, for a grouping rule, every target it stands for."""
    if target in run_by_ci:
        return True
    if target in seen or target not in rules:
        return False
    parts = _parts(rules[target])
    return bool(parts) and all(is_run(part, rules, run_by_ci, seen | {target}) for part in parts)


def missing_jobs(makefile_text: str, workflow_text: str) -> list[str]:
    """The sub-targets of `lint` that no CI job runs, in the Makefile's order."""
    rules = makefile_rules(makefile_text)
    run_by_ci = targets_run_by_ci(workflow_text)
    return [target for target in rules["lint"][0] if not is_run(target, rules, run_by_ci)]


def main() -> int:
    missing = missing_jobs(MAKEFILE.read_text(encoding="utf-8"), WORKFLOW.read_text(encoding="utf-8"))
    for target in missing:
        print(f"Makefile: lint sub-target '{target}' is run by no job in {WORKFLOW.relative_to(REPO_ROOT)}; "
              f"add a job that runs `make {target}`")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
