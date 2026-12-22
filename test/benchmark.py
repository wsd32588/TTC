"""在 WSL 里手动运行基准：python3 test/benchmark.py build/release/ttc

建议使用 Release 构建的 ttc；Debug 构建的编译耗时不能直接和 gcc 比较。
每个用例在自己的 build/benchmark.*/<用例名>/ 目录中生成 cases.c 和 driver.c，
分别编译、链接、校验和计时；单个用例失败不会中断其余用例，结果按用例汇总。
--only NAME... 只跑指定用例，--list 查看用例列表。
加 --no-fold-check 时，额外用同目录的 test_emit_expr 检查未折叠的算术指令。

数据来自 CompilerTestBenchmark 的 src/validation.cpp 和
results/20261221-112435-32684/results.json（quick，8 个 probe，revision 1）。
把循环展开成 int f(void)，测量单个 C 文件到汇编的时间。浮点输入改用十进制定点数。
除了原来的矩阵、probe 和向量用例外，vector_7x11 与 matrix_3x3x7 来自
validation.cpp 的 run_self_tests()：奇数长度的向量、奇数尺寸的矩阵累积。
另有独立用例 test/benchmark_wrap.c，使用种子、每组元素数和桶数检查 32 位回绕。
在 x86-64 Linux 上开启和关闭常量折叠时均应返回 3。
"""

from __future__ import annotations

import argparse
import json
import re
import statistics
import subprocess
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Optional

SEED = 305419896
VECTOR_SIZE = 257
VECTOR_STEPS = 40
PROBES_CHECKSUM = 1815107193
COMPILE_TIMEOUT = 120
LINK_TIMEOUT = 60
RUN_TIMEOUT = 10
MAX_REPORTED_ERRORS = 20


@dataclass(frozen=True)
class Sample:
    label: str
    expression: str


@dataclass(frozen=True)
class Case:
    name: str
    description: str
    samples: tuple
    expected: tuple
    split: bool = False
    scale: int = 1
    checksum: Optional[int] = None


def matrix_2x2_samples():
    a, b = (1, 2, 3, 4), (5, 6, 7, 8)
    samples = []
    for i in range(2):
        for j in range(2):
            expression = f"{a[2*i]} * {b[j]} + {a[2*i+1]} * {b[j+2]}"
            samples.append(Sample(f"c[{i}][{j}]", expression))
    return samples


def probe_samples():
    # probe_driver 和 compile_probe 各加一次编号。按原来的降序分到 7 个桶。
    samples, expected = [], []
    for index in range(1, 9):
        start = SEED + 2 * index
        row = [0] * 7
        for value in range(start, start + 64):
            row[value % 7] += value
        expected.extend(row)
        for key in range(7):
            terms = [
                f"{value}u * !({value}u % 7u - {key}u)"
                for value in reversed(range(start, start + 64))
            ]
            samples.append(Sample(f"probe {index} bucket {key}", " + ".join(terms)))
    return samples, expected


def vector_samples(size, steps):
    # 第 0 项每轮增加 0.00001，a、b 分别放大 10^5 和 10^3 倍。
    samples = []
    for step in range(steps):
        terms = [
            f"({100*i if i else step}ULL * 2 * ({size} - {i}) + 12300000)"
            for i in range(size)
        ]
        samples.append(Sample(f"step {step}", " + ".join(terms)))
    # 用求和公式独立核对展开后的点积，sum(i * (size-i)) = size * (size²-1) / 6。
    base = 200 * size * (size * size - 1) // 6 + size * 12300000
    expected = [base + 2 * size * step for step in range(steps)]
    return samples, expected


def matrix_samples(size, iterations):
    # A、B 分别放大 1000 和 100 倍；A[0] 每轮增加 0.001，即放大后增加 1。
    samples, expected = [], []
    regular = iterations * size * 1010 * 202
    first_row_extra = 202 * sum(range(iterations))
    for i in range(size):
        for j in range(size):
            terms = [
                f"{1010 + (step if i == k == 0 else 0)} * 202"
                for step in range(iterations)
                for k in range(size)
            ]
            samples.append(Sample(f"c[{i}][{j}]", " + ".join(terms)))
            expected.append(regular + (first_row_extra if i == 0 else 0))
    return samples, expected


