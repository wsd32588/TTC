#!/usr/bin/env python3
"""Self-checks for the TTC differential generator, without touching TTC source.

Runs:
* Hypothesis property tests for C division/remainder, unsigned wraparound,
  literal suffixes, and generated-program safety.
* A simulated wrong-result compiler (a tiny fake test_emit_expr) to verify
  failure detection, Hypothesis shrinking, artifact retention, replay, and
  promotion into a temporary regression directory.
* A simulated compile failure to verify that stage is distinguished.
* A simulated TTC that fails only for multi-function translation units, to
  verify complete-batch preservation, function-set delta debugging,
  re-execution confirmation, fallback, and multi-function replay with drivers.
* A fixed-seed reproducibility check against the real TTC build.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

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
    assume,
    given,
    seed,
    settings,
    strategies as st,
)

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from diffgen import (  # noqa: E402
    Assign,
    Block,
    ChainAssign,
    Decl,
    I32,
    I64_LONG,
    INT_MAX,
    INT_MIN,
    U32,
    U64_LONG,
    U64_LLONG,
    LiteralError,
    arg_sets_for_arity,
    assignment_program_strategy,
    binary_op,
    c_div,
    c_mod,
    dependency_program_strategy,
    eval_program,
    eval_program_values,
    expression_depth,
    expression_program_strategy,
    literal_type,
    params_program_strategy,
    program_arg_sets,
    program_has_assignments,
    referenced_names,
    render_program,
    scope_program_strategy,
)
from diffgen.stats import _syntax_features  # noqa: E402

WORK_ROOT = REPO_ROOT / "build" / "differential" / "selftest"
SETTINGS = settings(
    max_examples=200,
    database=None,
    deadline=None,
    suppress_health_check=[
        HealthCheck.too_slow,
        HealthCheck.filter_too_much,
    ],
)


@seed(20261225)
@SETTINGS
@given(
    st.integers(min_value=INT_MIN, max_value=INT_MAX),
    st.integers(min_value=-1000, max_value=1000).filter(lambda value: value != 0),
)
def property_signed_division(lhs: int, rhs: int) -> None:
    assume(not (lhs == INT_MIN and rhs == -1))
    _, quotient = binary_op("/", I32, lhs, I32, rhs)
    _, remainder = binary_op("%", I32, lhs, I32, rhs)
    assert quotient * rhs + remainder == lhs
    assert abs(remainder) < abs(rhs)
    assert remainder == 0 or (remainder < 0) == (lhs < 0)
    expected_q = abs(lhs) // abs(rhs)
    if (lhs < 0) != (rhs < 0):
        expected_q = -expected_q
    assert quotient == expected_q


@seed(20261225)
@SETTINGS
@given(
    st.integers(min_value=0, max_value=(1 << 32) - 1),
    st.integers(min_value=0, max_value=(1 << 32) - 1),
    st.sampled_from(("+", "-", "*")),
)
def property_unsigned_wrap(lhs: int, rhs: int, op: str) -> None:
    result_type, value = binary_op(op, U32, lhs, U32, rhs)
    assert result_type == U32
    expected = {"+": lhs + rhs, "-": lhs - rhs, "*": lhs * rhs}[op] & 0xFFFF_FFFF
    assert value == expected


@seed(20261225)
@SETTINGS
@given(
    st.integers(min_value=0, max_value=(1 << 64) - 1),
    st.integers(min_value=0, max_value=(1 << 64) - 1),
    st.sampled_from(("+", "-", "*")),
)
def property_unsigned_64_wrap(lhs: int, rhs: int, op: str) -> None:
    result_type, value = binary_op(op, U64_LLONG, lhs, U64_LLONG, rhs)
    assert result_type == U64_LLONG
    expected = {"+": lhs + rhs, "-": lhs - rhs, "*": lhs * rhs}[op] & ((1 << 64) - 1)
    assert value == expected


def check_explicit_semantics() -> None:
    samples = [
        (-7, 3, -2, -1),
        (7, -3, -2, 1),
        (-7, -3, 2, -1),
        (7, 3, 2, 1),
    ]
    for lhs, rhs, quotient, remainder in samples:
        assert c_div(lhs, rhs) == quotient, (lhs, rhs)
        assert c_mod(lhs, rhs) == remainder, (lhs, rhs)

    assert literal_type(0, "") == I32
    assert literal_type((1 << 31) - 1, "") == I32
    assert literal_type(1 << 31, "") == I64_LONG
    assert literal_type((1 << 32) - 1, "u") == U32
    assert literal_type(1 << 32, "u") == U64_LONG
    assert literal_type((1 << 64) - 1, "ull") == U64_LLONG
    try:
        literal_type(1 << 63, "ll")
    except LiteralError:
        pass
    else:
        raise AssertionError("1<<63 with ll should not fit long long")


def _max_expr_depth(program) -> int:
    def stmt_depth(stmt) -> int:
        if isinstance(stmt, Decl):
            return expression_depth(stmt.init)
        if isinstance(stmt, Assign):
            return expression_depth(stmt.expr)
        if isinstance(stmt, Block):
            return max((stmt_depth(child) for child in stmt.stmts), default=0)
        raise TypeError(type(stmt).__name__)

    return max(
        [expression_depth(program.return_expr)]
        + [stmt_depth(stmt) for stmt in program.body]
    )


def check_failure_categories() -> None:
    import differential as diff

    def record(name: str, actual: list[int]) -> diff.BackendRecord:
        item = diff.BackendRecord(backend=name)
        item.compile_status = "ok"
        item.link_status = "ok"
        item.run_status = "ok"
        item.actual_values = list(actual)
        return item

    def records(ttc: list[int], unfolded: list[int], gcc: list[int], clang: list[int]):
        return {
            "ttc": record("ttc", ttc),
            "unfolded": record("unfolded", unfolded),
            "gcc": record("gcc", gcc),
            "clang": record("clang", clang),
        }

    assert diff._classify_case([5], records([5], [5], [5], [5]))[0] is None
    assert diff._classify_case(
        [5], records([5], [5], [6], [5]))[0] == diff.REFERENCE_DISAGREEMENT
    assert diff._classify_case(
        [5], records([6], [5], [5], [5]))[0] == diff.RESULT_MISMATCH
    assert diff._classify_case(
        [5], records([6], [6], [6], [6]))[0] == diff.GENERATOR_ERROR
    # Multiple output values (parameterized functions) must compare all lines.
    assert diff._classify_case(
        [1, 2], records([1, 2], [1, 2], [1, 2], [1, 2]))[0] is None
    assert diff._classify_case(
        [1, 2], records([1, 3], [1, 2], [1, 2], [1, 2]))[0] == diff.RESULT_MISMATCH

    compile_failed = records([5], [5], [5], [5])
    compile_failed["ttc"].compile_status = "failed"
    assert diff._classify_case([5], compile_failed)[0] == diff.COMPILE_FAILURE

    link_failed = records([5], [5], [5], [5])
    link_failed["gcc"].link_status = "failed"
    assert diff._classify_case(
        [5], link_failed)[0] == diff.ASSEMBLE_OR_LINK_FAILURE

    run_failed = records([5], [5], [5], [5])
    run_failed["gcc"].run_status = "failed"
    assert diff._classify_case([5], run_failed)[0] == diff.RUN_FAILURE

    for backend in ("ttc", "unfolded", "gcc"):
        item = diff.BackendRecord(backend=backend)
        item.compile_status = "timeout"
        others = {
            name: record(name, [5])
            for name in ("ttc", "unfolded", "gcc", "clang")
        }
        others[backend] = item
        assert diff._classify_case([5], others)[0] == diff.TIMEOUT


@seed(20261225)
@settings(
    max_examples=30,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
@given(assignment_program_strategy(
    max_depth=2, max_variables=2, max_statements=2, max_block_depth=2))
def property_assignment_generator(program) -> None:
    value = eval_program(program)
    assert INT_MIN <= value <= INT_MAX
    assert _max_expr_depth(program) <= 2
    source = render_program(program)
    assert source.count("(") == source.count(")")
    assert "int target(void)" in source


@seed(20261225)
@settings(
    max_examples=50,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
@given(expression_program_strategy(max_depth=3))
def property_expression_generator(program) -> None:
    value = eval_program(program)
    assert INT_MIN <= value <= INT_MAX
    assert _max_expr_depth(program) <= 3
    source = render_program(program)
    assert source.count("(") == source.count(")")


def _all_stmts(stmts):
    for stmt in stmts:
        yield stmt
        if isinstance(stmt, Block):
            yield from _all_stmts(stmt.stmts)


def _is_self_update(stmt) -> bool:
    if isinstance(stmt, Assign):
        return stmt.name in referenced_names(stmt.expr)
    if isinstance(stmt, ChainAssign):
        refs = referenced_names(stmt.expr)
        return any(target in refs for target in stmt.targets)
    return False


@seed(20261225)
@settings(
    max_examples=30,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
@given(dependency_program_strategy(
    max_depth=2, max_variables=3, max_statements=2, max_block_depth=2))
def property_dependency_generator(program) -> None:
    values = eval_program_values(program)
    assert len(values) == 1
    assert INT_MIN <= values[0] <= INT_MAX
    assert referenced_names(program.return_expr)
    removed = eval_program_values(program, skip_assignments=True)
    assert removed != values, "dependency return must change without assignments"
    statements = list(_all_stmts(program.body))
    assert any(isinstance(stmt, ChainAssign) for stmt in statements)
    assert any(_is_self_update(stmt) for stmt in statements)


@seed(20261225)
@settings(
    max_examples=30,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
@given(scope_program_strategy(
    max_depth=2, max_variables=3, max_statements=2, max_block_depth=2))
def property_scope_generator(program) -> None:
    values = eval_program_values(program)
    assert len(values) == 1 and INT_MIN <= values[0] <= INT_MAX
    features = _syntax_features(program)
    assert features["shadowing_declarations"] >= 1
    assert features["max_nested_scope_depth"] >= 2
    assert referenced_names(program.return_expr)


@seed(20261225)
@settings(
    max_examples=30,
    database=None,
    deadline=None,
    suppress_health_check=[HealthCheck.too_slow],
)
@given(params_program_strategy(
    max_depth=2, max_variables=2, max_statements=2, max_block_depth=2))
def property_params_generator(program) -> None:
    arity = len(program.params)
    assert 1 <= arity <= 6
    assert program_arg_sets(program) == arg_sets_for_arity(arity)
    values = eval_program_values(program)
    assert len(values) == len(arg_sets_for_arity(arity))
    assert all(INT_MIN <= value <= INT_MAX for value in values)
    assert len(set(values)) > 1, "driver arguments must affect the result"
    features = _syntax_features(program)
    assert features["parameter_reads"] >= arity
    assert features["returns_referencing_parameters"] == 1


def _find_ttc() -> Path:
    for candidate in (REPO_ROOT / "build" / "ttc", REPO_ROOT / "build" / "clean" / "ttc"):
        if candidate.is_file():
            return candidate
    raise FileNotFoundError(
        "build/ttc not found; build TTC before running differential_selftest.py")


def _find_test_emit_expr(ttc: Path) -> Path:
    for candidate in (
        ttc.with_name("test_emit_expr"),
        REPO_ROOT / "build" / "test_emit_expr",
        REPO_ROOT / "build" / "clean" / "test_emit_expr",
    ):
        if candidate.is_file():
            return candidate
    raise FileNotFoundError("test_emit_expr not found next to ttc or in build/")


def _run_cli(args: list[str], timeout: int = 300) -> subprocess.CompletedProcess[str]:
    command = [sys.executable, str(SCRIPT_DIR / "differential.py"), *args]
    return subprocess.run(
        command, cwd=REPO_ROOT, text=True, capture_output=True, timeout=timeout)


def _report_path(proc: subprocess.CompletedProcess[str]) -> Path:
    matches = re.findall(r"^report: (.+)$", proc.stdout, flags=re.MULTILINE)
    if not matches:
        raise AssertionError(
            f"no report path in stdout:\n{proc.stdout}\nstderr:\n{proc.stderr}")
    return Path(matches[-1]).resolve()


def _write_script(path: Path, body: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(body, encoding="utf-8")
    path.chmod(0o755)


FAILING_EMIT = """#!/bin/sh
echo "simulated test_emit_expr failure" >&2
exit 7
"""


def _wrong_result_emit(real_test_emit_expr: Path, marker: str = "*") -> str:
    """A fake unfolded backend that is only wrong for programs containing marker.

    Other programs are delegated to the real test_emit_expr, so Hypothesis can
    shrink a failing example down to the smallest program containing the
    selected marker instead of every program failing immediately.
    """
    lines = [
        "#!/usr/bin/env python3",
        "import re",
        "import subprocess",
        "import sys",
        "",
        f"REAL = {str(real_test_emit_expr)!r}",
        'source = sys.argv[1] if len(sys.argv) > 1 else ""',
        "match = re.search(r'\\bint\\s+(target(?:_\\d+)?)\\s*\\(', source)",
        "name = match.group(1) if match else 'target'",
        f"if {marker!r} in source:",
        "    sys.stdout.write(",
        "        '.intel_syntax noprefix\\n'",
        "        '.text\\n'",
        "        f'.globl {name}\\n'",
        "        f'{name}:\\n'",
        "        '    mov rax, 12345\\n'",
        "        '    ret\\n'",
        "        '.section .note.GNU-stack,\"\",@progbits\\n'",
        "    )",
        "else:",
        "    raise SystemExit(subprocess.call([REAL, *sys.argv[1:]]))",
    ]
    return "\n".join(lines) + "\n"


def _multi_function_failing_ttc(real_ttc: Path, min_functions: int = 2) -> str:
    """Fake TTC compiler that fails only for translation units with N+ functions."""
    lines = [
        "#!/usr/bin/env python3",
        "import re",
        "import subprocess",
        "import sys",
        "from pathlib import Path",
        "",
        f"REAL = {str(real_ttc)!r}",
        f"MIN_FUNCTIONS = {min_functions}",
        "args = sys.argv[1:]",
        "source = None",
        "for arg in args:",
        "    if arg.startswith('-'):",
        "        continue",
        "    path = Path(arg)",
        "    if path.is_file():",
        "        source = path",
        "        break",
        "if source is None:",
        "    raise SystemExit(subprocess.call([REAL, *args]))",
        "text = source.read_text(encoding='utf-8', errors='replace')",
        "count = len(re.findall(",
        "    r'\\bint\\s+target(?:_\\d+)?\\s*\\([^)]*\\)\\s*\\{', text))",
        "if count >= MIN_FUNCTIONS:",
        "    sys.stderr.write(",
        "        f'simulated ttc multi-function failure: {count} functions\\n')",
        "    raise SystemExit(7)",
        "raise SystemExit(subprocess.call([REAL, *args]))",
    ]
    return "\n".join(lines) + "\n"


def _source_function_names(text: str) -> list[str]:
    return re.findall(r"\bint\s+(target(?:_\d+)?)\s*\(", text)


def _assert_multi_function_artifacts(
    failure: dict,
    run_dir: Path,
    report: dict,
) -> None:
    root = run_dir / failure["artifacts"]
    for subdir, expected_count in (("original", 3), ("shrunk-1", 2)):
        folder = root / subdir
        for filename in ("source.c", "driver.c", "ttc.compile.stderr",
                         "unfolded.s", "gcc.s"):
            assert (folder / filename).is_file(), (folder, filename)
        if report["backends"].get("clang"):
            assert (folder / "clang.s").is_file(), folder
        source_text = (folder / "source.c").read_text()
        assert len(_source_function_names(source_text)) == expected_count, source_text
        driver_text = (folder / "driver.c").read_text()
        assert len(re.findall(r'printf\("%d\\n"', driver_text)) == expected_count
        assert "simulated ttc multi-function failure" in (
            folder / "ttc.compile.stderr").read_text()
        metadata = json.loads((folder / "metadata.json").read_text())
        assert metadata["function_count"] == expected_count
        assert len(metadata["expected_values"]) == expected_count
        assert metadata["category"] == "compile_failure"


def _artifact_backends(report: dict) -> tuple[str, ...]:
    if report["backends"].get("clang"):
        return ("ttc", "unfolded", "gcc", "clang")
    return ("ttc", "unfolded", "gcc")


def _check_artifacts(failure: dict, run_dir: Path, report: dict) -> None:
    root = run_dir / failure["artifacts"]
    for subdir in ("original", "shrunk-1"):
        folder = root / subdir
        assert (folder / "source.c").is_file(), folder
        assert (folder / "driver.c").is_file(), folder
        for backend in _artifact_backends(report):
            assert (folder / f"{backend}.s").is_file(), (folder, backend)
            assert (folder / f"{backend}.compile.stderr").is_file(), (folder, backend)
            assert (folder / f"{backend}.run.stdout").is_file(), (folder, backend)
            assert (folder / f"{backend}.run.stderr").is_file(), (folder, backend)


def check_simulated_wrong_result(ttc: Path) -> None:
    root = WORK_ROOT / "wrong_result"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    fake = root / "fake_wrong_emit.py"
    _write_script(fake, _wrong_result_emit(_find_test_emit_expr(ttc)))
    work = root / "runs"

    proc = _run_cli([
        str(ttc), "--only", "expression", "--count", "12", "--seed", "7",
        "--batch-size", "1",
        "--test-emit-expr", str(fake), "--work-dir", str(work),
    ])
    assert proc.returncode == 1, (proc.stdout, proc.stderr)
    report_path = _report_path(proc)
    report = json.loads(report_path.read_text())
    run_dir = report_path.parent
    assert report["status"] == "failed"
    assert report["seed"] == 7
    failure = report["failures"][0]
    assert failure["category"] == "result_mismatch", failure
    assert failure["seed"] == 7
    assert "--replay" in failure["replay_command"]

    original = run_dir / failure["original_source"]
    shrunk = run_dir / failure["shrunk_source"]
    assert original.is_file() and shrunk.is_file()
    original_text = original.read_text()
    shrunk_text = shrunk.read_text()
    assert len(shrunk_text) < len(original_text), (
        f"Hypothesis did not shrink the example:\noriginal:\n{original_text}\n"
        f"shrunk:\n{shrunk_text}")
    assert "*" in shrunk_text, f"shrunk example lost the failing feature:\n{shrunk_text}"
    assert "return" in shrunk_text
    _check_artifacts(failure, run_dir, report)

    # Replay the minimized source through the same simulated broken backend.
    replay_proc = _run_cli([
        str(ttc), "--replay", str(shrunk), "--test-emit-expr", str(fake),
        "--work-dir", str(root / "replay_runs"),
    ])
    assert replay_proc.returncode == 1, (replay_proc.stdout, replay_proc.stderr)
    replay_report = json.loads(
        _report_path(replay_proc).read_text())
    assert replay_report["replay"][0]["category"] == "result_mismatch"

    # Explicit promotion into a temporary permanent-regression directory.
    regressions = root / "regressions"
    promote_proc = _run_cli([
        str(ttc), "--replay", str(shrunk), "--test-emit-expr", str(fake),
        "--promote", "simulated_wrong_result",
        "--regressions-dir", str(regressions),
        "--work-dir", str(root / "promote_runs"),
    ])
    assert promote_proc.returncode == 1, (promote_proc.stdout, promote_proc.stderr)
    promoted = regressions / "simulated_wrong_result.c"
    assert promoted.is_file()
    assert promoted.read_text() == shrunk_text
    dir_replay = _run_cli([
        str(ttc), "--replay", str(regressions), "--test-emit-expr", str(fake),
        "--work-dir", str(root / "directory_replay_runs"),
    ])
    assert dir_replay.returncode == 1, (dir_replay.stdout, dir_replay.stderr)
    dir_report = json.loads(_report_path(dir_replay).read_text())
    assert dir_report["replay"][0]["category"] == "result_mismatch"


def check_simulated_batch_failure(ttc: Path) -> None:
    root = WORK_ROOT / "batch_wrong_result"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    fake = root / "fake_wrong_emit.py"
    _write_script(fake, _wrong_result_emit(_find_test_emit_expr(ttc), marker="+"))
    proc = _run_cli([
        str(ttc), "--only", "expression", "--count", "12", "--seed", "42",
        "--batch-size", "4", "--shrink-search-count", "40",
        "--test-emit-expr", str(fake), "--work-dir", str(root / "runs"),
    ])
    assert proc.returncode == 1, (proc.stdout, proc.stderr)
    report_path = _report_path(proc)
    report = json.loads(report_path.read_text())
    assert report["batch_size"] == 4
    assert report["hypothesis_examples"] == 3
    assert report["status"] == "failed"
    failure = report["failures"][0]
    assert failure["category"] == "result_mismatch", failure
    run_dir = report_path.parent
    original = run_dir / failure["original_source"]
    shrunk = run_dir / failure["shrunk_source"]
    assert original.is_file() and shrunk.is_file()
    original_text = original.read_text()
    shrunk_text = shrunk.read_text()
    assert "int target(void)" in original_text
    assert len(shrunk_text) < len(original_text)
    assert "+" in shrunk_text
    _check_artifacts(failure, run_dir, report)

    replay_proc = _run_cli([
        str(ttc), "--replay", str(shrunk), "--test-emit-expr", str(fake),
        "--work-dir", str(root / "replay_runs"),
    ])
    assert replay_proc.returncode == 1, (replay_proc.stdout, replay_proc.stderr)
    replay_report = json.loads(_report_path(replay_proc).read_text())
    assert replay_report["replay"][0]["category"] == "result_mismatch"


def check_simulated_compile_failure(ttc: Path) -> None:
    root = WORK_ROOT / "compile_failure"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    fake = root / "fake_failing_emit.sh"
    _write_script(fake, FAILING_EMIT)
    proc = _run_cli([
        str(ttc), "--only", "expression", "--count", "3", "--seed", "7",
        "--batch-size", "1",
        "--test-emit-expr", str(fake), "--work-dir", str(root / "runs"),
    ])
    assert proc.returncode == 1, (proc.stdout, proc.stderr)
    report_path = _report_path(proc)
    report = json.loads(report_path.read_text())
    failure = report["failures"][0]
    assert failure["category"] == "compile_failure", failure
    run_dir = report_path.parent
    assert (run_dir / failure["shrunk_source"]).is_file()


def check_simulated_multi_function_failure(ttc: Path) -> None:
    root = WORK_ROOT / "multi_function_failure"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    real_emit = _find_test_emit_expr(ttc)
    fake_ttc = root / "fake_multi_ttc.py"
    _write_script(fake_ttc, _multi_function_failing_ttc(ttc, min_functions=2))
    proc = _run_cli([
        str(fake_ttc), "--only", "expression", "--count", "6", "--seed", "42",
        "--batch-size", "3", "--test-emit-expr", str(real_emit),
        "--work-dir", str(root / "runs"),
    ])
    assert proc.returncode == 1, (proc.stdout, proc.stderr)
    report_path = _report_path(proc)
    report = json.loads(report_path.read_text())
    assert report["status"] == "failed"
    failure = report["failures"][0]
    run_dir = report_path.parent
    assert failure["category"] == "compile_failure", failure
    assert failure["original_category"] == "compile_failure", failure
    assert failure["message"].startswith("ttc compile failed")
    assert failure["failure_scope"] == "batch", failure
    assert failure["original_function_count"] == 3, failure
    assert failure["shrunk_function_count"] == 2, failure
    assert failure["shrink_fallback"] is False, failure
    assert failure["original_confirmed"] is True, failure
    assert failure["shrunk_confirmed"] is True, failure
    delta = failure["delta_debug"]
    assert delta and delta["calls"] > 0, delta
    assert delta["original_functions"] == 3, delta
    assert delta["shrunk_functions"] == 2, delta
    assert delta["fallback"] is False, delta

    original_result = failure["original_result"]
    shrunk_result = failure["shrunk_result"]
    assert original_result["category"] == "compile_failure"
    assert shrunk_result["category"] == "compile_failure"
    assert len(original_result["expected_values"]) == 3
    assert len(shrunk_result["expected_values"]) == 2
    assert original_result["backends"]["ttc"]["compile_status"] == "failed"
    assert shrunk_result["backends"]["ttc"]["compile_status"] == "failed"
    assert "3 functions" in (
        original_result["backends"]["ttc"]["compile_message"])
    assert "2 functions" in (
        shrunk_result["backends"]["ttc"]["compile_message"])
    assert original_result["backends"]["gcc"]["actual_values"] is not None
    assert len(original_result["backends"]["gcc"]["actual_values"]) == 3
    assert shrunk_result["backends"]["gcc"]["actual_values"] is not None
    assert len(shrunk_result["backends"]["gcc"]["actual_values"]) == 2

    original_text = (run_dir / failure["original_source"]).read_text()
    shrunk_text = (run_dir / failure["shrunk_source"]).read_text()
    assert _source_function_names(original_text) == [
        "target_0", "target_1", "target_2"]
    assert _source_function_names(shrunk_text) == ["target_0", "target_1"]
    assert len(shrunk_text) < len(original_text)
    _assert_multi_function_artifacts(failure, run_dir, report)

    # Replay original with the sibling driver preserved in the artifact dir.
    replay_original = _run_cli([
        str(fake_ttc), "--replay", str(run_dir / failure["original_source"]),
        "--test-emit-expr", str(real_emit),
        "--work-dir", str(root / "replay_original"),
    ])
    assert replay_original.returncode == 1, (
        replay_original.stdout, replay_original.stderr)
    replay_report = json.loads(_report_path(replay_original).read_text())
    replay_entry = replay_report["replay"][0]
    assert replay_entry["category"] == "compile_failure", replay_entry
    replay_artifact = _report_path(replay_original).parent / replay_entry["artifacts"]
    replay_metadata = json.loads((replay_artifact / "metadata.json").read_text())
    assert len(replay_metadata["functions"]) == 3
    assert replay_metadata["driver_source"] == "sibling"
    assert (replay_artifact / "driver.c").is_file()
    assert len(re.findall(
        r'printf\("%d\\n"', (replay_artifact / "driver.c").read_text())) == 3
    assert len(replay_metadata["result"]["backends"]["gcc"]["actual_values"]) == 3

    # Replay the shrunk directory (source.c + driver.c) as a batch artifact.
    replay_directory = _run_cli([
        str(fake_ttc), "--replay",
        str(run_dir / failure["artifacts"] / "shrunk-1"),
        "--test-emit-expr", str(real_emit),
        "--work-dir", str(root / "replay_directory"),
    ])
    assert replay_directory.returncode == 1, (
        replay_directory.stdout, replay_directory.stderr)
    dir_report = json.loads(_report_path(replay_directory).read_text())
    dir_entry = dir_report["replay"][0]
    assert dir_entry["category"] == "compile_failure", dir_entry
    dir_artifact = _report_path(replay_directory).parent / dir_entry["artifacts"]
    dir_metadata = json.loads((dir_artifact / "metadata.json").read_text())
    assert len(dir_metadata["functions"]) == 2
    assert dir_metadata["driver_source"] == "sibling"

    # Replay a standalone multi-function source without sibling driver.
    standalone = root / "standalone_multi.c"
    standalone.write_text(shrunk_text, encoding="utf-8")
    replay_standalone = _run_cli([
        str(fake_ttc), "--replay", str(standalone),
        "--test-emit-expr", str(real_emit),
        "--work-dir", str(root / "replay_standalone"),
    ])
    assert replay_standalone.returncode == 1, (
        replay_standalone.stdout, replay_standalone.stderr)
    standalone_report = json.loads(_report_path(replay_standalone).read_text())
    standalone_entry = standalone_report["replay"][0]
    assert standalone_entry["category"] == "compile_failure", standalone_entry
    standalone_artifact = (
        _report_path(replay_standalone).parent / standalone_entry["artifacts"])
    standalone_metadata = json.loads(
        (standalone_artifact / "metadata.json").read_text())
    assert len(standalone_metadata["functions"]) == 2
    assert standalone_metadata["driver_source"] == "generated"
    assert len(re.findall(
        r'printf\("%d\\n"',
        (standalone_artifact / "driver.c").read_text())) == 2
    assert len(
        standalone_metadata["result"]["backends"]["gcc"]["actual_values"]) == 2


def check_delta_debug_fallback(ttc: Path) -> None:
    import differential  # noqa: PLC0415
    from unittest import mock  # noqa: PLC0415

    root = WORK_ROOT / "delta_debug_fallback"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    real_emit = _find_test_emit_expr(ttc)
    fake_ttc = root / "fake_multi_ttc.py"
    _write_script(fake_ttc, _multi_function_failing_ttc(ttc, min_functions=2))
    config = differential._parse_args([
        str(fake_ttc), "--only", "expression", "--count", "2", "--seed", "42",
        "--batch-size", "2", "--test-emit-expr", str(real_emit),
        "--work-dir", str(root / "runs"),
    ])
    programs = []
    seen_sources: set[str] = set()
    while len(programs) < 2:
        candidate = expression_program_strategy(max_depth=1).example()
        source = render_program(candidate)
        if source not in seen_sources:
            seen_sources.add(source)
            programs.append(candidate)

    run_dir = root / "run"
    run_dir.mkdir()
    state = differential.RunState(
        feature="expression",
        config=config,
        run_dir=run_dir,
        coverage=differential.CoverageAccumulator("expression"),
    )
    with mock.patch.object(
        differential, "_delta_debug_batch", return_value=None
    ):
        try:
            differential._run_one_hypothesis_batch(programs, config, state)
        except differential.DifferentialFailure as exc:
            failure = exc
        else:
            raise AssertionError("batch-only failure was not raised")
    assert failure.category == "compile_failure", failure
    assert len(failure.programs) == 2
    assert failure.details["delta_debug"]["fallback"] is True
    assert state.first_failure_programs == tuple(programs)
    entries = differential._save_hypothesis_failure(
        state, failure, config, ["differential_selftest"])
    assert entries, "fallback failure entry missing"
    entry = entries[0]
    assert entry["category"] == "compile_failure", entry
    assert entry["original_category"] == "compile_failure", entry
    assert entry["failure_scope"] == "batch", entry
    assert entry["original_function_count"] == 2, entry
    assert entry["shrunk_function_count"] == 2, entry
    assert entry["shrink_fallback"] is True, entry
    assert entry["original_confirmed"] is True, entry
    assert entry["shrunk_confirmed"] is True, entry
    original_text = (run_dir / entry["original_source"]).read_text()
    shrunk_text = (run_dir / entry["shrunk_source"]).read_text()
    assert len(_source_function_names(original_text)) == 2
    assert len(_source_function_names(shrunk_text)) == 2

    # A shrunk input that no longer reproduces must also fall back to the
    # original failing batch and keep the original category.
    run_dir2 = root / "run_shrunk_verification"
    run_dir2.mkdir()
    state2 = differential.RunState(
        feature="expression",
        config=config,
        run_dir=run_dir2,
        coverage=differential.CoverageAccumulator("expression"),
    )
    state2.first_failure_programs = tuple(programs)
    state2.first_failure_category = "compile_failure"
    state2.first_failure_message = "simulated ttc multi-function failure"
    state2.first_failure_details = {}
    bad_shrunk = differential.CompileFailure(
        "simulated ttc multi-function failure",
        programs=(programs[0],),
        details={},
    )
    entries2 = differential._save_hypothesis_failure(
        state2, bad_shrunk, config, ["differential_selftest"])
    assert entries2, "verification fallback failure entry missing"
    entry2 = entries2[0]
    assert entry2["category"] == "compile_failure", entry2
    assert entry2["original_category"] == "compile_failure", entry2
    assert entry2["original_function_count"] == 2, entry2
    assert entry2["shrunk_function_count"] == 2, entry2
    assert entry2["shrink_fallback"] is True, entry2
    assert entry2["original_confirmed"] is True, entry2
    assert entry2["shrunk_confirmed"] is True, entry2
    shrunk2_text = (run_dir2 / entry2["shrunk_source"]).read_text()
    assert len(_source_function_names(shrunk2_text)) == 2


def check_delta_debug_minimal_combination(ttc: Path) -> None:
    import differential  # noqa: PLC0415
    from unittest import mock  # noqa: PLC0415

    root = WORK_ROOT / "delta_debug_minimal_combination"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    config = differential._parse_args([
        str(ttc), "--only", "expression", "--count", "4", "--seed", "42",
        "--batch-size", "4", "--test-emit-expr",
        str(_find_test_emit_expr(ttc)), "--work-dir", str(root / "runs"),
    ])
    programs = []
    seen_sources: set[str] = set()
    while len(programs) < 4:
        candidate = expression_program_strategy(max_depth=1).example()
        source = render_program(candidate)
        if source not in seen_sources:
            seen_sources.add(source)
            programs.append(candidate)
    required = {
        render_program(programs[1]),
        render_program(programs[3]),
    }

    def fake_test_batch(
        batch: list,
        _config: object,
        _state: object,
    ) -> "differential.CaseResult":
        batch_sources = {render_program(program) for program in batch}
        if required <= batch_sources:
            return differential.CaseResult(
                expected_values=None,
                category="compile_failure",
                message="simulated multi-function-only failure",
            )
        return differential.CaseResult(expected_values=None)

    state = differential.RunState(
        feature="expression",
        config=config,
        run_dir=root,
        coverage=differential.CoverageAccumulator("expression"),
    )
    with mock.patch.object(
        differential, "_test_batch", side_effect=fake_test_batch
    ):
        minimized = differential._delta_debug_batch(
            programs, config, state, "compile_failure")
    assert minimized is not None
    found, result, debug_info = minimized
    assert result.category == "compile_failure"
    assert {render_program(program) for program in found} == required
    assert len(found) == 2
    assert debug_info["original_functions"] == 4
    assert debug_info["shrunk_functions"] == 2
    assert debug_info["reduced"] is True
    assert debug_info["fallback"] is False
    assert debug_info["calls"] > 0


def check_fixed_seed_reproducibility(ttc: Path) -> None:
    root = WORK_ROOT / "reproducibility"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    for batch_size, count in ((1, 3), (4, 8)):
        digests = []
        for attempt in range(2):
            proc = _run_cli([
                str(ttc), "--only", "expression", "--count", str(count),
                "--seed", "42", "--batch-size", str(batch_size),
                "--work-dir", str(root / f"b{batch_size}-run-{attempt}"),
            ])
            assert proc.returncode == 0, (proc.stdout, proc.stderr)
            report = json.loads(_report_path(proc).read_text())
            assert report["status"] == "passed"
            digests.append(report["features"][0]["case_digests"])
        assert digests[0] == digests[1], (
            f"fixed --seed did not reproduce case digests for batch={batch_size}")


def check_coverage_report(ttc: Path) -> None:
    root = WORK_ROOT / "coverage"
    shutil.rmtree(root, ignore_errors=True)
    root.mkdir(parents=True)
    proc = _run_cli([
        str(ttc), "--only", "dependency", "--count", "8", "--seed", "1",
        "--batch-size", "2", "--work-dir", str(root / "dependency"),
    ])
    assert proc.returncode == 0, (proc.stdout, proc.stderr)
    report = json.loads(_report_path(proc).read_text())
    coverage = report["features"][0]["coverage"]
    source = coverage["source_coverage"]
    assert source["executed_cases"] == 8
    assert source["unique_sources"] >= 1
    assert 0.0 <= source["duplicate_rate"] <= 1.0
    assert "operators" in coverage["syntax_features"]
    assert coverage["syntax_features"]["chain_assignments"] > 0
    assert coverage["syntax_features"]["self_updates"] > 0
    assert coverage["syntax_features"]["expression_depth_histogram"]
    semantic = coverage["semantic_dependency"]
    assert semantic["changed_when_assignments_removed"] == semantic["cases_with_assignments"]
    assert semantic["semantic_dependency_ratio"] == 1.0
    assert "ttc" in coverage["timings"]
    for backend in coverage["timings"]:
        for stage in ("compile", "link", "run"):
            assert stage in coverage["timings"][backend], (backend, stage)

    proc = _run_cli([
        str(ttc), "--only", "params", "--count", "8", "--seed", "1",
        "--batch-size", "2", "--work-dir", str(root / "params"),
    ])
    assert proc.returncode == 0, (proc.stdout, proc.stderr)
    report = json.loads(_report_path(proc).read_text())
    coverage = report["features"][0]["coverage"]
    semantic = coverage["semantic_dependency"]
    assert semantic["parameterized_cases"] == 8
    assert semantic["param_sensitivity_ratio"] == 1.0
    assert semantic["returns_referencing_parameters"] == 8
    arities = coverage["syntax_features"]["parameter_arity_histogram"]
    assert arities and all(1 <= int(key) <= 6 for key in arities)


def main() -> int:
    checks: list[tuple[str, object]] = [
        ("signed C division/remainder property", property_signed_division),
        ("unsigned 32-bit wrap property", property_unsigned_wrap),
        ("unsigned 64-bit wrap property", property_unsigned_64_wrap),
        ("explicit C semantics/literal suffixes", check_explicit_semantics),
        ("failure category classification", check_failure_categories),
        ("assignment generator safety", property_assignment_generator),
        ("expression generator safety", property_expression_generator),
        ("dependency generator data-dependence property", property_dependency_generator),
        ("scope generator shadowing property", property_scope_generator),
        ("params generator arity/argument property", property_params_generator),
    ]
    failures = 0
    for name, check in checks:
        try:
            check()
        except Exception as exc:  # noqa: BLE001
            failures += 1
            print(f"[FAIL] {name}: {type(exc).__name__}: {exc}")
        else:
            print(f"[ok]   {name}")

    try:
        ttc = _find_ttc()
    except Exception as exc:  # noqa: BLE001
        print(f"[FAIL] locate TTC: {exc}")
        return 1
    print(f"using ttc: {ttc}")

    for name, check in [
        ("simulated wrong-result fault: detect/shrink/artifacts/replay/promote",
         check_simulated_wrong_result),
        ("simulated batch wrong-result fault: split/isolate/shrink",
         check_simulated_batch_failure),
        ("simulated compile failure: detect/shrink",
         check_simulated_compile_failure),
        ("simulated multi-function-only ttc failure: preserve batch/delta-debug/replay",
         check_simulated_multi_function_failure),
        ("delta-debug/shrink fallback keeps original batch and category",
         check_delta_debug_fallback),
        ("delta-debug finds minimal failing function combination",
         check_delta_debug_minimal_combination),
        ("fixed seed reproducibility (single and batch)",
         check_fixed_seed_reproducibility),
        ("coverage/timing report fields", check_coverage_report),
    ]:
        try:
            check(ttc)
        except Exception as exc:  # noqa: BLE001
            failures += 1
            print(f"[FAIL] {name}: {type(exc).__name__}: {exc}")
        else:
            print(f"[ok]   {name}")

    if failures:
        print(f"differential self-check: {failures} failure(s)")
        return 1
    print("differential self-check: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
