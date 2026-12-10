#!/usr/bin/env python3
"""Self-tests for scripts/check-lint-ci-jobs.py.

Stdlib `assert`-based, no pytest, in-memory Makefile and workflow texts -- same style as
scripts/check_private_paths_test.py. The script under test is hyphen-named, so it is loaded via
importlib.util.spec_from_file_location.

Run via `python3 scripts/check_lint_ci_jobs_test.py`; wired into `make lint-ci-check`.
"""

import importlib.util
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

_spec = importlib.util.spec_from_file_location("check_lint_ci_jobs",
                                               REPO_ROOT / "scripts" / "check-lint-ci-jobs.py")
clc = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(clc)

MAKEFILE = """\
VAR := value
alpha:
\t@echo alpha
\t@python3 scripts/alpha.py

beta: # a comment
\t@python3 scripts/beta.py

group:
\t@$(MAKE) --no-print-directory part-one
\t@$(MAKE) --no-print-directory part-two

part-one:
\t@scripts/part.sh 1

part-two:
\t@scripts/part.sh 2

mixed:
\t@$(MAKE) --no-print-directory part-one
\t@scripts/extra.sh

lint: alpha beta group
"""


def workflow(*jobs: str) -> str:
    return "jobs:\n" + "".join(jobs)


def job(name: str, run: str) -> str:
    return f"  {name}:\n    steps:\n      - uses: actions/checkout@v7\n      - run: {run}\n"


MATRIX_JOB = """\
  parts:
    strategy:
      matrix:
        include:
          - {name: one, target: part-one}
          - {name: two, target: part-two}
    steps:
      - run: make ${{ matrix.target }}
        env:
          SHARD: ${{ matrix.name }}
"""


def test_every_sub_target_with_a_job_passes():
    text = workflow(job("a", "make alpha"), job("b", "make beta TOOL=tool-21"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == []


def test_a_sub_target_without_a_job_is_named():
    text = workflow(job("a", "make alpha"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == ["beta"]


def test_a_job_named_like_the_target_does_not_count():
    text = workflow(job("a", "make alpha"), job("beta", "python3 scripts/beta.py"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == ["beta"]


def test_a_grouping_target_needs_every_part():
    text = workflow(job("a", "make alpha"), job("b", "make beta"), job("p", "make part-one"))
    assert clc.missing_jobs(MAKEFILE, text) == ["group"]


def test_a_grouping_target_may_be_run_directly():
    text = workflow(job("a", "sudo apt-get install -y x && make alpha"), job("b", "make beta"),
                    job("g", "make group"))
    assert clc.missing_jobs(MAKEFILE, text) == []


def test_a_recipe_that_does_more_than_group_is_not_covered_by_its_parts():
    makefile = MAKEFILE.replace("lint: alpha beta group", "lint: mixed")
    assert clc.missing_jobs(makefile, workflow(job("p", "make part-one"))) == ["mixed"]


def test_matrix_list_values_are_filled_in():
    text = ("jobs:\n  m:\n    strategy:\n      matrix:\n        target: [alpha, beta]\n"
            "    steps:\n      - run: make ${{ matrix.target }}\n") + job("g", "make group")
    assert clc.missing_jobs(MAKEFILE, text) == []


def test_only_make_as_a_command_runs_targets():
    text = workflow(job("a", "make alpha"), job("b", "echo make beta"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == ["beta"]


def test_a_make_command_ends_at_the_end_of_its_line():
    text = workflow(job("a", "|\n          make alpha\n          beta --version"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == ["beta"]


def test_a_make_command_may_follow_variable_assignments():
    text = workflow(job("a", "make alpha"), job("b", "TOOL=tool-21 make beta"), MATRIX_JOB)
    assert clc.missing_jobs(MAKEFILE, text) == []


def test_a_wrapped_prerequisite_list_is_read_whole():
    makefile = MAKEFILE.replace("lint: alpha beta group", "lint: alpha \\\n\tbeta group")
    text = workflow(job("a", "make alpha"), MATRIX_JOB)
    assert clc.missing_jobs(makefile, text) == ["beta"]


def test_a_second_rule_line_does_not_turn_a_check_into_a_group():
    makefile = MAKEFILE + "beta: part-one\n"
    text = workflow(job("a", "make alpha"), MATRIX_JOB)
    assert clc.missing_jobs(makefile, text) == ["beta"]


def test_a_target_specific_variable_adds_no_part():
    makefile = MAKEFILE + "group: TOOL := tool-21\n"
    text = workflow(job("a", "make alpha"), job("b", "make beta"), MATRIX_JOB)
    assert clc.missing_jobs(makefile, text) == []


def test_the_repository_has_a_job_for_every_lint_sub_target():
    assert clc.missing_jobs(clc.MAKEFILE.read_text(encoding="utf-8"),
                            clc.WORKFLOW.read_text(encoding="utf-8")) == []


if __name__ == "__main__":
    for name, test in sorted(globals().items()):
        if name.startswith("test_") and callable(test):
            test()
    print("check_lint_ci_jobs_test: all tests passed")