def probe_checksum(buckets):
    # TTC 暂不支持异或和 byteswap，由测试端完成最后的合并。
    result = SEED ^ 1
    for pos in range(0, len(buckets), 7):
        word = 1
        for key, value in enumerate(buckets[pos:pos+7]):
            word ^= key + value
        result ^= int.from_bytes(word.to_bytes(4, "little"), "big")
    return result


def make_cases():
    cases = []
    cases.append(Case(
        "matrix2", "2x2 nonuniform matrix (validation.cpp self-test)",
        tuple(matrix_2x2_samples()), (19, 22, 43, 50)))
    samples, expected = probe_samples()
    cases.append(Case(
        "probes", "8 compile probes x 7 buckets (quick)",
        tuple(samples), tuple(expected), split=True, checksum=PROBES_CHECKSUM))
    samples, expected = vector_samples(VECTOR_SIZE, VECTOR_STEPS)
    cases.append(Case(
        "vector", "257-element vector x 40 steps (quick)",
        tuple(samples), tuple(expected), split=True, scale=10**8))
    samples, expected = matrix_samples(31, 3)
    cases.append(Case(
        "matrix31", "31x31 matrix x 3 iterations (quick)",
        tuple(samples), tuple(expected), scale=10**5))
    samples, expected = vector_samples(7, 11)
    cases.append(Case(
        "vector_7x11", "7-element vector x 11 repeated updates (validation.cpp self-test)",
        tuple(samples), tuple(expected), scale=10**8))
    samples, expected = matrix_samples(3, 7)
    cases.append(Case(
        "matrix_3x3x7", "3x3 matrix x 7 accumulated iterations (validation.cpp self-test)",
        tuple(samples), tuple(expected), scale=10**5))
    for case in cases:
        assert len(case.samples) == len(case.expected), case.name
    return cases


def make_sources(folder, samples, split):
    functions, declarations, calls = [], [], []
    line_labels = {}
    for sample in samples:
        # 大结果拆成商和余数，两部分都能放进 TTC 当前支持的有符号 int 返回值。
        parts = [f"({sample.expression}) / 65536u", f"({sample.expression}) % 65536u"] \
            if split else [sample.expression]
        for part in parts:
            name = f"sample_{len(functions)}"
            functions.append(f"int {name}(void) {{ return {part}; }}\n")
            declarations.append(f"int {name}(void);\n")
            calls.append(f'    printf("%d\\n", {name}());\n')
            line_labels[len(functions)] = sample.label
    source = folder / "cases.c"
    source.write_text("".join(functions))
    (folder / "driver.c").write_text(
        '#include <stdio.h>\n' + "".join(declarations)
        + "int main(void) {\n" + "".join(calls) + "    return 0;\n}\n")
    return source, len(functions), line_labels


def failure_text(process):
    def text(value):
        if value is None:
            return ""
        return value.decode(errors="replace") if isinstance(value, bytes) else value

    detail = (text(process.stderr) or text(process.stdout)).strip()
    if len(detail) > 2000:
        detail = detail[:2000] + "..."
    return f"exit {process.returncode}" + (f": {detail}" if detail else "")


def annotate_error(error, line_labels):
    match = re.search(r"cases\.c:(\d+):", error)
    if match:
        label = line_labels.get(int(match.group(1)))
        if label:
            return f"{error} (sample {label})"
    return error


def cap_errors(errors):
    if len(errors) <= MAX_REPORTED_ERRORS:
        return errors
    return errors[:MAX_REPORTED_ERRORS] + [
        f"... and {len(errors) - MAX_REPORTED_ERRORS} more"
    ]


