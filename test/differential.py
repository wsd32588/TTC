#!/usr/bin/env python3
"""Hypothesis-powered differential testing for TTC.

Generated programs are executed through four paths:

* TTC's normal `ttc -S` path (constant folding enabled)
* TTC's `test_emit_expr` path (folding disabled)
* GCC -O0
* Clang -O0, when available

Functions may have 0..6 int parameters.  A unified GCC driver prints complete
int return values (one line per driver argument set), never exit statuses.
Several independent functions can be merged into one translation unit; on a
batch failure the batch is split recursively to isolate failing functions and
Hypothesis still shrinks the failing programs.  `--batch-size 1` preserves the
original single-case execution mode for comparison.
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


def _driver_for_signature(arity: int) -> tuple[str, list[str]]:
    arg_sets = ((),) if arity == 0 else arg_sets_for_arity(arity)
    lines = ["#include <stdio.h>", ""]
    lines.append("int target(void);" if arity == 0 else
                 "int target(" + ", ".join("int" for _ in range(arity)) + ");")
    lines.append("")
    lines.append("int main(void) {")
    labels: list[str] = []
    for index, args in enumerate(arg_sets):
        call_args = ", ".join(str(value) for value in args)
        lines.append(f'    printf("%d\\n", target({call_args}));')
        labels.append("target" if len(arg_sets) == 1 else f"target[arg{index}]")
    lines.extend(("    return 0;", "}"))
    return "\n".join(lines) + "\n", labels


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
    names = ["target"] if len(programs) == 1 else [
        f"target_{index}" for index in range(len(programs))
    ]
    source_text = "".join(
        render_program(program, name) for program, name in zip(programs, names)
    )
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


def _parse_target_arity(source_text: str) -> int:
    match = re.search(r"\bint\s+target\s*\(([^)]*)\)", source_text)
    if not match:
        raise ValueError("replay source must define int target(...)")
    params = match.group(1).strip()
    if params in ("", "void"):
        return 0
    parts = [part.strip() for part in params.split(",")]
    if not 1 <= len(parts) <= 6:
        raise ValueError("target may have at most 6 int parameters")
    return len(parts)


def _evaluate_replay_source(
    source_text: str,
    folder: Path,
    config: Config,
) -> CaseResult:
    arity = _parse_target_arity(source_text)
    driver_text, labels = _driver_for_signature(arity)
    output_count = len(labels)
    result = _execute_source(
        source_text,
        driver_text,
        [source_text],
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
) -> list[tuple[Program, CaseResult]]:
    if len(programs) == 1:
        return [(programs[0], parent_result)]
    middle = len(programs) // 2
    failures: list[tuple[Program, CaseResult]] = []
    for subset in (programs[:middle], programs[middle:]):
        if not subset:
            continue
        result = _test_batch(subset, config, state)
        if not result.failed:
            continue
        if len(subset) == 1:
            failures.append((subset[0], result))
        else:
            failures.extend(_isolate_batch_failures(
                subset, config, state, result))
    if not failures:
        # Defensive fallback for batch-only failures: check each function.
        for program in programs:
            result = _test_batch([program], config, state)
            if result.failed:
                failures.append((program, result))
    return failures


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
        state.record_first_failure(programs[0], GENERATOR_ERROR, message, {})
        raise GeneratorFailure(message, program=programs[0], details={}) from exc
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

    failures = _isolate_batch_failures(programs, config, state, result)
    if not failures:
        # The batch failed as a whole though every function passed alone.
        # Keep the batch result as a last-resort failure report.
        failures = [(programs[0], result)]
    program, singleton = failures[0]
    category = singleton.category or GENERATOR_ERROR
    state.record_first_failure(
        program, category, singleton.message, singleton.to_dict())
    cls = FAILURE_CLASSES.get(category, DifferentialFailure)
    raise cls(singleton.message, program=program, details=singleton.to_dict())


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
) -> CaseResult:
    result = execute_programs(
        [program], folder, config, keep_artifacts=True)
    _write_json(folder / "metadata.json", {
        "source_sha256": _sha256(render_program(program)),
        "expected_values": result.expected_values,
        "category": result.category,
        "message": result.message,
        "result": result.to_dict(),
    })
    return result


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

    original_program = state.first_failure_program
    original_folder = failure_root / "original"
    original_result: Optional[CaseResult] = None
    if original_program is not None:
        try:
            original_result = _save_detailed_case(
                original_program, original_folder, config)
        except Exception as exc2:  # noqa: BLE001
            original_result = CaseResult(
                expected_values=None,
                category=GENERATOR_ERROR,
                message=f"could not re-run original failure: {exc2}",
            )
            original_folder.mkdir(parents=True, exist_ok=True)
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
                shrunk_result = _save_detailed_case(
                    program, shrunk_folder, config)
            except Exception as exc2:  # noqa: BLE001
                shrunk_result = CaseResult(
                    expected_values=None,
                    category=GENERATOR_ERROR,
                    message=f"could not re-run shrunk failure: {exc2}",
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
        "batch_size": config.batch_size,
        "shrink_search_count": config.shrink_search_count,
        "effective_batch_size": config.effective_batch_size,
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
        if batch_size > 1 and state.first_failure_program is not None:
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
