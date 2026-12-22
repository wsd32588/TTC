"""WSL 中手动运行 python3 test/benchmark.py build/release/ttc，生成物留在 build/。
加 --no-fold-check 时，额外用同目录的 test_emit_expr 检查未折叠的算术指令。

数据来自 CompilerTestBenchmark 的 src/validation.cpp 和
results/20261221-112435-32684/results.json（quick，8 个 probe，revision 1）。
将循环展开成 int f(void)，测量单个 C 文件到汇编的时间。浮点输入改用十进制定点数。
另有独立用例 test/benchmark_wrap.c，使用种子、每组元素数和桶数检查 32 位回绕。
在 x86-64 Linux 上开启和关闭常量折叠时均应返回 3。
"""

import argparse
import json
import statistics
import subprocess
import tempfile
import time
from pathlib import Path

SEED = 305419896
VECTOR_SIZE = 257
VECTOR_STEPS = 40


def matrix_2x2():
    a, b = (1, 2, 3, 4), (5, 6, 7, 8)
    for i in range(2):
        for j in range(2):
            yield f"{a[2*i]} * {b[j]} + {a[2*i+1]} * {b[j+2]}"


def probes():
    # probe_driver 和 compile_probe 各加一次编号。按原来的降序分到 7 个桶。
    for index in range(1, 9):
        start = SEED + 2 * index
        for key in range(7):
            terms = []
            for value in reversed(range(start, start + 64)):
                terms.append(f"{value}u * !({value}u % 7u - {key}u)")
            yield " + ".join(terms)


def vector():
    # 第 0 项每轮增加 0.00001，a、b 分别放大 10^5 和 10^3 倍。
    n = VECTOR_SIZE
    for step in range(VECTOR_STEPS):
        yield " + ".join(f"({100*i if i else step}ULL * 2 * ({n} - {i}) + 12300000)"
                         for i in range(n))


def matrix():
    # 31x31 矩阵累加 3 轮，A[0] 每轮增加 0.001，A、B 分别放大 1000 和 100 倍。
    for i in range(31):
        for _ in range(31):
            yield " + ".join(f"{1010 + (step if i == k == 0 else 0)} * 202"
                             for step in range(3) for k in range(31))


def expected_buckets():
    buckets = []
    for index in range(1, 9):
        row = [0] * 7
        for i in range(64):
            value = SEED + index * 2 + i
            row[value % 7] += value
        buckets.extend(row)
    return buckets


def probe_checksum(buckets):
    # TTC 暂不支持异或和 byteswap，由测试端完成最后的合并。
    result = SEED ^ 1
    for pos in range(0, len(buckets), 7):
        word = 1
        for key, value in enumerate(buckets[pos:pos+7]):
            word ^= key + value
        result ^= int.from_bytes(word.to_bytes(4, "little"), "big")
    return result


def workloads():
    yield "matrix2", matrix_2x2(), [19, 22, 43, 50], False
    yield "probes", probes(), expected_buckets(), True
    n = VECTOR_SIZE
    # 用求和公式独立核对展开后的点积，sum(i * (n-i)) = n * (n²-1) / 6。
    base = 200 * n * (n*n - 1) // 6 + n * 12300000
    yield "vector", vector(), [base + 2*n*t for t in range(VECTOR_STEPS)], True
    regular = 31 * 3 * 1010 * 202
    yield "matrix31", matrix(), [regular + 3*202] * 31 + [regular] * (31*30), False


def make_sources(folder, expressions, split):
    functions, declarations, calls = [], [], []
    for expr in expressions:
        # 大结果拆成商和余数，两部分都能放进 TTC 当前支持的有符号 int 返回值。
        parts = [f"({expr}) / 65536u", f"({expr}) % 65536u"] if split else [expr]
        for part in parts:
            name = f"sample_{len(functions)}"
            functions.append(f"int {name}(void) {{ return {part}; }}\n")
            declarations.append(f"int {name}(void);\n")
            calls.append(f'    printf("%d\\n", {name}());\n')
    source = folder / "cases.c"
    source.write_text("".join(functions))
    (folder / "driver.c").write_text('#include <stdio.h>\n' + "".join(declarations)
                                    + "int main(void) {\n" + "".join(calls) + "    return 0;\n}\n")
    return source, len(functions)


