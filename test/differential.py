#!/usr/bin/env python3
"""Hypothesis-powered differential testing for TTC.

Each generated program defines `int target(void)`.  The same source is run
through four paths:

* TTC's normal `ttc -S` path (constant folding enabled)
* TTC's `test_emit_expr` path (folding disabled)
* GCC -O0
* Clang -O0, when available

A tiny `driver.c` calls `target()` and prints its complete 32-bit int return
value with `%d`; it never relies on the process exit status (only 8 bits).

See test/differential.md for usage, failure categories, and regression flow.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shlex
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Any, Optional, Sequence

sys.dont_write_bytecode = True

# Keep the suggested `python3 test/differential.py ...` command working in
# this workspace when Hypothesis was installed into the throwaway venv under
# build/ instead of the system Python.  On a fresh checkout the error below
# tells the user how to install the dependency.
try:
    import hypothesis as _hypothesis  # noqa: F401
except ModuleNotFoundError:
    _venv_python = (
        Path(__file__).resolve().parent.parent
        / "build" / "differential-venv" / "bin" / "python"
    )
    if _venv_python.is_file() and Path(sys.executable).absolute() != _venv_python.absolute():
        os.execv(
            str(_venv_python),
            [str(_venv_python), str(Path(__file__).resolve()), *sys.argv[1:]],
        )
    raise SystemExit(
        "Hypothesis is not installed. Create a virtual environment:\n"
        "  python3 -m venv build/differential-venv\n"
        "  build/differential-venv/bin/pip install -r test/differential-requirements.txt"
    )

from hypothesis import HealthCheck, Verbosity, given, seed, settings

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import benchmark  # noqa: E402
from diffgen import (  # noqa: E402
    Program,
    UnsafeOperation,
    assignment_program_strategy,
    eval_program,
    expression_program_strategy,
    render_program,
)

TOOL_NAME = "ttc-differential"
SCHEMA_VERSION = 1
FEATURES = ("expression", "assignment")
BACKENDS = ("ttc", "unfolded", "gcc", "clang")
TTC_BACKENDS = ("ttc", "unfolded")
REFERENCE_BACKENDS = ("gcc", "clang")

# Failure categories required by the differential report.
COMPILE_FAILURE = "compile_failure"
ASSEMBLE_OR_LINK_FAILURE = "assemble_or_link_failure"
RUN_FAILURE = "run_failure"
TIMEOUT = "timeout"
RESULT_MISMATCH = "result_mismatch"
REFERENCE_DISAGREEMENT = "reference_disagreement"
GENERATOR_ERROR = "generator_error"

CATEGORIES = (
    COMPILE_FAILURE,
    ASSEMBLE_OR_LINK_FAILURE,
    RUN_FAILURE,
    TIMEOUT,
    RESULT_MISMATCH,
    REFERENCE_DISAGREEMENT,
    GENERATOR_ERROR,
)

DRIVER_SOURCE = """#include <stdio.h>

int target(void);