def time_compiles(folder, commands, repeats):
    elapsed = {key: [] for key in commands}
    errors = {}
    active = set(commands)
    # 一轮预热，之后交替编译顺序。计时包含启动进程，不含汇编、链接和校验。
    for i in range(repeats + 1):
        order = list(commands) if i % 2 else list(reversed(list(commands)))
        for key in order:
            if key not in active:
                continue
            output = folder / f"{key}.s"
            try:
                with output.open("wb") as stream:
                    start = time.perf_counter_ns()
                    process = subprocess.run(
                        commands[key], stdout=stream, stderr=subprocess.PIPE,
                        timeout=COMPILE_TIMEOUT)
                    milliseconds = (time.perf_counter_ns() - start) / 1e6
            except subprocess.TimeoutExpired:
                output.unlink(missing_ok=True)
                errors[key] = f"timed out after {COMPILE_TIMEOUT} s"
                active.discard(key)
                continue
            if process.returncode != 0:
                output.unlink(missing_ok=True)
                errors[key] = failure_text(process)
                active.discard(key)
                continue
            if i:
                elapsed[key].append(milliseconds)
    return elapsed, errors


def build_unfolded(folder, source, test_emit_expr, line_labels):
    if not test_emit_expr.is_file():
        return None, f"missing {test_emit_expr}"
    output = folder / "unfolded.s"
    with output.open("wb") as stream:
        for line_number, function in enumerate(source.read_text().splitlines(), 1):
            try:
                process = subprocess.run(
                    [str(test_emit_expr), function], stdout=stream,
                    stderr=subprocess.PIPE, timeout=10)
            except subprocess.TimeoutExpired:
                output.unlink(missing_ok=True)
                return None, f"timed out on line {line_number}"
            if process.returncode != 0:
                output.unlink(missing_ok=True)
                return None, (
                    f"line {line_number} (sample {line_labels.get(line_number, '?')}): "
                    f"{failure_text(process)}")
    return output, None


def check_values(case, raw):
    lines = raw.splitlines()
    values = []
    for index, line in enumerate(lines, 1):
        try:
            values.append(int(line.strip()))
        except ValueError:
            return None, [f"output line {index} is not an integer: {line!r}"]
    expected_count = len(case.expected) * (2 if case.split else 1)
    if len(values) != expected_count:
        return None, [f"got {len(values)} values, expected {expected_count}"]
    if case.split:
        combined = []
        for index, (high, low) in enumerate(zip(values[::2], values[1::2])):
            if not 0 <= low < 65536:
                return None, [
                    f"{case.samples[index].label}: remainder {low} is outside [0, 65536)"]
            combined.append(high * 65536 + low)
    else:
        combined = values
    problems = []
    for sample, actual, wanted in zip(case.samples, combined, case.expected):
        if actual != wanted:
            problems.append(f"{sample.label}: got {actual}, expected {wanted}")
    return combined, problems


def check_assembly(folder, compiler, gcc, case):
    assembly = folder / f"{compiler}.s"
    executable = folder / f"{compiler}.exe"
    try:
        link = subprocess.run(
            [str(gcc), str(folder / "driver.c"), str(assembly), "-o", str(executable)],
            capture_output=True, timeout=LINK_TIMEOUT)
    except subprocess.TimeoutExpired:
        return None, [f"link timed out after {LINK_TIMEOUT} s"]
    if link.returncode != 0:
        return None, [f"link failed: {failure_text(link)}"]
    try:
        process = subprocess.run([str(executable)], capture_output=True, timeout=RUN_TIMEOUT)
    except subprocess.TimeoutExpired:
        return None, [f"program timed out after {RUN_TIMEOUT} s"]
    if process.returncode != 0:
        return None, [f"program failed: {failure_text(process)}"]
    return check_values(case, process.stdout.decode(errors="replace"))


