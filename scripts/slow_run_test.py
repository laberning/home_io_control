#!/usr/bin/env python3
"""Self-tests for scripts/slow-run.sh, the machine-wide lock for slow runs.

Stdlib `assert`-style, no pytest -- mirrors scripts/check_include_graph_test.py. Each case uses its
own lock file in a tmpdir, so the tests never touch the real lock and never wait for a real run.
A case that needs the lock taken waits for the holder note, which is written once the lock is
held, so no case depends on how fast a loaded machine starts a process.

Run via `python3 scripts/slow_run_test.py`; wired into `make lint`. Exits non-zero if any case
fails. Skipped, with a note, where `flock` is not installed.
"""

from __future__ import annotations

import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "slow-run.sh"

_failures: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        _failures.append(msg)


def env_for(lock: Path, **extra: str) -> dict[str, str]:
    env = {k: v for k, v in os.environ.items() if not k.startswith("SLOW_RUN_")}
    env["SLOW_RUN_LOCK"] = str(lock)
    env.update(extra)
    return env


def run(lock: Path, *command: str, **extra: str) -> subprocess.CompletedProcess:
    return subprocess.run([str(SCRIPT), *command], env=env_for(lock, **extra), capture_output=True, text=True, timeout=30)


def start(lock: Path, *command: str) -> subprocess.Popen:
    """Starts a run in its own process group, as a terminal would, with SIGINT at its default."""
    return subprocess.Popen(
        [str(SCRIPT), *command],
        env=env_for(lock),
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        start_new_session=True,
        preexec_fn=lambda: signal.signal(signal.SIGINT, signal.SIG_DFL),
    )


def wait_for(path: Path, timeout_s: float = 20) -> bool:
    deadline = time.monotonic() + timeout_s
    while not path.exists() or not path.read_text().strip():
        if time.monotonic() > deadline:
            return False
        time.sleep(0.05)
    return True


def alive(pid: int) -> bool:
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    return True


def kill_quietly(pid: int) -> None:
    try:
        os.kill(pid, signal.SIGKILL)
    except ProcessLookupError:
        pass


def holder_note(lock: Path) -> Path:
    return Path(str(lock) + ".holder")


def case_runs_the_command_and_passes_its_status(tmp: Path) -> None:
    lock = tmp / "a.lock"
    ok = run(lock, "sh", "-c", "echo hello")
    check(ok.returncode == 0 and ok.stdout.strip() == "hello", f"a free lock runs the command: {ok}")
    failed = run(lock, "sh", "-c", "exit 7")
    check(failed.returncode == 7, f"the command's exit status is passed on, got {failed.returncode}")
    check(not holder_note(lock).exists(), "the holder note is removed when the run ends, also a failed one")
    piped = subprocess.run([str(SCRIPT), "cat"], env=env_for(lock), input="from stdin", capture_output=True, text=True, timeout=30)
    check(piped.stdout == "from stdin", f"the command reads the run's standard input: {piped.stdout!r}")


def case_two_runs_do_not_overlap(tmp: Path) -> None:
    lock = tmp / "b.lock"
    log = tmp / "b.log"
    step = f"echo start >> {log}; sleep 1; echo end >> {log}"
    first = subprocess.Popen([str(SCRIPT), "sh", "-c", step], env=env_for(lock), stderr=subprocess.DEVNULL)
    check(wait_for(holder_note(lock)), "the first run takes the lock")
    second = subprocess.run([str(SCRIPT), "sh", "-c", step], env=env_for(lock), capture_output=True, text=True, timeout=30)
    first.wait(timeout=30)
    check(first.returncode == 0 and second.returncode == 0, "both runs succeed")
    check(log.read_text().split() == ["start", "end", "start", "end"], f"the second run starts after the first ended: {log.read_text()!r}")
    check("another slow run holds the lock" in second.stderr, f"the waiting run says why it waits: {second.stderr!r}")
    check("sleep 1" in second.stderr, f"and names what holds the lock: {second.stderr!r}")


