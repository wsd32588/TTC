#!/usr/bin/env python3
"""Hypothesis-powered differential testing for TTC.

Generated programs are executed through four paths:

* TTC's normal `ttc -S` path (constant folding enabled)
* TTC's `test_emit_expr` path (folding disabled)
* GCC -O0
* Clang -O0, when available

Functions may have 0..6 int parameters.  A unified GCC driver prints complete
int return values (one line per driver argument set), never exit statuses.
Several independent functions can be merged into one translation unit.  On a
batch failure the original failure category is preserved:

* if one function reproduces that category, it is isolated and shrunk with a
  single-program Hypothesis run;
* otherwise the complete batch is saved, delta debugging over function sets
  finds a minimal subset that still fails with the original category, and the
  original and shrunk inputs are re-executed and confirmed before reporting;
* if shrinking cannot confirm the failure, the original batch is retained and
  the original category is preserved.

Multi-function failure inputs (``target_0``, ``target_1``, ...) and their driver
are supported by saved artifacts and by ``--replay``.  ``--batch-size 1``
preserves the original single-case execution mode for comparison.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import re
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

from hypothesis import (
    HealthCheck,
    Phase,
    Verbosity,
    given,
    seed,
    settings,
    strategies as st,
)

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

import benchmark  # noqa: E402
from diffgen import (  # noqa: E402
    Program,
    UnsafeOperation,
    arg_sets_for_arity,
    assignment_program_strategy,
    dependency_program_strategy,
    eval_program_values,
    expression_program_strategy,
    params_program_strategy,
    program_arg_sets,
    render_program,
    scope_program_strategy,
)
from diffgen.stats import CoverageAccumulator  # noqa: E402

TOOL_NAME = "ttc-differential"
SCHEMA_VERSION = 2
FEATURES = ("expression", "assignment", "dependency", "scope", "params")
BACKENDS = ("ttc", "unfolded", "gcc", "clang")
TTC_BACKENDS = ("ttc", "unfolded")
REFERENCE_BACKENDS = ("gcc", "clang")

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


class DifferentialFailure(Exception):
    category = "failure"

    def __init__(
        self,
        message: str,
        *,
        program: Program | None = None,
        programs: Sequence[Program] | None = None,
        details: dict[str, Any] | None = None,
    ) -> None:
        super().__init__(message)
        if programs is None and program is not None:
            programs = (program,)
        self.programs: tuple[Program, ...] = tuple(programs or ())
        self.program: Program | None = (
            program if program is not None
            else (self.programs[0] if len(self.programs) == 1 else None)
        )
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
    programs: Sequence[Program] | None = None,
    details: dict[str, Any] | None = None,
) -> DifferentialFailure:
    cls = FAILURE_CLASSES.get(category, DifferentialFailure)
    return cls(
        message, program=program, programs=programs, details=details)


@dataclass
class Config:
    ttc: Path
    test_emit_expr: Path
    gcc: str
    clang: Optional[str]
    count: int
    seed: int
    only: str
    batch_size: int
    shrink_search_count: int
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

    @property
    def effective_batch_size(self) -> int:
        return max(1, min(self.batch_size, self.count))

    @property
    def hypothesis_examples(self) -> int:
        return max(1, math.ceil(self.count / self.effective_batch_size))


@dataclass
class BackendRecord:
    backend: str
    compile_status: str = "not_run"
    compile_message: str = ""
    link_status: str = "not_run"
    link_message: str = ""
    run_status: str = "not_run"
    run_message: str = ""
    actual_values: Optional[list[int]] = None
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
            "actual_values": self.actual_values,
            "validation_problems": list(self.validation_problems),
            "artifacts": dict(self.artifacts),
        }


@dataclass
class CaseResult:
    expected_values: Optional[list[int]]
    category: Optional[str] = None
    message: str = ""
    details: dict[str, Any] = field(default_factory=dict)
    backends: dict[str, BackendRecord] = field(default_factory=dict)
    output_labels: list[str] = field(default_factory=list)
    timings: dict[str, dict[str, dict[str, float | int]]] = field(default_factory=dict)
    program_count: int = 1

    @property
    def failed(self) -> bool:
        return self.category is not None

    def to_dict(self) -> dict[str, Any]:
        return {
            "expected_values": self.expected_values,
            "category": self.category,
            "message": self.message,
            "details": self.details,
            "output_labels": list(self.output_labels),
            "program_count": self.program_count,
            "timings": self.timings,
            "backends": {name: record.to_dict() for name, record in self.backends.items()},
        }


def _sha256(text: str) -> str:
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def _repro_invocation() -> str:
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


def _seed_cli_options(config: Config, feature: str) -> str:
    options = (
        f"--only {feature} --count {config.count} --seed {config.seed} "
        f"--batch-size {config.batch_size} "
        f"--shrink-search-count {config.shrink_search_count} "
        f"--max-depth {config.max_depth} --max-variables {config.max_variables} "
        f"--max-statements {config.max_statements} "
        f"--max-block-depth {config.max_block_depth}"
    )
    return options + _optional_cli_options(config)


def _record_snapshot(returncode: Optional[int], stderr: bytes):
    class Snapshot:
        pass

    snapshot = Snapshot()
    snapshot.returncode = returncode
    snapshot.stdout = b""
    snapshot.stderr = stderr
    return snapshot


def _summarize_process(returncode: Optional[int], message: Optional[str], stderr: bytes) -> str:
    if message is not None:
        return message
    return benchmark.failure_text(_record_snapshot(returncode, stderr))


def _write_bytes(path: Path, data: bytes | None) -> None:
    if data is None:
        data = b""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)


def _run_timed(
    command: Sequence[str],
    timeout: float,
    *,
    stdout_path: Optional[Path] = None,
    stderr_path: Optional[Path] = None,
) -> tuple[Optional[int], Optional[str], bytes, bytes, float]:
    start = time.perf_counter()
    try:
        completed = subprocess.run(
            list(command),
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
        )
        elapsed = time.perf_counter() - start
        if stdout_path is not None:
            _write_bytes(stdout_path, completed.stdout)
        if stderr_path is not None:
            _write_bytes(stderr_path, completed.stderr)
        return completed.returncode, None, completed.stdout, completed.stderr, elapsed
    except subprocess.TimeoutExpired as exc:
        elapsed = time.perf_counter() - start
        stdout = exc.stdout or b""
        stderr = exc.stderr or b""
        if stdout_path is not None:
            _write_bytes(stdout_path, stdout)
        if stderr_path is not None:
            _write_bytes(stderr_path, stderr)
        return None, f"timed out after {timeout} s", stdout, stderr, elapsed


def _compile_commands(
    config: Config,
    source_path: Path,
) -> dict[str, list[str]]:
    commands: dict[str, list[str]] = {
        "ttc": [str(config.ttc), "-S", str(source_path)],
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


def _driver_case(expected_values: Sequence[int]) -> benchmark.Case:
    return benchmark.Case(
        name="differential",
        description="generated target() results",
        samples=tuple(
            benchmark.Sample(label=f"output {index}", expression="target()")
            for index in range(len(expected_values))
        ),
        expected=tuple(expected_values),
    )


def _parse_stdout(
    expected_values: Optional[Sequence[int]],
    output_count: int,
    stdout: bytes,
) -> tuple[Optional[list[int]], list[str]]:
    text = stdout.decode(errors="replace")
    if expected_values is None:
        placeholder = [0] * output_count
        values, problems = benchmark.check_values(_driver_case(placeholder), text)
        if values is not None:
            return list(values), []
        return None, problems
    values, problems = benchmark.check_values(_driver_case(expected_values), text)
    if values is None:
        return None, problems
    return list(values), problems


def _classify_stage_failures(
    records: dict[str, BackendRecord],
) -> tuple[Optional[str], str, dict[str, Any]]:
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
    return None, "", {}


def _classify_values(
    expected_values: Sequence[int],
    records: dict[str, BackendRecord],
) -> tuple[Optional[str], str, dict[str, Any]]:
    actual = {name: record.actual_values for name, record in records.items()}
    reference_values = [
        actual[name] for name in REFERENCE_BACKENDS
        if name in actual and actual[name] is not None
    ]

    if len(reference_values) >= 2 and len(
        {tuple(values) for values in reference_values}
    ) > 1:
        return (
            REFERENCE_DISAGREEMENT,
            f"GCC/Clang disagree: gcc={actual['gcc']}, clang={actual['clang']}",
            {"expected_values": list(expected_values), "actual_values": actual},
        )

    if any(value is None for value in actual.values()):
        return (
            RESULT_MISMATCH,
            "missing or malformed program output: "
            + ", ".join(f"{name}={value}" for name, value in actual.items()),
            {"expected_values": list(expected_values), "actual_values": actual},
        )

    if reference_values:
        reference = list(reference_values[0])
        if reference != list(expected_values):
            return (
                GENERATOR_ERROR,
                f"reference compilers returned {reference}, generator expected {list(expected_values)}",
                {"expected_values": list(expected_values), "actual_values": actual},
            )
        bad_ttc = {
            name: actual[name] for name in TTC_BACKENDS
            if name in actual and actual[name] != list(expected_values)
        }
        if bad_ttc:
            return (
                RESULT_MISMATCH,
                "TTC result differs from expected/reference: "
                + ", ".join(f"{name}={value}" for name, value in bad_ttc.items()),
                {"expected_values": list(expected_values), "actual_values": actual},
            )
        return None, "", {
            "expected_values": list(expected_values),
            "actual_values": actual,
        }

    return (
        GENERATOR_ERROR,
        "no reference compiler output available",
        {"expected_values": list(expected_values), "actual_values": actual},
    )


def _classify_case(
    expected_values: Optional[Sequence[int]],
    records: dict[str, BackendRecord],
    *,
    replay: bool = False,
) -> tuple[Optional[str], str, dict[str, Any]]:
    category, message, details = _classify_stage_failures(records)
    if category is not None:
        return category, message, details

    if replay or expected_values is None:
        actual = {name: record.actual_values for name, record in records.items()}
        references = [
            actual[name] for name in REFERENCE_BACKENDS
            if name in actual and actual[name] is not None
        ]
        if len(references) >= 2 and len(
            {tuple(values) for values in references}
        ) > 1:
            return (
                REFERENCE_DISAGREEMENT,
                f"GCC/Clang disagree: gcc={actual.get('gcc')}, clang={actual.get('clang')}",
                {"actual_values": actual},
            )
        if not references:
            return (
                RESULT_MISMATCH,
                "no reference compiler output available",
                {"actual_values": actual},
            )
        reference = list(references[0])
        ttc = {name: actual[name] for name in TTC_BACKENDS if name in actual}
        if any(value != reference for value in ttc.values()):
            return (
                RESULT_MISMATCH,
                f"TTC result differs from reference {reference}: "
                + ", ".join(f"{name}={value}" for name, value in ttc.items()),
                {"reference_values": reference, "actual_values": actual},
            )
        return None, "", {"reference_values": reference, "actual_values": actual}

    return _classify_values(expected_values, records)


def _expected_for_programs(
    programs: Sequence[Program],
) -> tuple[list[list[int]], list[int]]:
    per_program: list[list[int]] = []
    flat: list[int] = []
    for program in programs:
        values = list(eval_program_values(program))
        per_program.append(values)
        flat.extend(values)
    return per_program, flat


def _program_function_names(programs: Sequence[Program]) -> list[str]:
    if len(programs) == 1:
        return ["target"]
    return [f"target_{index}" for index in range(len(programs))]


def _render_program_set(programs: Sequence[Program]) -> str:
    names = _program_function_names(programs)
    return "".join(
        render_program(program, name)
        for program, name in zip(programs, names)
    )


def _function_signature(program: Program, name: str) -> str:
    if program.params:
        params = ", ".join(f"int {param}" for param in program.params)
    else:
        params = "void"
    return f"int {name}({params});"


def _build_driver(
    programs: Sequence[Program],
    names: Sequence[str],
) -> tuple[str, list[str]]:
    declarations: list[str] = []
    calls: list[str] = []
    labels: list[str] = []
    for program, name in zip(programs, names):
        declarations.append(_function_signature(program, name))
        arg_sets = program_arg_sets(program)
        for index, args in enumerate(arg_sets):
            call_args = ", ".join(str(value) for value in args)
            calls.append(f'    printf("%d\\n", {name}({call_args}));')
            labels.append(name if len(arg_sets) == 1 else f"{name}[arg{index}]")
    driver = (
        "#include <stdio.h>\n\n"
        + "\n".join(declarations)
        + "\n\nint main(void) {\n"
        + "\n".join(calls)
        + "\n    return 0;\n}\n"
    )
    return driver, labels


def _driver_for_functions(
    functions: Sequence[tuple[str, int]],
) -> tuple[str, list[str]]:
    declarations: list[str] = []
    calls: list[str] = []
    labels: list[str] = []
    for name, arity in functions:
        signature = "void" if arity == 0 else ", ".join(
            "int" for _ in range(arity))
        declarations.append(f"int {name}({signature});")
        arg_sets = ((),) if arity == 0 else arg_sets_for_arity(arity)
        for index, args in enumerate(arg_sets):
            call_args = ", ".join(str(value) for value in args)
            calls.append(f'    printf("%d\\n", {name}({call_args}));')
            labels.append(
                name if len(arg_sets) == 1 else f"{name}[arg{index}]")
    driver = (
        "#include <stdio.h>\n\n"
        + "\n".join(declarations)
        + "\n\nint main(void) {\n"
        + "\n".join(calls)
        + "\n    return 0;\n}\n"
    )
    return driver, labels


@dataclass(frozen=True)
class ReplayFunction:
    name: str
    arity: int
    source: str


def _strip_gnu_stack(text: str) -> str:
    return "".join(
        line for line in text.splitlines(keepends=True)
        if ".note.GNU-stack" not in line
    )


def _combine_unfolded_assembly(parts: Sequence[bytes]) -> bytes:
    if not parts:
        return b""
    if len(parts) == 1:
        return parts[0]
    texts: list[str] = []
    for index, part in enumerate(parts):
        text = _strip_gnu_stack(part.decode(errors="replace"))
        if index:
            kept = []
            for line in text.splitlines(keepends=True):
                stripped = line.strip()
                if stripped in (".intel_syntax noprefix", ".text"):
                    continue
                kept.append(line)
            text = "".join(kept)
        texts.append(text)
    return ("".join(texts) + '.section .note.GNU-stack,"",@progbits\n').encode()


def _execute_source(
    source_text: str,
    driver_text: str,
    fold_inputs: Sequence[str],
    expected_values: Optional[Sequence[int]],
    output_count: int,
    config: Config,
    folder: Path,
    *,
    keep_artifacts: bool,
    output_labels: Sequence[str] = (),
) -> CaseResult:
    """Compile/link/run one translation unit through all available backends."""
    folder.mkdir(parents=True, exist_ok=True)
    source_path = folder / "source.c"
    driver_path = folder / "driver.c"
    source_path.write_text(source_text, encoding="utf-8")
    driver_path.write_text(driver_text, encoding="utf-8")

    records: dict[str, BackendRecord] = {}
    timings: dict[str, dict[str, dict[str, float | int]]] = {}
    commands = _compile_commands(config, source_path)

    for backend in config.available_backends:
        record = BackendRecord(backend=backend)
        asm_path = folder / f"{backend}.s"
        compile_stdout_path = folder / f"{backend}.compile.stdout"
        compile_stderr_path = folder / f"{backend}.compile.stderr"
        compile_timing: dict[str, float | int] = {"seconds": 0.0, "calls": 0}

        if backend == "unfolded":
            parts: list[bytes] = []
            stderr_parts: list[bytes] = []
            failed = False
            for index, fold_source in enumerate(fold_inputs):
                stdout_target = (
                    compile_stdout_path
                    if keep_artifacts and len(fold_inputs) == 1 else None
                )
                stderr_target = (
                    compile_stderr_path
                    if keep_artifacts and len(fold_inputs) == 1 else None
                )
                returncode, timeout_message, stdout, stderr, elapsed = _run_timed(
                    [str(config.test_emit_expr), fold_source],
                    benchmark.COMPILE_TIMEOUT,
                    stdout_path=stdout_target,
                    stderr_path=stderr_target,
                )
                compile_timing["seconds"] += elapsed
                compile_timing["calls"] += 1
                stderr_parts.append(stderr)
                if keep_artifacts and len(fold_inputs) > 1:
                    _write_bytes(folder / f"unfolded.function.{index}.s", stdout)
                    _write_bytes(folder / f"unfolded.function.{index}.stderr", stderr)
                if timeout_message is not None:
                    record.compile_status = "timeout"
                    record.compile_message = (
                        f"function {index}: {timeout_message}")
                    failed = True
                    break
                if returncode != 0:
                    record.compile_status = "failed"
                    record.compile_message = (
                        f"function {index}: "
                        + _summarize_process(returncode, None, stderr))
                    failed = True
                    break
                parts.append(stdout)
            timings[backend] = {"compile": compile_timing}
            if failed:
                if keep_artifacts:
                    _write_bytes(
                        compile_stdout_path,
                        b"".join(parts) if parts else b"")
                    _write_bytes(compile_stderr_path, b"".join(stderr_parts))
                records[backend] = record
                continue

            record.compile_status = "ok"
            assembly = _combine_unfolded_assembly(parts)
            asm_path.write_bytes(assembly)
            if keep_artifacts:
                _write_bytes(compile_stdout_path, assembly)
                _write_bytes(compile_stderr_path, b"".join(stderr_parts))
                record.artifacts["compile_stdout"] = str(compile_stdout_path)
                record.artifacts["compile_stderr"] = str(compile_stderr_path)
        else:
            command = commands[backend]
            returncode, timeout_message, stdout, stderr, elapsed = _run_timed(
                command,
                benchmark.COMPILE_TIMEOUT,
                stdout_path=compile_stdout_path if keep_artifacts else None,
                stderr_path=compile_stderr_path if keep_artifacts else None,
            )
            compile_timing["seconds"] = elapsed
            compile_timing["calls"] = 1
            timings[backend] = {"compile": compile_timing}
            record.compile_message = _summarize_process(
                returncode, timeout_message, stderr)
            if timeout_message is not None:
                record.compile_status = "timeout"
                records[backend] = record
                continue
            if returncode != 0:
                record.compile_status = "failed"
                records[backend] = record
                continue
            record.compile_status = "ok"
            asm_path.write_bytes(stdout)
            if keep_artifacts:
                record.artifacts["compile_stdout"] = str(compile_stdout_path)
                record.artifacts["compile_stderr"] = str(compile_stderr_path)

        if keep_artifacts:
            record.artifacts["source"] = str(source_path)
            record.artifacts["driver"] = str(driver_path)
            record.artifacts["assembly"] = str(asm_path)

        executable = folder / f"{backend}.exe"
        link_stdout_path = folder / f"{backend}.link.stdout"
        link_stderr_path = folder / f"{backend}.link.stderr"
        returncode, timeout_message, _, stderr, elapsed = _run_timed(
            [str(config.gcc), str(driver_path), str(asm_path), "-o", str(executable)],
            benchmark.LINK_TIMEOUT,
            stdout_path=link_stdout_path if keep_artifacts else None,
            stderr_path=link_stderr_path if keep_artifacts else None,
        )
        timings[backend]["link"] = {"seconds": elapsed, "calls": 1}
        record.link_message = _summarize_process(
            returncode, timeout_message, stderr)
        if timeout_message is not None:
            record.link_status = "timeout"
            records[backend] = record
            continue
        if returncode != 0:
            record.link_status = "failed"
            records[backend] = record
            continue
        record.link_status = "ok"
        if keep_artifacts:
            record.artifacts["link_stdout"] = str(link_stdout_path)
            record.artifacts["link_stderr"] = str(link_stderr_path)

        run_stdout_path = folder / f"{backend}.run.stdout"
        run_stderr_path = folder / f"{backend}.run.stderr"
        returncode, timeout_message, stdout, stderr, elapsed = _run_timed(
            [str(executable)],
            benchmark.RUN_TIMEOUT,
            stdout_path=run_stdout_path if keep_artifacts else None,
            stderr_path=run_stderr_path if keep_artifacts else None,
        )
        timings[backend]["run"] = {"seconds": elapsed, "calls": 1}
        record.run_message = _summarize_process(
            returncode, timeout_message, stderr)
        if timeout_message is not None:
            record.run_status = "timeout"
            records[backend] = record
            continue
        if returncode != 0:
            record.run_status = "failed"
            records[backend] = record
            continue
        record.run_status = "ok"
        if keep_artifacts:
            record.artifacts["run_stdout"] = str(run_stdout_path)
            record.artifacts["run_stderr"] = str(run_stderr_path)
        actual, problems = _parse_stdout(
            expected_values, output_count, stdout)
        record.actual_values = actual
        record.validation_problems = problems
        records[backend] = record

    category, message, details = _classify_case(
        expected_values, records, replay=expected_values is None)
    return CaseResult(
        expected_values=(
            list(expected_values) if expected_values is not None else None),
        category=category,
        message=message,
        details=details,
        backends=records,
        output_labels=list(output_labels),
        timings=timings,
    )


def execute_programs(
    programs: Sequence[Program],
    folder: Path,
    config: Config,
    *,
    keep_artifacts: bool = False,
) -> CaseResult:
    if not programs:
        raise ValueError("at least one program is required")
    names = _program_function_names(programs)
    source_text = _render_program_set(programs)
    driver_text, labels = _build_driver(programs, names)
    _expected_per_program, expected_flat = _expected_for_programs(programs)
    fold_inputs = [
        render_program(program, name) for program, name in zip(programs, names)
    ]
    result = _execute_source(
        source_text,
        driver_text,
        fold_inputs,
        expected_flat,
        len(expected_flat),
        config,
        folder,
        keep_artifacts=keep_artifacts,
        output_labels=labels,
    )
    result.program_count = len(programs)
    return result


def _matching_brace(text: str, open_index: int) -> int:
    depth = 0
    state = "normal"
    index = open_index
    while index < len(text):
        char = text[index]
        nxt = text[index + 1] if index + 1 < len(text) else ""
        if state == "line":
            if char == "\n":
                state = "normal"
            index += 1
            continue
        if state == "block":
            if char == "*" and nxt == "/":
                state = "normal"
                index += 2
                continue
            index += 1
            continue
        if state == "string":
            if char == "\\":
                index += 2
                continue
            if char == '"':
                state = "normal"
            index += 1
            continue
        if state == "char":
            if char == "\\":
                index += 2
                continue
            if char == "'":
                state = "normal"
            index += 1
            continue
        if char == "/" and nxt == "/":
            state = "line"
            index += 2
            continue
        if char == "/" and nxt == "*":
            state = "block"
            index += 2
            continue
        if char == '"':
            state = "string"
            index += 1
            continue
        if char == "'":
            state = "char"
            index += 1
            continue
        if char == "{":
            depth += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return index
        index += 1
    raise ValueError("unbalanced braces in replay source")


def _parse_replay_functions(source_text: str) -> list[ReplayFunction]:
    pattern = re.compile(
        r"\bint\s+(target(?:_\d+)?)\s*\(([^)]*)\)\s*\{")
    functions: list[ReplayFunction] = []
    seen: set[str] = set()
    for match in pattern.finditer(source_text):
        name = match.group(1)
        if name in seen:
            raise ValueError(f"duplicate test function {name!r}")
        seen.add(name)
        params = match.group(2).strip()
        if params in ("", "void"):
            arity = 0
        else:
            parts = [part for part in params.split(",") if part.strip()]
            if not 1 <= len(parts) <= 6:
                raise ValueError(
                    f"{name} has unsupported parameter count {len(parts)}")
            arity = len(parts)
        close = _matching_brace(source_text, match.end() - 1)
        functions.append(ReplayFunction(
            name=name,
            arity=arity,
            source=source_text[match.start():close + 1] + "\n",
        ))
    if not functions:
        raise ValueError(
            "replay source must define int target(...) or int target_N(...)")
    return functions


def _evaluate_replay_source(
    source_text: str,
    folder: Path,
    config: Config,
    *,
    source_path: Optional[Path] = None,
) -> CaseResult:
    functions = _parse_replay_functions(source_text)
    generated_driver, labels = _driver_for_functions(
        [(function.name, function.arity) for function in functions])
    driver_text = generated_driver
    driver_source = "generated"
    if source_path is not None:
        sibling = source_path.parent / "driver.c"
        if sibling.is_file():
            sibling_text = sibling.read_text(encoding="utf-8")
            # Artifacts store the driver used for this source.  Only reuse it
            # when it has the expected number of printf result lines.
            if len(re.findall(r'printf\("%d\\n"', sibling_text)) == len(labels):
                driver_text = sibling_text
                driver_source = "sibling"
    fold_inputs = (
        [source_text] if len(functions) == 1
        else [function.source for function in functions]
    )
    output_count = len(labels)
    result = _execute_source(
        source_text,
        driver_text,
        fold_inputs,
        None,
        output_count,
        config,
        folder,
        keep_artifacts=True,
        output_labels=labels,
    )
    _write_json(folder / "metadata.json", {
        "source_sha256": _sha256(source_text),
        "expected_values": None,
        "functions": [
            {"name": function.name, "arity": function.arity}
            for function in functions
        ],
        "driver_source": driver_source,
        "category": result.category,
        "message": result.message,
        "result": result.to_dict(),
    })
    return result


@dataclass
class RunState:
    feature: str
    config: Config
    run_dir: Path
    coverage: CoverageAccumulator
    case_counter: int = 0
    executed: int = 0
    passed: int = 0
    case_digests: list[dict[str, Any]] = field(default_factory=list)
    first_failure_program: Optional[Program] = None
    first_failure_programs: Optional[tuple[Program, ...]] = None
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
        self.record_first_failure_set((program,), category, message, details)

    def record_first_failure_set(
        self,
        programs: Sequence[Program],
        category: str,
        message: str,
        details: dict[str, Any],
    ) -> None:
        if self.first_failure_programs is None:
            self.first_failure_programs = tuple(programs)
            self.first_failure_program = (
                programs[0] if len(programs) == 1 else None)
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
    if feature == "dependency":
        return dependency_program_strategy(
            max_depth=config.max_depth,
            max_variables=config.max_variables,
            max_statements=config.max_statements,
            max_block_depth=config.max_block_depth,
        )
    if feature == "scope":
        return scope_program_strategy(
            max_depth=config.max_depth,
            max_variables=config.max_variables,
            max_statements=config.max_statements,
            max_block_depth=config.max_block_depth,
        )
    if feature == "params":
        return params_program_strategy(
            max_depth=config.max_depth,
            max_variables=config.max_variables,
            max_statements=config.max_statements,
            max_block_depth=config.max_block_depth,
        )
    raise ValueError(f"unknown feature {feature!r}")


def _digest_entry(
    program: Program,
    expected_values: Sequence[int],
    index: int,
) -> dict[str, Any]:
    expected: Any = (
        expected_values[0] if len(expected_values) == 1 else list(expected_values)
    )
    return {
        "index": index,
        "source_sha256": _sha256(render_program(program)),
        "expected": expected,
    }


def _test_batch(
    programs: Sequence[Program],
    config: Config,
    state: RunState,
) -> CaseResult:
    state.case_counter += 1
    folder = state.run_dir / "cases" / f"hyp-{state.case_counter}"
    try:
        return execute_programs(
            programs, folder, config, keep_artifacts=False)
    finally:
        shutil.rmtree(folder, ignore_errors=True)


def _isolate_batch_failures(
    programs: Sequence[Program],
    config: Config,
    state: RunState,
    parent_result: CaseResult,
    target_category: Optional[str],
) -> list[tuple[Program, CaseResult]]:
    def matches(result: CaseResult) -> bool:
        return result.failed and (
            target_category is None or result.category == target_category)

    if len(programs) == 1:
        return [(programs[0], parent_result)] if matches(parent_result) else []
    middle = len(programs) // 2
    failures: list[tuple[Program, CaseResult]] = []
    for subset in (programs[:middle], programs[middle:]):
        if not subset:
            continue
        result = _test_batch(subset, config, state)
        if not result.failed:
            continue
        if len(subset) == 1:
            if matches(result):
                failures.append((subset[0], result))
        else:
            failures.extend(_isolate_batch_failures(
                subset, config, state, result, target_category))
    return failures


def _delta_debug_batch(
    programs: Sequence[Program],
    config: Config,
    state: RunState,
    target_category: str,
) -> Optional[tuple[tuple[Program, ...], CaseResult, dict[str, Any]]]:
    """Minimize the function subset that still triggers the original failure.

    This is complement/subset delta debugging (ddmin) over the function
    indices.  A candidate is retained only if a fresh execution fails with the
    same category as the original batch failure.
    """
    current = list(range(len(programs)))
    granularity = 2
    calls = 0

    def run_candidate(indices: Sequence[int]) -> Optional[CaseResult]:
        nonlocal calls
        if not indices:
            return None
        result = _test_batch([programs[i] for i in indices], config, state)
        calls += 1
        if result.failed and result.category == target_category:
            return result
        return None

    while len(current) >= 2:
        chunk_size = max(1, math.ceil(len(current) / granularity))
        chunks = [
            current[index:index + chunk_size]
            for index in range(0, len(current), chunk_size)
        ]
        reduced = False
        for chunk in chunks:
            if len(chunk) >= len(current):
                continue
            removed = set(chunk)
            candidate = [index for index in current if index not in removed]
            if run_candidate(candidate) is not None:
                current = candidate
                granularity = max(2, granularity - 1)
                reduced = True
                break
        if reduced:
            continue
        for chunk in chunks:
            if len(chunk) >= len(current):
                continue
            if run_candidate(chunk) is not None:
                current = chunk
                granularity = 2
                reduced = True
                break
        if reduced:
            continue
        if granularity >= len(current):
            break
        granularity = min(len(current), granularity * 2)

    final_result = run_candidate(current)
    if final_result is None:
        return None
    return (
        tuple(programs[index] for index in current),
        final_result,
        {
            "calls": calls,
            "original_functions": len(programs),
            "shrunk_functions": len(current),
            "reduced": len(current) < len(programs),
            "fallback": False,
        },
    )


def _run_one_hypothesis_batch(
    programs: Sequence[Program],
    config: Config,
    state: RunState,
) -> None:
    state.coverage.record_batch()
    expected_per_program: list[list[int]] = []
    for program in programs:
        try:
            expected_per_program.append(list(eval_program_values(program)))
        except (UnsafeOperation, ValueError, TypeError) as exc:
            message = f"generator/evaluator error: {exc}"
            state.record_first_failure(program, GENERATOR_ERROR, message, {})
            raise GeneratorFailure(message, program=program, details={}) from exc

    state.executed += len(programs)
    try:
        result = _test_batch(programs, config, state)
    except Exception as exc:  # noqa: BLE001
        message = f"runner error: {type(exc).__name__}: {exc}"
        state.record_first_failure_set(
            programs, GENERATOR_ERROR, message, {})
        raise GeneratorFailure(
            message, programs=programs, details={}) from exc
    state.coverage.add_timings(result.timings)

    if not result.failed:
        state.passed += len(programs)
        for program, values in zip(programs, expected_per_program):
            state.coverage.record(program, tuple(values), passed=True)
            state.case_digests.append(_digest_entry(
                program, values, len(state.case_digests) + 1))
        return

    for program, values in zip(programs, expected_per_program):
        state.coverage.record(program, tuple(values), passed=False)

    target_category = result.category or GENERATOR_ERROR
    singleton_failures = _isolate_batch_failures(
        programs, config, state, result, target_category)
    if singleton_failures:
        program, singleton = singleton_failures[0]
        category = singleton.category or target_category
        state.record_first_failure(
            program, category, singleton.message, singleton.to_dict())
        cls = FAILURE_CLASSES.get(category, DifferentialFailure)
        raise cls(
            singleton.message, program=program, details=singleton.to_dict())

    # The batch fails only as a combination: no single function reproduces the
    # original failure category.  Preserve the complete failing batch and run
    # delta debugging over function sets to find a minimal failing subset.
    original_programs = tuple(programs)
    shrunk_programs = original_programs
    shrunk_result = result
    debug_info: dict[str, Any] = {
        "calls": 0,
        "original_functions": len(programs),
        "shrunk_functions": len(programs),
        "reduced": False,
        "fallback": False,
    }
    try:
        minimized = _delta_debug_batch(
            programs, config, state, target_category)
    except Exception as exc:  # noqa: BLE001
        minimized = None
        debug_info["error"] = f"{type(exc).__name__}: {exc}"
    if minimized is not None:
        candidate_programs, candidate_result, candidate_info = minimized
        if (
            candidate_result.failed
            and candidate_result.category == target_category
        ):
            shrunk_programs = candidate_programs
            shrunk_result = candidate_result
            debug_info = candidate_info
            if not debug_info.get("reduced", False):
                debug_info["fallback"] = True
        else:
            debug_info["fallback"] = True
    else:
        debug_info["fallback"] = True
    if debug_info.get("fallback") or not (
        shrunk_result.failed and shrunk_result.category == target_category
    ):
        shrunk_programs = original_programs
        shrunk_result = result
        debug_info["fallback"] = True
        debug_info["shrunk_functions"] = len(original_programs)

    state.record_first_failure_set(
        original_programs,
        target_category,
        result.message,
        result.to_dict(),
    )
    details = shrunk_result.to_dict()
    details["failure_scope"] = "batch"
    details["original_function_count"] = len(original_programs)
    details["shrunk_function_count"] = len(shrunk_programs)
    details["delta_debug"] = debug_info
    cls = FAILURE_CLASSES.get(target_category, DifferentialFailure)
    raise cls(
        shrunk_result.message or result.message,
        programs=shrunk_programs,
        details=details,
    )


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


def _write_program_input_files(
    programs: Sequence[Program],
    folder: Path,
) -> None:
    programs = tuple(programs)
    names = _program_function_names(programs)
    folder.mkdir(parents=True, exist_ok=True)
    (folder / "source.c").write_text(
        _render_program_set(programs), encoding="utf-8")
    driver, _labels = _build_driver(programs, names)
    (folder / "driver.c").write_text(driver, encoding="utf-8")


def _save_detailed_case(
    programs: Sequence[Program] | Program,
    folder: Path,
    config: Config,
) -> CaseResult:
    if isinstance(programs, Program):
        programs = (programs,)
    programs = tuple(programs)
    if not programs:
        raise ValueError("cannot save a failure with no programs")
    shutil.rmtree(folder, ignore_errors=True)
    result = execute_programs(
        programs, folder, config, keep_artifacts=True)
    names = _program_function_names(programs)
    _write_json(folder / "metadata.json", {
        "source_sha256": _sha256(_render_program_set(programs)),
        "expected_values": result.expected_values,
        "function_count": len(programs),
        "function_names": names,
        "category": result.category,
        "message": result.message,
        "result": result.to_dict(),
    })
    return result


def _save_confirmed_case(
    programs: Sequence[Program],
    folder: Path,
    config: Config,
    expected_category: str,
) -> tuple[CaseResult, bool]:
    """Save and re-execute a failure input, confirming the expected category."""
    result = _save_detailed_case(programs, folder, config)
    if result.failed and result.category == expected_category:
        return result, True
    # Retry once: the saved original/shrunk input must be a real reproducer.
    retry = _save_detailed_case(programs, folder, config)
    return retry, bool(
        retry.failed and retry.category == expected_category)


def _leaf_programs(
    leaf: BaseException,
    fallback: Sequence[Program],
) -> tuple[Program, ...]:
    programs = tuple(getattr(leaf, "programs", ()) or ())
    if not programs:
        program = getattr(leaf, "program", None)
        if program is not None:
            programs = (program,)
    return programs if programs else tuple(fallback)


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
        leaves = [GeneratorFailure(f"{type(exc).__name__}: {exc}")]

    failure_id = f"{state.feature}-{_sha256(str(exc))[:10]}"
    failure_root = state.run_dir / "failures" / failure_id
    failure_root.mkdir(parents=True, exist_ok=True)

    original_programs = tuple(state.first_failure_programs or ())
    if not original_programs and state.first_failure_program is not None:
        original_programs = (state.first_failure_program,)
    if not original_programs:
        original_programs = _leaf_programs(leaves[0], ())

    original_folder = failure_root / "original"
    original_category = (
        state.first_failure_category
        or getattr(leaves[0], "category", None)
        or GENERATOR_ERROR
    )
    original_result: Optional[CaseResult] = None
    original_confirmed = False
    original_error = ""
    if original_programs:
        try:
            original_result, original_confirmed = _save_confirmed_case(
                original_programs, original_folder, config, original_category)
        except Exception as exc2:  # noqa: BLE001
            original_error = str(exc2)
            original_result = CaseResult(
                expected_values=None,
                category=GENERATOR_ERROR,
                message=f"could not re-run original failure: {exc2}",
            )
            try:
                _write_program_input_files(
                    original_programs, original_folder)
            except Exception as exc3:  # noqa: BLE001
                original_error += f"; write failed: {exc3}"
    else:
        original_folder.mkdir(parents=True, exist_ok=True)

    failure_entries: list[dict[str, Any]] = []
    seen_inputs: set[tuple[str, str]] = set()
    for index, leaf in enumerate(leaves, 1):
        leaf_category = (
            getattr(leaf, "category", None)
            or state.first_failure_category
            or original_category
        )
        leaf_programs = _leaf_programs(leaf, original_programs)
        if not leaf_programs:
            shrunk_folder = failure_root / f"shrunk-{index}"
            shrunk_folder.mkdir(parents=True, exist_ok=True)
            failure_entries.append({
                "feature": state.feature,
                "category": leaf_category or GENERATOR_ERROR,
                "message": str(leaf),
                "seed": config.seed,
                "count": config.count,
                "batch_size": config.batch_size,
                "shrink_search_count": config.shrink_search_count,
                "original_source": _relative(
                    original_folder / "source.c", state.run_dir),
                "shrunk_source": _relative(
                    shrunk_folder / "source.c", state.run_dir),
                "artifacts": _relative(failure_root, state.run_dir),
                "replay_command": "",
                "seed_reproduce_command": "",
                "original_category": original_category,
                "original_message": state.first_failure_message,
                "original_result": (
                    original_result.to_dict()
                    if original_result is not None else None),
                "shrunk_result": None,
                "failure_scope": "unknown",
                "original_function_count": len(original_programs),
                "shrunk_function_count": 0,
                "shrink_fallback": True,
                "original_confirmed": original_confirmed,
                "delta_debug": None,
                "hypothesis_exception": str(leaf),
            })
            continue

        key = (leaf_category, _render_program_set(leaf_programs))
        if key in seen_inputs:
            continue
        seen_inputs.add(key)

        leaf_details = getattr(leaf, "details", None) or {}
        delta_debug = leaf_details.get("delta_debug")
        fallback = bool(
            isinstance(delta_debug, dict) and delta_debug.get("fallback"))
        shrunk_folder = failure_root / f"shrunk-{index}"
        shrunk_result: Optional[CaseResult] = None
        shrunk_confirmed = False
        shrink_error = ""
        try:
            shrunk_result, shrunk_confirmed = _save_confirmed_case(
                leaf_programs, shrunk_folder, config, leaf_category)
        except Exception as exc2:  # noqa: BLE001
            shrunk_result = None
            shrink_error = str(exc2)
        if not shrunk_confirmed:
            # Requirement: if shrinking did not reproduce the failure, fall
            # back to the original failing input and keep its category.
            fallback = True
            leaf_programs = original_programs
            leaf_category = (
                original_category or state.first_failure_category
                or leaf_category or GENERATOR_ERROR)
            if original_programs:
                try:
                    shrunk_result, shrunk_confirmed = _save_confirmed_case(
                        original_programs,
                        shrunk_folder,
                        config,
                        leaf_category,
                    )
                except Exception as exc3:  # noqa: BLE001
                    shrunk_result = None
                    shrink_error = (
                        f"{shrink_error}; fallback: {exc3}".strip("; "))
            if not shrunk_confirmed:
                # Preserve the already-confirmed original result/files if a
                # repeat run failed unexpectedly.
                if original_result is not None:
                    shrunk_result = original_result
                if not (shrunk_folder / "source.c").is_file():
                    try:
                        _write_program_input_files(
                            original_programs, shrunk_folder)
                    except Exception:  # noqa: BLE001
                        pass

        effective_category = (
            shrunk_result.category
            if (
                shrunk_result is not None
                and shrunk_result.failed
                and shrunk_result.category
            )
            else leaf_category
        )
        if effective_category is None:
            effective_category = original_category or GENERATOR_ERROR
        if fallback:
            effective_category = (
                original_category or effective_category or GENERATOR_ERROR)
        effective_message = (
            shrunk_result.message
            if shrunk_result is not None and shrunk_result.message
            else str(leaf)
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
            f"{_seed_cli_options(config, state.feature)}"
        )

        failure_entries.append({
            "feature": state.feature,
            "category": effective_category,
            "message": effective_message,
            "seed": config.seed,
            "count": config.count,
            "batch_size": config.batch_size,
            "shrink_search_count": config.shrink_search_count,
            "original_source": _relative(original_source_path, state.run_dir),
            "shrunk_source": _relative(shrunk_source_path, state.run_dir),
            "artifacts": _relative(failure_root, state.run_dir),
            "replay_command": replay_command,
            "seed_reproduce_command": seed_command,
            "original_category": original_category,
            "original_message": state.first_failure_message,
            "original_result": (
                original_result.to_dict() if original_result is not None else None
            ),
            "shrunk_result": (
                shrunk_result.to_dict() if shrunk_result is not None else None
            ),
            "failure_scope": (
                "single" if len(original_programs) == 1
                else "batch" if len(original_programs) > 1 else "unknown"
            ),
            "original_function_count": len(original_programs),
            "shrunk_function_count": len(leaf_programs),
            "shrink_fallback": fallback,
            "original_confirmed": original_confirmed,
            "shrunk_confirmed": bool(
                shrunk_confirmed and shrunk_result is not None
                and shrunk_result.failed
                and shrunk_result.category == effective_category),
            "delta_debug": delta_debug,
            "shrink_error": shrink_error or None,
            "original_error": original_error or None,
            "hypothesis_exception": str(leaf),
        })

    metadata = {
        "feature": state.feature,
        "seed": config.seed,
        "count": config.count,
        "batch_size": config.batch_size,
        "shrink_search_count": config.shrink_search_count,
        "effective_batch_size": config.effective_batch_size,
        "max_depth": config.max_depth,
        "max_variables": config.max_variables,
        "max_statements": config.max_statements,
        "max_block_depth": config.max_block_depth,
        "command": list(command),
        "hypothesis_seed": config.seed,
        "original_category": original_category,
        "original_message": state.first_failure_message,
        "original_function_count": len(original_programs),
        "original_confirmed": original_confirmed,
        "shrink_fallback": bool(
            failure_entries and failure_entries[0].get("shrink_fallback")),
        "failures": failure_entries,
    }
    _write_json(failure_root / "metadata.json", metadata)
    return failure_entries


def _run_hypothesis_feature(
    config: Config,
    feature: str,
    run_dir: Path,
    command: Sequence[str],
) -> tuple[dict[str, Any], list[dict[str, Any]], CoverageAccumulator]:
    state = RunState(
        feature=feature,
        config=config,
        run_dir=run_dir,
        coverage=CoverageAccumulator(feature),
    )
    strategy = _program_strategy(feature, config)
    batch_size = config.effective_batch_size
    batch_strategy = st.lists(
        strategy,
        min_size=batch_size,
        max_size=batch_size,
        unique_by=lambda program: render_program(program),
    )
    phases = (
        [Phase.explicit, Phase.reuse, Phase.generate]
        if batch_size > 1
        else [Phase.explicit, Phase.reuse, Phase.generate, Phase.shrink]
    )

    @seed(config.seed)
    @settings(
        max_examples=config.hypothesis_examples,
        database=None,
        deadline=None,
        verbosity=Verbosity.quiet,
        suppress_health_check=[
            HealthCheck.too_slow,
            HealthCheck.filter_too_much,
            HealthCheck.large_base_example,
            HealthCheck.data_too_large,
        ],
        print_blob=False,
        phases=phases,
    )
    @given(programs=batch_strategy)
    def property_batch(programs: list[Program]) -> None:
        _run_one_hypothesis_batch(programs, config, state)

    failure_entries: list[dict[str, Any]] = []
    status = "passed"
    error_text = ""
    start = time.monotonic()
    try:
        property_batch()
    except Exception as exc:
        status = "failed"
        error_text = f"{type(exc).__name__}: {exc}"
        first_failure_programs = tuple(
            state.first_failure_programs or (
                () if state.first_failure_program is None
                else (state.first_failure_program,)
            )
        )
        if batch_size > 1 and len(first_failure_programs) == 1:
            searched = _independent_shrink_search(
                config, feature, state, state.first_failure_category)
            if searched is not None:
                program, details = searched
                exc = make_failure(
                    state.first_failure_category or GENERATOR_ERROR,
                    str(details.get("message", "searched failure")),
                    program=program,
                    details=details,
                )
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
        "max_examples": config.hypothesis_examples,
        "effective_batch_size": batch_size,
        "batch_size": config.batch_size,
        "shrink_search_count": config.shrink_search_count,
        "elapsed_seconds": round(elapsed, 3),
        "failures": len(failure_entries),
        "case_digests": state.case_digests,
        "coverage": state.coverage.to_dict(),
        "error": error_text,
    }
    return feature_report, failure_entries, state.coverage


def _independent_shrink_search(
    config: Config,
    feature: str,
    state: RunState,
    target_category: Optional[str],
) -> Optional[tuple[Program, dict[str, Any]]]:
    """Shrink a batch failure independently with a single-program Hypothesis run.

    Batch generation disables Hypothesis' own shrink phase because shrinking a
    fixed-size list of compiled programs is very expensive.  Once the batch has
    been split and the failing function isolated, this single-case property
    re-finds the same failure category and uses Hypothesis shrinking normally.
    """
    if target_category is None:
        return None
    strategy = _program_strategy(feature, config)
    target_class = FAILURE_CLASSES.get(target_category, DifferentialFailure)

    @seed(config.seed)
    @settings(
        max_examples=max(1, config.shrink_search_count),
        database=None,
        deadline=None,
        verbosity=Verbosity.quiet,
        suppress_health_check=[
            HealthCheck.too_slow,
            HealthCheck.filter_too_much,
            HealthCheck.large_base_example,
            HealthCheck.data_too_large,
        ],
        print_blob=False,
    )
    @given(program=strategy)
    def search(program: Program) -> None:
        result = _test_batch([program], config, state)
        if result.failed and result.category == target_category:
            raise target_class(
                result.message, program=program, details=result.to_dict())

    try:
        search()
    except Exception as exc:  # Hypothesis raises the shrunk failure
        for leaf in _flatten_exceptions(exc):
            if (
                isinstance(leaf, DifferentialFailure)
                and leaf.program is not None
                and leaf.category == target_category
            ):
                return leaf.program, leaf.details
    return None


def _parse_args(argv: Optional[Sequence[str]]) -> Config:
    parser = argparse.ArgumentParser(
        description="TTC Hypothesis differential/property test runner")
    parser.add_argument("ttc", type=Path, help="path to the ttc executable")
    parser.add_argument("--count", type=int, default=100,
                        help="target number of cases per selected feature (default: 100)")
    parser.add_argument("--seed", type=int, default=0,
                        help="Hypothesis seed; fixed seed reproduces the same cases")
    parser.add_argument(
        "--only", choices=("all",) + FEATURES, default="all",
        help="generator feature(s) to run")
    parser.add_argument("--batch-size", type=int, default=20,
                        help="functions per translation unit (default: 20; 1 = original single-case mode)")
    parser.add_argument("--shrink-search-count", type=int, default=100,
                        help="single-case Hypothesis search budget for shrinking a batch failure")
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
                        help="maximum extra statements")
    parser.add_argument("--max-block-depth", type=int, default=2,
                        help="maximum nested block depth")
    parser.add_argument("--test-emit-expr", type=Path, default=None,
                        help="path to the unfolded test driver (default: beside ttc)")
    parser.add_argument("--gcc", default="gcc",
                        help="GCC driver used for linking and -O0 reference")
    parser.add_argument("--clang", default=None,
                        help="Clang -O0 reference compiler (default: auto-detect)")
    parser.add_argument("--no-clang", action="store_true",
                        help="skip Clang reference compilation")
    args = parser.parse_args(argv)

    if args.count < 1:
        parser.error("--count must be at least 1")
    if args.batch_size < 1:
        parser.error("--batch-size must be at least 1")
    if args.shrink_search_count < 1:
        parser.error("--shrink-search-count must be at least 1")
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
        batch_size=args.batch_size,
        shrink_search_count=args.shrink_search_count,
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
        "batch_size": config.batch_size,
        "shrink_search_count": config.shrink_search_count,
        "effective_batch_size": config.effective_batch_size,
        "hypothesis_examples": config.hypothesis_examples,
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
        "coverage": CoverageAccumulator("all").to_dict(),
        "status": "passed",
    }


def _print_feature_summary(feature: str, report: dict[str, Any]) -> None:
    coverage = report.get("coverage", {})
    source = coverage.get("source_coverage", {})
    if report["status"] == "passed":
        print(
            f"[{feature}] {report['passed']}/{report['requested']} cases passed "
            f"(unique={source.get('unique_sources', '?')}, "
            f"dup={source.get('duplicate_rate', 0.0):.1%}, "
            f"batches={source.get('batches', '?')}, seed={report['seed']}, "
            f"{report['elapsed_seconds']:.2f}s)"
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
            original_count = failure.get("original_function_count", 1)
            shrunk_count = failure.get("shrunk_function_count", 1)
            if original_count > 1 or shrunk_count > 1:
                print(
                    f"  functions: original={original_count}, "
                    f"shrunk={shrunk_count}, "
                    f"fallback={failure.get('shrink_fallback', False)}")
            print(f"  replay:   {failure.get('replay_command')}")


def _run_generation(config: Config, command: Sequence[str]) -> tuple[int, dict[str, Any], Path]:
    run_dir = _new_run_dir(config)
    report = _base_report(config, run_dir, command)
    overall = CoverageAccumulator("all")
    exit_code = 0
    for feature in config.features:
        feature_report, failures, coverage = _run_hypothesis_feature(
            config, feature, run_dir, command)
        feature_report["_failures"] = failures
        overall.merge(coverage)
        report["features"].append(feature_report)
        report["failures"].extend(failures)
        _print_feature_summary(feature, feature_report)
        if failures:
            exit_code = 1
            report["status"] = "failed"
            break
    for feature_report in report["features"]:
        feature_report.pop("_failures", None)
    report["coverage"] = overall.to_dict()
    report["report_path"] = str(run_dir / "report.json")
    return exit_code, report, run_dir


def _replay_sources(config: Config) -> list[Path]:
    assert config.replay is not None
    if config.replay.is_dir():
        if (
            (config.replay / "source.c").is_file()
            and (config.replay / "driver.c").is_file()
        ):
            return [config.replay / "source.c"]
        return sorted(
            path for path in config.replay.iterdir()
            if path.is_file() and path.suffix == ".c"
            and path.name != "driver.c")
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
        result = _evaluate_replay_source(
            source_text, folder, config, source_path=source_path)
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
            print(f"[replay] passed {source_path}: {result.details.get('reference_values')}")

    if any(item["category"] is not None for item in report["replay"]):
        if config.promote:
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
            print(f"OK: {total} passing cases across {len(report['features'])} feature(s)")
    return exit_code


if __name__ == "__main__":
    raise SystemExit(main())