def verify(folder, compiler, expected, split):
    exe = folder / compiler
    subprocess.run(["gcc", folder / "driver.c", folder / (compiler + ".s"), "-o", exe],
                   check=True, timeout=60)
    raw = subprocess.check_output([exe], text=True, timeout=10)
    values = list(map(int, raw.splitlines()))
    if len(values) != len(expected) * (2 if split else 1):
        raise ValueError(f"{compiler}: wrong output length")
    if split:
        if any(lo < 0 or lo >= 65536 for lo in values[1::2]):
            raise ValueError(f"{compiler}: invalid remainder")
        values = [hi * 65536 + lo for hi, lo in zip(values[::2], values[1::2])]
    for i, (actual, wanted) in enumerate(zip(values, expected)):
        if actual != wanted:
            raise ValueError(f"{folder.name}/{compiler} sample {i}: {actual} != {wanted}")
    return values


def run(ttc, work, repeats, no_fold_check):
    report = {}
    for name, expressions, expected, split in workloads():
        folder = work / name
        folder.mkdir()
        source, count = make_sources(folder, expressions, split)
        commands = {"ttc": [ttc, "-S", source],
                    "gcc": ["gcc", "-std=c11", "-O0", "-masm=intel", "-S", source, "-o", "-"]}
        elapsed = {key: [] for key in commands}
        # 一轮预热，之后交替编译顺序。计时包含启动进程，不含汇编、链接和校验。
        for i in range(repeats + 1):
            for key in (commands if i % 2 else reversed(commands)):
                with (folder / (key + ".s")).open("wb") as out:
                    start = time.perf_counter_ns()
                    subprocess.run(commands[key], stdout=out, check=True)
                    ms = (time.perf_counter_ns() - start) / 1e6
                if i:
                    elapsed[key].append(ms)
        checks = list(commands)
        if no_fold_check:
            # test_emit_expr 每次只接受一个函数，拼成同一份汇编交给相同的调用程序。
            with (folder / "unfolded.s").open("wb") as out:
                for function in source.read_text().splitlines():
                    subprocess.run([ttc.with_name("test_emit_expr"), function], stdout=out,
                                   check=True, timeout=10)
            checks.append("unfolded")
        for key in checks:
            values = verify(folder, key, expected, split)
            if name == "probes" and probe_checksum(values) != 1815107193:
                raise ValueError(f"{key}: probe checksum mismatch")
        median = {k: round(statistics.median(v), 3) for k, v in elapsed.items()}
        result = dict(bytes=source.stat().st_size, functions=count, values=len(values), checked=checks,
                      median_ms=median, samples_ms=elapsed)
        if name == "probes":
            result["checksum"] = probe_checksum(values)
        if name in ("vector", "matrix31"):
            result["scaled_total"] = sum(values) / (10**8 if name == "vector" else 10**5)
        print(name, {k: v for k, v in result.items() if k != "samples_ms"}, flush=True)
        report[name] = result
    (work / "results.json").write_text(json.dumps(report, indent=2) + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ttc", type=Path)
    parser.add_argument("--repeats", type=int, default=7)
    parser.add_argument("--no-fold-check", action="store_true")
    args = parser.parse_args()
    if args.repeats < 1:
        parser.error("--repeats must be positive")
    build = Path(__file__).resolve().parents[1] / "build"
    build.mkdir(exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="benchmark.", dir=build))
    print(output, flush=True)
    run(args.ttc.resolve(), output, args.repeats, args.no_fold_check)