def case_a_run_started_inside_a_locked_run_does_not_wait(tmp: Path) -> None:
    lock = tmp / "c.lock"
    nested = run(lock, str(SCRIPT), "sh", "-c", "echo inner", SLOW_RUN_WAIT_S="1")
    check(nested.returncode == 0 and nested.stdout.strip() == "inner", f"a nested run runs at once inside its outer run: {nested}")


def case_a_run_gives_up_when_the_lock_stays_taken(tmp: Path) -> None:
    lock = tmp / "d.lock"
    holder = subprocess.Popen([str(SCRIPT), "sleep", "3"], env=env_for(lock))
    check(wait_for(holder_note(lock)), "the holding run takes the lock")
    waiter = run(lock, "sh", "-c", "echo must-not-run", SLOW_RUN_WAIT_S="1")
    holder.wait(timeout=30)
    check(waiter.returncode == 75, f"a run that cannot get the lock in time exits 75, got {waiter.returncode}")
    check("must-not-run" not in waiter.stdout, "and does not run its command")


def case_a_process_left_behind_does_not_keep_the_lock(tmp: Path) -> None:
    lock = tmp / "e.lock"
    pid_file = tmp / "e.pid"
    left = run(lock, "sh", "-c", f"sleep 30 >/dev/null 2>&1 & echo $! > {pid_file}")
    check(left.returncode == 0, "a command that leaves a background process ends")
    after = run(lock, "sh", "-c", "echo next", SLOW_RUN_WAIT_S="1")
    check(after.returncode == 0 and after.stdout.strip() == "next", f"and the next run gets the lock at once: {after}")
    if pid_file.exists():
        kill_quietly(int(pid_file.read_text()))


def signalled_run_ends_its_command(tmp: Path, name: str, send) -> None:
    """Signals a run whose command sleeps; the command must end before the lock is free again."""
    lock = tmp / f"{name}.lock"
    pid_file = tmp / f"{name}.pid"
    proc = start(lock, "sh", "-c", f"echo $$ > {pid_file}; exec sleep 30")
    if not (wait_for(holder_note(lock)) and wait_for(pid_file)):
        check(False, f"{name}: the run did not start")
        proc.kill()
        proc.wait(timeout=30)
        return
    command = int(pid_file.read_text())
    send(proc)
    try:
        proc.wait(timeout=20)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait(timeout=30)
    check(proc.returncode != 0, f"{name}: the signalled run fails, got {proc.returncode}")
    check(not alive(command), f"{name}: the command has ended when the run ends, so it never runs without the lock")
    kill_quietly(command)


def case_sigterm_to_the_run_ends_its_command(tmp: Path) -> None:
    # make passes a SIGTERM (from kill or timeout) to the recipe's process only.
    signalled_run_ends_its_command(tmp, "term", lambda proc: proc.terminate())


def case_ctrl_c_ends_the_command_and_the_run(tmp: Path) -> None:
    # A Ctrl-C reaches the whole foreground process group.
    signalled_run_ends_its_command(tmp, "int", lambda proc: os.killpg(proc.pid, signal.SIGINT))


def case_no_command_is_a_usage_error(tmp: Path) -> None:
    result = run(tmp / "f.lock")
    check(result.returncode == 64, f"no command is a usage error, got {result.returncode}")


def main() -> int:
    if shutil.which("flock") is None:
        print("slow-run self-tests skipped: flock is not installed")
        return 0
    cases = [value for name, value in globals().items() if name.startswith("case_")]
    with tempfile.TemporaryDirectory() as tmp:
        for case in cases:
            case(Path(tmp))
    if _failures:
        print("slow-run self-tests FAILED:")
        for failure in _failures:
            print(f"  - {failure}")
        return 1
    print(f"slow-run self-tests OK ({len(cases)} cases).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