int main(void) {
    printf("%d\\n", target());
    return 0;
}
"""


class DifferentialFailure(Exception):
    """Hypothesis sees one exception subclass per failure category."""

    category = "failure"

    def __init__(
        self,
        message: str,
        *,
        program: Program | None = None,
        details: dict[str, Any] | None = None,
    ) -> None:
        super().__init__(message)
        self.program = program
        self.details = details or {}


class CompileFailure(DifferentialFailure):
    category = COMPILE_FAILURE


class AssembleOrLinkFailure(DifferentialFailure):
    category = ASSEMBLE_OR_LINK_FAILURE


class RunFailure(DifferentialFailure):
    category = RUN_FAILURE


class TimeoutFailure(DifferentialFailure):
    category = TIMEOUT


class ResultMismatch(DifferentialFailure):
    category = RESULT_MISMATCH


class ReferenceDisagreement(DifferentialFailure):
    category = REFERENCE_DISAGREEMENT


class GeneratorFailure(DifferentialFailure):
    category = GENERATOR_ERROR


FAILURE_CLASSES: dict[str, type[DifferentialFailure]] = {
    COMPILE_FAILURE: CompileFailure,
    ASSEMBLE_OR_LINK_FAILURE: AssembleOrLinkFailure,
    RUN_FAILURE: RunFailure,
    TIMEOUT: TimeoutFailure,
    RESULT_MISMATCH: ResultMismatch,
    REFERENCE_DISAGREEMENT: ReferenceDisagreement,
    GENERATOR_ERROR: GeneratorFailure,
}


def make_failure(
    category: str,
    message: str,
    *,
    program: Program | None = None,
    details: dict[str, Any] | None = None,
) -> DifferentialFailure:
    cls = FAILURE_CLASSES.get(category, DifferentialFailure)
    return cls(message, program=program, details=details)


@dataclass
class Config:
    ttc: Path
    test_emit_expr: Path
    gcc: str
    clang: Optional[str]
    count: int
    seed: int
    only: str
    max_depth: int
    max_variables: int
    max_statements: int
    max_block_depth: int
    work_dir: Path
    replay: Optional[Path]
    promote: Optional[str]
    regressions_dir: Path

    @property
    def features(self) -> tuple[str, ...]:
        if self.only == "all":
            return FEATURES
        return (self.only,)

    @property
    def available_backends(self) -> tuple[str, ...]:
        if self.clang:
            return BACKENDS
        return ("ttc", "unfolded", "gcc")


@dataclass
class BackendRecord:
    backend: str
    compile_status: str = "not_run"
    compile_message: str = ""
    link_status: str = "not_run"
    link_message: str = ""
    run_status: str = "not_run"
    run_message: str = ""
    actual: Optional[int] = None
    validation_problems: list[str] = field(default_factory=list)
    artifacts: dict[str, str] = field(default_factory=dict)

    def to_dict(self) -> dict[str, Any]:
        return {
            "backend": self.backend,
            "compile_status": self.compile_status,
            "compile_message": self.compile_message,
            "link_status": self.link_status,
            "link_message": self.link_message,
            "run_status": self.run_status,
            "run_message": self.run_message,
            "actual": self.actual,
            "validation_problems": list(self.validation_problems),
            "artifacts": dict(self.artifacts),
        }


@dataclass
class CaseResult:
    expected: Optional[int]
    category: Optional[str] = None
    message: str = ""
    details: dict[str, Any] = field(default_factory=dict)
    backends: dict[str, BackendRecord] = field(default_factory=dict)

    @property
    def failed(self) -> bool:
        return self.category is not None

    def to_dict(self) -> dict[str, Any]:
        return {
            "expected": self.expected,
            "category": self.category,
            "message": self.message,
            "details": self.details,
            "backends": {name: record.to_dict() for name, record in self.backends.items()},
        }


def _sha256(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _repro_invocation() -> str:
    """Command prefix using the interpreter that is running this harness."""
    python = shlex.quote(sys.executable) if sys.executable else "python3"
    script = shlex.quote(str(SCRIPT_DIR / "differential.py"))
    return f"{python} {script}"


def _optional_cli_options(config: Config) -> str:
    parts: list[str] = []
    if config.clang is None:
        parts.append("--no-clang")
    if config.test_emit_expr != config.ttc.with_name("test_emit_expr"):
        parts.append(f"--test-emit-expr {shlex.quote(str(config.test_emit_expr))}")
    return (" " + " ".join(parts)) if parts else ""


def _driver_case(expected: Optional[int]) -> benchmark.Case:
    # check_values() parses one full integer line.  For replay there is no
    # Python oracle; expected=0 is only a placeholder and its mismatch is
    # ignored while extracting the actual value.
    return benchmark.Case(
        name="differential",
        description="generated target() result",
        samples=(benchmark.Sample(label="target", expression="target()"),),
        expected=(0 if expected is None else expected,),
    )


def _parse_stdout(
    expected: Optional[int],
    stdout: bytes,
) -> tuple[Optional[int], list[str]]:
    text = stdout.decode(errors="replace")
    values, problems = benchmark.check_values(_driver_case(expected), text)
    if expected is None:
        # Only parsing/count problems matter for replay; expected mismatches
        # are ignored because the reference compilers provide the oracle.
        if values is not None:
            return values[0], []
        return None, problems
    if values is None:
        return None, problems
    return values[0], problems


def _compile_commands(
    config: Config,
    source_path: Path,
    source_text: str,
) -> dict[str, list[str]]:
    commands: dict[str, list[str]] = {
        "ttc": [str(config.ttc), "-S", str(source_path)],
        "unfolded": [str(config.test_emit_expr), source_text],
        "gcc": [
            str(config.gcc),
            "-std=c11",
            "-O0",
            "-masm=intel",
            "-S",
            str(source_path),
            "-o",
            "-",
        ],
    }
    if config.clang:
        commands["clang"] = [
            str(config.clang),
            "-std=c11",
            "-O0",
            "-masm=intel",
            "-fno-addrsig",
            "-S",
            str(source_path),
            "-o",
            "-",
        ]
    return commands


def _classify_values(
    expected: int,
    records: dict[str, BackendRecord],
) -> tuple[Optional[str], str, dict[str, Any]]:
    """Compare full return values against expected and reference compilers."""
    actual = {name: record.actual for name, record in records.items()}
    reference_values = [
        actual[name] for name in REFERENCE_BACKENDS
        if name in actual and actual[name] is not None
    ]

    if len(reference_values) >= 2 and len(set(reference_values)) > 1:
        return (
            REFERENCE_DISAGREEMENT,
            f"GCC/Clang disagree: gcc={actual.get('gcc')}, clang={actual.get('clang')}",
            {"expected": expected, "actual": actual},
        )

    if any(value is None for value in actual.values()):
        return (
            RESULT_MISMATCH,
            "missing or malformed program output: "
            + ", ".join(f"{name}={value}" for name, value in actual.items()),
            {"expected": expected, "actual": actual},
        )

    if reference_values:
        reference = reference_values[0]
        if reference != expected:
            return (
                GENERATOR_ERROR,
                f"reference compilers returned {reference}, generator expected {expected}",
                {"expected": expected, "actual": actual},
            )
        bad_ttc = {
            name: actual[name] for name in TTC_BACKENDS
            if name in actual and actual[name] != expected
        }
        if bad_ttc:
            return (
                RESULT_MISMATCH,
                "TTC result differs from expected/reference: "
                + ", ".join(f"{name}={value}" for name, value in bad_ttc.items()),
                {"expected": expected, "actual": actual},
            )
        return None, "", {"expected": expected, "actual": actual}

    return (
        GENERATOR_ERROR,
        "no reference compiler output available",
        {"expected": expected, "actual": actual},
    )


def _classify_stage_failures(
    records: dict[str, BackendRecord],
) -> tuple[Optional[str], str, dict[str, Any]]:
    """Return the first stage-level failure in compile, link, run order."""
    details: dict[str, Any] = {}
    for stage in ("compile", "link", "run"):
        for name, record in records.items():
            status = getattr(record, f"{stage}_status")
            message = getattr(record, f"{stage}_message")
            if status in ("failed", "timeout"):
                details = {
                    "backend": name,
                    "stage": stage,
                    "status": status,
                    "message": message,
                }
                if status == "timeout":
                    return TIMEOUT, f"{name} {stage} timed out: {message}", details
                if stage == "compile":
                    return COMPILE_FAILURE, f"{name} compile failed: {message}", details
                if stage == "link":
                    return ASSEMBLE_OR_LINK_FAILURE, f"{name} link failed: {message}", details
                return RUN_FAILURE, f"{name} program failed: {message}", details
    return None, "", details


def _classify_case(
    expected: Optional[int],
    records: dict[str, BackendRecord],
    *,
    replay: bool = False,
) -> tuple[Optional[str], str, dict[str, Any]]:
    category, message, details = _classify_stage_failures(records)
    if category is not None:
        return category, message, details

    if replay or expected is None:
        actual = {name: record.actual for name, record in records.items()}
        reference_values = [
            actual[name] for name in REFERENCE_BACKENDS
            if name in actual and actual[name] is not None
        ]
        if len(reference_values) >= 2 and len(set(reference_values)) > 1:
            return (
                REFERENCE_DISAGREEMENT,
                f"GCC/Clang disagree: gcc={actual.get('gcc')}, clang={actual.get('clang')}",
                {"actual": actual},
            )
        if not reference_values:
            return (
                RESULT_MISMATCH,
                "no reference compiler output available",
                {"actual": actual},
            )
        reference = reference_values[0]
        bad = {
            name: actual[name] for name in TTC_BACKENDS
            if name in actual and actual[name] != reference
        }
        if any(actual.get(name) is None for name in TTC_BACKENDS if name in actual) or bad:
            return (
                RESULT_MISMATCH,
                f"TTC result differs from reference {reference}: " + ", ".join(
                    f"{name}={actual.get(name)}" for name in TTC_BACKENDS if name in actual
                ),
                {"reference": reference, "actual": actual},
            )
        return None, "", {"reference": reference, "actual": actual}

    return _classify_values(expected, records)


def _write_bytes(path: Path, data: bytes | None) -> None:
    if data is None:
        data = b""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _run_process(
    command: Sequence[str],
    timeout: float,
    *,
    stdout_path: Optional[Path] = None,
    stderr_path: Optional[Path] = None,
) -> tuple[Optional[int], Optional[str], bytes, bytes]:
    """Run a subprocess, saving stdout/stderr to files as well as memory."""
    try:
        completed = subprocess.run(
            list(command),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
        )
        stdout = completed.stdout
        stderr = completed.stderr
        if stdout_path is not None:
            _write_bytes(stdout_path, stdout)
        if stderr_path is not None:
            _write_bytes(stderr_path, stderr)
        return completed.returncode, None, stdout, stderr
    except subprocess.TimeoutExpired as exc:
        stdout = exc.stdout or b""
        stderr = exc.stderr or b""
        if stdout_path is not None:
            _write_bytes(stdout_path, stdout)
        if stderr_path is not None:
            _write_bytes(stderr_path, stderr)
        return None, f"timed out after {timeout} s", stdout, stderr


class _ProcessSnapshot:
    def __init__(self, returncode: Optional[int], stderr: bytes) -> None:
        self.returncode = returncode
        self.stdout = b""
        self.stderr = stderr


def _summarize_process(returncode: Optional[int], message: Optional[str], stderr: bytes) -> str:
    if message is not None:
        return message
    # Reuse benchmark.py's formatting (and its truncation rule) so failure
    # messages look the same as in the benchmark/CLI diagnostics.
    return benchmark.failure_text(_ProcessSnapshot(returncode, stderr))


def _execute_detailed_source(
    source_text: str,
    folder: Path,
    config: Config,
    expected: Optional[int],
) -> dict[str, BackendRecord]:
    """Execute compile/link/run for all backends and retain all artifacts."""
    folder.mkdir(parents=True, exist_ok=True)
    source_path = folder / "source.c"
    source_path.write_text(source_text, encoding="utf-8")
    (folder / "driver.c").write_text(DRIVER_SOURCE, encoding="utf-8")

    records: dict[str, BackendRecord] = {}
    commands = _compile_commands(config, source_path, source_text)

    for backend in config.available_backends:
        record = BackendRecord(backend=backend)
        record.artifacts["source"] = str(source_path)
        if backend == "clang" and config.clang is None:
            record.compile_status = "skipped"
            records[backend] = record
            continue

        commands_for_backend = commands[backend]
        compile_stdout = folder / f"{backend}.compile.stdout"
        compile_stderr = folder / f"{backend}.compile.stderr"
        returncode, timeout_message, stdout, stderr = _run_process(
            commands_for_backend,
            benchmark.COMPILE_TIMEOUT,
            stdout_path=compile_stdout,
            stderr_path=compile_stderr,
        )
        record.compile_message = _summarize_process(returncode, timeout_message, stderr)
        if timeout_message is not None:
            record.compile_status = "timeout"
            records[backend] = record
            continue
        if returncode != 0:
            record.compile_status = "failed"
            records[backend] = record
            continue

        record.compile_status = "ok"
        record.artifacts["compile_stdout"] = str(compile_stdout)
        record.artifacts["compile_stderr"] = str(compile_stderr)
        asm_path = folder / f"{backend}.s"
        asm_path.write_bytes(stdout)
        record.artifacts["assembly"] = str(asm_path)

        executable = folder / f"{backend}.exe"
        link_stdout = folder / f"{backend}.link.stdout"
        link_stderr = folder / f"{backend}.link.stderr"
        returncode, timeout_message, _, stderr = _run_process(
            [str(config.gcc), str(folder / "driver.c"), str(asm_path), "-o", str(executable)],
            benchmark.LINK_TIMEOUT,
            stdout_path=link_stdout,
            stderr_path=link_stderr,
        )
        record.link_message = _summarize_process(returncode, timeout_message, stderr)
        if timeout_message is not None:
            record.link_status = "timeout"
            records[backend] = record
            continue
        if returncode != 0:
            record.link_status = "failed"
            records[backend] = record
            continue

        record.link_status = "ok"
        record.artifacts["link_stdout"] = str(link_stdout)
        record.artifacts["link_stderr"] = str(link_stderr)

        run_stdout = folder / f"{backend}.run.stdout"
        run_stderr = folder / f"{backend}.run.stderr"
        returncode, timeout_message, stdout, stderr = _run_process(
            [str(executable)],
            benchmark.RUN_TIMEOUT,
            stdout_path=run_stdout,
            stderr_path=run_stderr,
        )
        record.run_message = _summarize_process(returncode, timeout_message, stderr)
        if timeout_message is not None:
            record.run_status = "timeout"
            records[backend] = record
            continue
        if returncode != 0:
            record.run_status = "failed"
            records[backend] = record
            continue

        record.run_status = "ok"
        record.artifacts["run_stdout"] = str(run_stdout)
        record.artifacts["run_stderr"] = str(run_stderr)
        actual, problems = _parse_stdout(expected, stdout)
        record.actual = actual
        record.validation_problems = problems
        records[backend] = record

    return records


def evaluate_detailed(
    program: Program,
    folder: Path,
    config: Config,
    *,
    expected: Optional[int],
) -> CaseResult:
    """Run all backends, keeping every assembly/stdio artifact in ``folder``."""
    source_text = render_program(program)
    records = _execute_detailed_source(source_text, folder, config, expected)

    category, message, details = _classify_case(
        expected, records, replay=expected is None)

    result = CaseResult(
        expected=expected,
        category=category,
        message=message,
        details=details,
        backends=records,
    )
    (folder / "metadata.json").write_text(
        json.dumps(
            {
                "source_sha256": _sha256(source_text),
                "expected": expected,
                "category": category,
                "message": message,
                "result": result.to_dict(),
            },
            indent=2,
            ensure_ascii=False,
        )
        + "\n",
        encoding="utf-8",
    )
    return result


def evaluate_lightweight(
    program: Program,
    folder: Path,
    config: Config,
    expected: int,
) -> CaseResult:
    """Fast path for Hypothesis: reuse benchmark compile/link/run helpers.

    This writes only temporary files under ``folder``; stdout/stderr are not
    retained for passing cases.  Failure artifacts are regenerated by
    evaluate_detailed() using the minimized source.
    """
    source_text = render_program(program)
    folder.mkdir(parents=True, exist_ok=True)
    source_path = folder / "source.c"
    source_path.write_text(source_text, encoding="utf-8")
    (folder / "driver.c").write_text(DRIVER_SOURCE, encoding="utf-8")

    commands = _compile_commands(config, source_path, source_text)
    _elapsed, compile_errors = benchmark.time_compiles(folder, commands, repeats=0)
    records: dict[str, BackendRecord] = {}

    for backend in config.available_backends:
        record = BackendRecord(backend=backend)
        if backend in compile_errors:
            error = compile_errors[backend]
            is_timeout = error.startswith("timed out after")
            record.compile_status = "timeout" if is_timeout else "failed"
            record.compile_message = error
            records[backend] = record
            continue

        record.compile_status = "ok"
        values, problems = benchmark.check_assembly(
            folder, backend, config.gcc, _driver_case(expected))
        stage_problem = False
        for problem in problems:
            if problem.startswith("link timed out"):
                record.link_status = "timeout"
                record.link_message = problem
                stage_problem = True
            elif problem.startswith("link failed"):
                record.link_status = "failed"
                record.link_message = problem
                stage_problem = True
            elif problem.startswith("program timed out"):
                record.link_status = "ok"
                record.run_status = "timeout"
                record.run_message = problem
                stage_problem = True
            elif problem.startswith("program failed"):
                record.link_status = "ok"
                record.run_status = "failed"
                record.run_message = problem
                stage_problem = True
        if not stage_problem:
            record.link_status = "ok"
            record.run_status = "ok"
        if values is not None:
            record.actual = values[0] if values else None
        record.validation_problems = [
            problem for problem in problems
            if not (
                problem.startswith("link ")
                or problem.startswith("program ")
            )
        ]
        records[backend] = record

    category, message, details = _classify_case(expected, records)
    return CaseResult(
        expected=expected,
        category=category,
        message=message,
        details=details,
        backends=records,
    )


@dataclass
class RunState:
    feature: str
    config: Config
    run_dir: Path
    case_counter: int = 0
    executed: int = 0
    passed: int = 0
    case_digests: list[dict[str, Any]] = field(default_factory=list)
    first_failure_program: Optional[Program] = None
    first_failure_category: Optional[str] = None
    first_failure_message: str = ""
    first_failure_details: dict[str, Any] = field(default_factory=dict)

    def record_first_failure(
        self,
        program: Program,
        category: str,
        message: str,
        details: dict[str, Any],
    ) -> None:
        if self.first_failure_program is None:
            self.first_failure_program = program
            self.first_failure_category = category
            self.first_failure_message = message
            self.first_failure_details = details


def _program_strategy(feature: str, config: Config):
    if feature == "expression":
        return expression_program_strategy(max_depth=config.max_depth)
    if feature == "assignment":
        return assignment_program_strategy(
            max_depth=config.max_depth,
            max_variables=config.max_variables,
            max_statements=config.max_statements,
            max_block_depth=config.max_block_depth,
        )
    raise ValueError(f"unknown feature {feature!r}")


def _run_one_hypothesis_example(
    program: Program,
    config: Config,
    state: RunState,
) -> None:
    source_text = render_program(program)
    state.executed += 1
    try:
        expected = eval_program(program)
    except (UnsafeOperation, ValueError, TypeError) as exc:
        message = f"generator/evaluator error: {exc}"
        state.record_first_failure(program, GENERATOR_ERROR, message, {})
        raise GeneratorFailure(message, program=program, details={}) from exc

    state.case_counter += 1
    folder = state.run_dir / "cases" / f"hyp-{state.case_counter}"
    try:
        result = evaluate_lightweight(program, folder, config, expected)
    except Exception as exc:  # noqa: BLE001 - classify unexpected runner errors
        message = f"runner error: {type(exc).__name__}: {exc}"
        state.record_first_failure(program, GENERATOR_ERROR, message, {})
        raise GeneratorFailure(message, program=program, details={}) from exc
    finally:
        shutil.rmtree(folder, ignore_errors=True)

    if result.failed:
        assert result.category is not None
        state.record_first_failure(
            program, result.category, result.message, result.to_dict())
        cls = FAILURE_CLASSES.get(result.category, DifferentialFailure)
        raise cls(result.message, program=program, details=result.to_dict())

    state.passed += 1
    state.case_digests.append({
        "index": state.passed,
        "source_sha256": _sha256(source_text),
        "expected": expected,
    })


def _flatten_exceptions(exc: BaseException) -> list[BaseException]:
    if isinstance(exc, BaseExceptionGroup):
        leaves: list[BaseException] = []
        for child in exc.exceptions:
            leaves.extend(_flatten_exceptions(child))
        return leaves
    return [exc]


def _relative(path: Path, root: Path) -> str:
    try:
        return str(path.resolve().relative_to(root.resolve()))
    except ValueError:
        return str(path)


def _write_json(path: Path, payload: Any) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(
        json.dumps(payload, indent=2, ensure_ascii=False, sort_keys=False) + "\n",
        encoding="utf-8",
    )


def _save_detailed_case(
    program: Program,
    folder: Path,
    config: Config,
    *,
    expected: int,
) -> CaseResult:
    return evaluate_detailed(program, folder, config, expected=expected)


def _save_hypothesis_failure(
    state: RunState,
    exc: BaseException,
    config: Config,
    command: Sequence[str],
) -> list[dict[str, Any]]:
    leaves = [
        leaf for leaf in _flatten_exceptions(exc)
        if isinstance(leaf, DifferentialFailure)
    ]
    if not leaves:
        # Hypothesis internal/health-check failure: save a synthetic report.
        leaves = [GeneratorFailure(f"{type(exc).__name__}: {exc}")]

    failure_id = f"{state.feature}-{_sha256(str(exc))[:10]}"
    failure_root = state.run_dir / "failures" / failure_id
    failure_root.mkdir(parents=True, exist_ok=True)

    original_program = state.first_failure_program
    original_folder = failure_root / "original"
    original_result: Optional[CaseResult] = None
    if original_program is not None:
        try:
            expected = eval_program(original_program)
            original_result = _save_detailed_case(
                original_program, original_folder, config, expected=expected)
        except Exception as exc2:  # noqa: BLE001
            original_result = CaseResult(
                expected=None,
                category=GENERATOR_ERROR,
                message=f"could not re-run original failure: {exc2}",
                backends={},
            )
            original_folder.mkdir(parents=True, exist_ok=True)
            if original_program is not None:
                (original_folder / "source.c").write_text(
                    render_program(original_program), encoding="utf-8")

    failure_entries: list[dict[str, Any]] = []
    seen_sources: set[tuple[str, str]] = set()
    for index, leaf in enumerate(leaves, 1):
        program = leaf.program
        category = getattr(leaf, "category", GENERATOR_ERROR)
        shrunk_folder = failure_root / f"shrunk-{index}"
        shrunk_result: Optional[CaseResult] = None
        if program is not None:
            source = render_program(program)
            key = (category, source)
            if key in seen_sources:
                continue
            seen_sources.add(key)
            try:
                expected = eval_program(program)
                shrunk_result = _save_detailed_case(
                    program, shrunk_folder, config, expected=expected)
            except Exception as exc2:  # noqa: BLE001
                shrunk_result = CaseResult(
                    expected=None,
                    category=GENERATOR_ERROR,
                    message=f"could not re-run shrunk failure: {exc2}",
                    backends={},
                )
                shrunk_folder.mkdir(parents=True, exist_ok=True)
                (shrunk_folder / "source.c").write_text(source, encoding="utf-8")
        else:
            shrunk_folder.mkdir(parents=True, exist_ok=True)

        effective_category = (
            shrunk_result.category if shrunk_result is not None else category
        )
        effective_message = (
            shrunk_result.message if shrunk_result is not None else str(leaf)
        )
        shrunk_source_path = shrunk_folder / "source.c"
        original_source_path = original_folder / "source.c"
        replay_command = (
            f"{_repro_invocation()} {shlex.quote(str(config.ttc))} "
            f"--replay {shlex.quote(str(shrunk_source_path))}"
            f"{_optional_cli_options(config)}"
        )
        seed_command = (
            f"{_repro_invocation()} {shlex.quote(str(config.ttc))} "
            f"--only {state.feature} --count {config.count} --seed {config.seed} "
            f"--max-depth {config.max_depth} --max-variables {config.max_variables} "
            f"--max-statements {config.max_statements} "
            f"--max-block-depth {config.max_block_depth}"
            f"{_optional_cli_options(config)}"
        )

        failure_entries.append({
            "feature": state.feature,
            "category": effective_category,
            "message": effective_message,
            "seed": config.seed,
            "count": config.count,
            "original_source": _relative(original_source_path, state.run_dir),
            "shrunk_source": _relative(shrunk_source_path, state.run_dir),
            "artifacts": _relative(failure_root, state.run_dir),
            "replay_command": replay_command,
            "seed_reproduce_command": seed_command,
            "original_category": state.first_failure_category,
            "original_message": state.first_failure_message,
            "original_result": (
                original_result.to_dict() if original_result is not None else None
            ),
            "shrunk_result": (
                shrunk_result.to_dict() if shrunk_result is not None else None
            ),
            "hypothesis_exception": str(leaf),
        })

    metadata = {
        "feature": state.feature,
        "seed": config.seed,
        "count": config.count,
        "max_depth": config.max_depth,
        "max_variables": config.max_variables,
        "max_statements": config.max_statements,
        "max_block_depth": config.max_block_depth,
        "command": list(command),
        "hypothesis_seed": config.seed,
        "original_category": state.first_failure_category,
        "original_message": state.first_failure_message,
        "failures": failure_entries,
    }
    _write_json(failure_root / "metadata.json", metadata)
    return failure_entries


def _run_hypothesis_feature(
    config: Config,
    feature: str,
    run_dir: Path,
    command: Sequence[str],
) -> tuple[dict[str, Any], list[dict[str, Any]]]:
    state = RunState(feature=feature, config=config, run_dir=run_dir)
    strategy = _program_strategy(feature, config)

    @seed(config.seed)
    @settings(
        max_examples=config.count,
        database=None,
        deadline=None,
        verbosity=Verbosity.quiet,
        suppress_health_check=[
            HealthCheck.too_slow,
            HealthCheck.filter_too_much,
        ],
        print_blob=False,
    )
    @given(program=strategy)
    def property_case(program: Program) -> None:
        _run_one_hypothesis_example(program, config, state)

    failure_entries: list[dict[str, Any]] = []
    status = "passed"
    error_text = ""
    start = time.monotonic()
    try:
        property_case()
    except Exception as exc:  # Hypothesis raises custom failures / groups
        status = "failed"
        error_text = f"{type(exc).__name__}: {exc}"
        failure_entries = _save_hypothesis_failure(state, exc, config, command)
        if not failure_entries:
            failure_entries = [{
                "feature": feature,
                "category": GENERATOR_ERROR,
                "message": error_text,
                "seed": config.seed,
                "count": config.count,
                "replay_command": "",
            }]
    elapsed = time.monotonic() - start

    feature_report: dict[str, Any] = {
        "feature": feature,
        "status": status,
        "seed": config.seed,
        "requested": config.count,
        "executed": state.executed,
        "passed": state.passed,
        "elapsed_seconds": round(elapsed, 3),
        "failures": len(failure_entries),
        "case_digests": state.case_digests,
        "error": error_text,
    }
    return feature_report, failure_entries


def _evaluate_replay_source(
    source_text: str,
    folder: Path,
    config: Config,
) -> CaseResult:
    """Detailed replay of a source file without a Python expected-value oracle."""
    records = _execute_detailed_source(source_text, folder, config, None)

    category, message, details = _classify_case(None, records, replay=True)
    result = CaseResult(
        expected=None,
        category=category,
        message=message,
        details=details,
        backends=records,
    )
    _write_json(folder / "metadata.json", {
        "source_sha256": _sha256(source_text),
        "category": category,
        "message": message,
        "result": result.to_dict(),
    })
    return result


def _parse_args(argv: Optional[Sequence[str]]) -> Config:
    parser = argparse.ArgumentParser(
        description="TTC Hypothesis differential/property test runner")
    parser.add_argument("ttc", type=Path, help="path to the ttc executable")
    parser.add_argument("--count", type=int, default=100,
                        help="Hypothesis examples per selected feature (default: 100)")
    parser.add_argument("--seed", type=int, default=0,
                        help="Hypothesis seed; fixed seed reproduces the same cases")
    parser.add_argument("--only", choices=("all", "expression", "assignment"),
                        default="all", help="generator feature(s) to run")
    parser.add_argument("--replay", type=Path,
                        help="replay one .c file, or all top-level .c files in a directory")
    parser.add_argument("--promote", metavar="NAME",
                        help="after a failing --replay, copy source to the regression directory")
    parser.add_argument("--regressions-dir", type=Path,
                        default=SCRIPT_DIR / "differential_regressions")
    parser.add_argument("--work-dir", type=Path,
                        default=REPO_ROOT / "build" / "differential")
    parser.add_argument("--max-depth", type=int, default=4,
                        help="maximum expression recursion depth")
    parser.add_argument("--max-variables", type=int, default=3,
                        help="maximum initial local declarations per program")
    parser.add_argument("--max-statements", type=int, default=3,
                        help="maximum extra statements after the mandatory assignment")
    parser.add_argument("--max-block-depth", type=int, default=2,
                        help="maximum nested block depth")
    parser.add_argument("--test-emit-expr", type=Path, default=None,
                        help="path to the unfolded test driver (default: beside ttc)")
    parser.add_argument("--gcc", default="gcc", help="GCC driver used for linking and -O0 reference")
    parser.add_argument("--clang", default=None,
                        help="Clang -O0 reference compiler (default: auto-detect)")
    parser.add_argument("--no-clang", action="store_true",
                        help="skip Clang reference compilation")
    args = parser.parse_args(argv)

    if args.count < 1:
        parser.error("--count must be at least 1")
    if args.max_depth < 0:
        parser.error("--max-depth must be non-negative")
    if args.max_variables < 1:
        parser.error("--max-variables must be at least 1")
    if args.max_statements < 0:
        parser.error("--max-statements must be non-negative")
    if args.max_block_depth < 0:
        parser.error("--max-block-depth must be non-negative")
    if args.promote and not args.replay:
        parser.error("--promote requires --replay")
    if args.promote and args.replay and args.replay.is_dir():
        parser.error("--promote requires a single --replay source file")

    ttc = args.ttc
    test_emit_expr = args.test_emit_expr or ttc.with_name("test_emit_expr")
    if not ttc.is_file():
        parser.error(f"ttc executable not found: {ttc}")
    if not test_emit_expr.is_file():
        parser.error(
            f"unfolded test driver not found: {test_emit_expr}; "
            "build test_emit_expr or pass --test-emit-expr")

    gcc = shutil.which(args.gcc) or (
        args.gcc if Path(args.gcc).is_file() else None)
    if gcc is None:
        parser.error(f"GCC not found: {args.gcc}")

    clang: Optional[str]
    if args.no_clang:
        clang = None
    elif args.clang is not None:
        clang = shutil.which(args.clang) or (
            args.clang if Path(args.clang).is_file() else None)
        if clang is None:
            parser.error(f"Clang not found: {args.clang}")
    else:
        clang = shutil.which("clang")

    replay = args.replay.resolve() if args.replay is not None else None
    if replay is not None and not replay.exists():
        parser.error(f"--replay path does not exist: {replay}")

    return Config(
        ttc=ttc.resolve(),
        test_emit_expr=test_emit_expr.resolve(),
        gcc=gcc,
        clang=clang,
        count=args.count,
        seed=args.seed,
        only=args.only,
        max_depth=args.max_depth,
        max_variables=args.max_variables,
        max_statements=args.max_statements,
        max_block_depth=args.max_block_depth,
        work_dir=args.work_dir.resolve(),
        replay=replay,
        promote=args.promote,
        regressions_dir=args.regressions_dir.resolve(),
    )


def _new_run_dir(config: Config) -> Path:
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    base = config.work_dir / f"run-{stamp}-{os.getpid()}"
    run_dir = base
    counter = 1
    while run_dir.exists():
        run_dir = Path(f"{base}-{counter}")
        counter += 1
    run_dir.mkdir(parents=True)
    return run_dir


def _base_report(config: Config, run_dir: Path, command: Sequence[str]) -> dict[str, Any]:
    return {
        "schema_version": SCHEMA_VERSION,
        "tool": TOOL_NAME,
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "command": list(command),
        "command_line": " ".join(shlex.quote(part) for part in command),
        "seed": config.seed,
        "count": config.count,
        "only": config.only,
        "max_depth": config.max_depth,
        "max_variables": config.max_variables,
        "max_statements": config.max_statements,
        "max_block_depth": config.max_block_depth,
        "backends": {
            "ttc": str(config.ttc),
            "test_emit_expr": str(config.test_emit_expr),
            "gcc": config.gcc,
            "clang": config.clang,
        },
        "work_dir": str(run_dir),
        "features": [],
        "failures": [],
        "replay": [],
        "status": "passed",
    }


def _print_feature_summary(feature: str, report: dict[str, Any]) -> None:
    if report["status"] == "passed":
        print(
            f"[{feature}] {report['passed']}/{report['requested']} cases passed "
            f"(seed={report['seed']}, {report['elapsed_seconds']:.2f}s)"
        )
    else:
        print(
            f"[{feature}] FAILED after {report['executed']} generated attempts "
            f"({report['passed']} passed, seed={report['seed']})"
        )
        for failure in report.get("_failures", []):
            print(f"  category: {failure['category']}")
            print(f"  message: {failure['message']}")
            print(f"  original: {failure.get('original_source')}")
            print(f"  shrunk:   {failure.get('shrunk_source')}")
            print(f"  replay:   {failure.get('replay_command')}")


def _run_generation(config: Config, command: Sequence[str]) -> tuple[int, dict[str, Any], Path]:
    run_dir = _new_run_dir(config)
    report = _base_report(config, run_dir, command)
    exit_code = 0
    for feature in config.features:
        if feature == "expression" and config.max_depth < 0:
            continue
        feature_report, failures = _run_hypothesis_feature(
            config, feature, run_dir, command)
        feature_report["_failures"] = failures
        report["features"].append(feature_report)
        report["failures"].extend(failures)
        _print_feature_summary(feature, feature_report)
        if failures:
            exit_code = 1
            report["status"] = "failed"
            break
    for feature_report in report["features"]:
        feature_report.pop("_failures", None)
    report["report_path"] = str(run_dir / "report.json")
    return exit_code, report, run_dir


def _replay_sources(config: Config) -> list[Path]:
    assert config.replay is not None
    if config.replay.is_dir():
        return sorted(
            path for path in config.replay.iterdir()
            if path.is_file() and path.suffix == ".c")
    return [config.replay]


def _run_replay(config: Config, command: Sequence[str]) -> tuple[int, dict[str, Any], Path]:
    run_dir = _new_run_dir(config)
    report = _base_report(config, run_dir, command)
    sources = _replay_sources(config)
    if not sources:
        print(f"[replay] no top-level .c files in {config.replay}")
        report["report_path"] = str(run_dir / "report.json")
        return 0, report, run_dir
    exit_code = 0
    for index, source_path in enumerate(sources, 1):
        folder = run_dir / "replay" / f"{index:03d}-{source_path.stem}"
        source_text = source_path.read_text(encoding="utf-8")
        result = _evaluate_replay_source(source_text, folder, config)
        entry = {
            "source": str(source_path),
            "category": result.category,
            "message": result.message,
            "artifacts": _relative(folder, run_dir),
            "replay_command": (
                f"{_repro_invocation()} {shlex.quote(str(config.ttc))} "
                f"--replay {shlex.quote(str(source_path))}"
                f"{_optional_cli_options(config)}"
            ),
            "result": result.to_dict(),
        }
        report["replay"].append(entry)
        if result.failed:
            exit_code = 1
            report["status"] = "failed"
            report["failures"].append({
                "feature": "replay",
                "category": result.category,
                "message": result.message,
                "seed": config.seed,
                "count": config.count,
                "replay_command": entry["replay_command"],
                "artifacts": entry["artifacts"],
                "result": result.to_dict(),
            })
            print(f"[replay] FAILED {source_path}: {result.category}: {result.message}")
        else:
            print(f"[replay] passed {source_path}: {result.details.get('reference')}")

    if any(item["category"] is not None for item in report["replay"]):
        if config.promote:
            # Only promote a confirmed failing replay source.
            failed_entry = next(
                item for item in report["replay"] if item["category"] is not None)
            target_name = config.promote
            if not target_name or "/" in target_name or "\\" in target_name:
                raise SystemExit(f"invalid regression name: {target_name!r}")
            target = config.regressions_dir / f"{target_name}.c"
            if target.exists():
                raise SystemExit(f"regression already exists: {target}")
            target.parent.mkdir(parents=True, exist_ok=True)
            source_path = next(
                path for path in sources if str(path) == failed_entry["source"])
            shutil.copyfile(source_path, target)
            print(f"[promote] wrote {target}")
    elif config.promote:
        print("[promote] replay passed; nothing was promoted")

    report["report_path"] = str(run_dir / "report.json")
    return exit_code, report, run_dir


def main(argv: Optional[Sequence[str]] = None) -> int:
    config = _parse_args(argv)
    command = [sys.executable, *sys.argv] if argv is None else [
        sys.executable, "test/differential.py", *argv]
    if config.replay is not None:
        exit_code, report, run_dir = _run_replay(config, command)
    else:
        exit_code, report, run_dir = _run_generation(config, command)
    report_path = run_dir / "report.json"
    _write_json(report_path, report)
    print(f"report: {report_path}")
    if exit_code == 0:
        total = sum(item.get("passed", 0) for item in report["features"])
        if config.replay is None:
            print(f"OK: {total} passing examples across {len(report['features'])} feature(s)")
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