def run_case(case, ttc, gcc, work, repeats, no_fold_check):
    folder = work / case.name
    folder.mkdir(parents=True)
    source, function_count, line_labels = make_sources(folder, case.samples, case.split)
    commands = {
        "ttc": [str(ttc), "-S", str(source)],
        "gcc": [str(gcc), "-std=c11", "-O0", "-masm=intel", "-S", str(source), "-o", "-"],
    }
    elapsed, compile_errors = time_compiles(folder, commands, repeats)
    compile_errors = {
        key: annotate_error(error, line_labels) for key, error in compile_errors.items()
    }
    failures = [f"{key} compile: {error}" for key, error in compile_errors.items()]
    checks = []
    first_values = None

    for key in ("ttc", "gcc"):
        if key in compile_errors:
            continue
        values, problems = check_assembly(folder, key, gcc, case)
        if problems:
            failures.extend(f"{key}: {problem}" for problem in cap_errors(problems))
        else:
            checks.append(key)
            if first_values is None:
                first_values = values

    if no_fold_check:
        assembly, error = build_unfolded(
            folder, source, ttc.with_name("test_emit_expr"), line_labels)
        if error:
            failures.append(f"unfolded: {error}")
        else:
            values, problems = check_assembly(folder, "unfolded", gcc, case)
            if problems:
                failures.extend(f"unfolded: {problem}" for problem in cap_errors(problems))
            else:
                checks.append("unfolded")
                if first_values is None:
                    first_values = values

    actual_checksum = None
    if case.checksum is not None and first_values is not None:
        actual_checksum = probe_checksum(first_values)
        if checks and actual_checksum != case.checksum:
            failures.append(
                f"checksum: got {actual_checksum}, expected {case.checksum}")

    result = {
        "name": case.name,
        "description": case.description,
        "status": "pass" if not failures else "fail",
        "bytes": source.stat().st_size,
        "functions": function_count,
        "samples": len(case.samples),
        "values": len(case.expected),
        "split": case.split,
        "checked": checks,
        "errors": cap_errors(failures),
        "median_ms": {
            key: round(statistics.median(values), 3)
            for key, values in elapsed.items() if values
        },
        "samples_ms": elapsed,
    }
    if actual_checksum is not None:
        result["checksum"] = actual_checksum
    if case.scale != 1 and first_values is not None:
        result["scaled_total"] = sum(first_values) / case.scale
    (folder / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    return result


def print_result(result):
    timing = result.get("median_ms", {})
    timing_text = ", ".join(f"{key} {value:.3f} ms" for key, value in timing.items()) \
        or "no timing"
    print(
        f"[{result['status'].upper()}] {result['name']}: "
        f"{result.get('samples', 0)} samples, {result.get('functions', 0)} functions, "
        f"{result.get('bytes', 0)} B; {timing_text}",
        flush=True)
    for error in result.get("errors", []):
        print(f"    {error}", flush=True)


def run(ttc, gcc, cases, work, repeats, no_fold_check):
    report = {}
    failed = []
    for case in cases:
        try:
            result = run_case(case, ttc, gcc, work, repeats, no_fold_check)
        except Exception as error:  # 单个用例的意外错误不能中断其余用例
            result = {
                "name": case.name,
                "description": case.description,
                "status": "fail",
                "errors": [f"internal error: {error}"],
            }
        report[case.name] = result
        print_result(result)
        if result["status"] != "pass":
            failed.append(case.name)
    (work / "results.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"\n{len(cases) - len(failed)} passed, {len(failed)} failed", flush=True)
    if failed:
        print("failed: " + ", ".join(failed), flush=True)
        return 1
    return 0


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("ttc", nargs="?", type=Path, help="path to the ttc executable")
    parser.add_argument("--gcc", default="gcc", help="gcc used to compile reference and link")
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--no-fold-check", action="store_true")
    parser.add_argument("--only", nargs="+", metavar="NAME", help="run only the named cases")
    parser.add_argument("--list", action="store_true", help="list cases and exit")
    args = parser.parse_args()

    cases = make_cases()
    if args.list:
        for case in cases:
            print(f"{case.name}\t{len(case.samples)}\t{case.description}")
        return 0
    if args.ttc is None:
        parser.error("the ttc executable path is required unless --list is used")
    if args.repeats < 1:
        parser.error("--repeats must be positive")
    if args.only:
        known = {case.name for case in cases}
        unknown = sorted(set(args.only) - known)
        if unknown:
            parser.error("unknown test case(s): " + ", ".join(unknown))
        wanted = set(args.only)
        cases = [case for case in cases if case.name in wanted]
    ttc = args.ttc.resolve()
    if not ttc.is_file():
        parser.error(f"ttc executable not found: {args.ttc}")
    build = Path(__file__).resolve().parents[1] / "build"
    build.mkdir(exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="benchmark.", dir=build))
    print(output, flush=True)
    return run(ttc, args.gcc, cases, output, args.repeats, args.no_fold_check)


if __name__ == "__main__":
    raise SystemExit(main())
