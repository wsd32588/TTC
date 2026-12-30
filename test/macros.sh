#!/usr/bin/env bash
set -euo pipefail

ttc=$1
cc=$2
work=$3
mkdir -p "$work"

python3 - "$ttc" "$cc" "$work" <<'PY'
import pathlib
import re
import shutil
import subprocess as sp
import sys

ttc, cc, work_dir = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3])
clang = shutil.which("clang")

cases = {
    "nested": "#define A B\n#define B 1\nA",
    "empty": "#define ID(x) x\n3 ID() 4",
    "blank": "#define EMPTY\n3 EMPTY 4",
    "noarg": "#define F() 7\nF()",
    "bare": "#define F() 7\nF + 1",
    "empty_body": "#define DROP(x)\nDROP(7) 8",
    "self": "#define A A\nA",
    "cycle": "#define A B\n#define B A\nA B",
    "self_fn": "#define F(x) F(x)\nF(1)",
    "cycle_fn": "#define F(x) G(x)\n#define G(x) F(x)\nF(1)",
    "prescan": "#define ID(x) x\nID(ID(7))",
    "id_id": "#define ID(x) x\nID(ID)(7)",
    "inside": "#define F(x) x\n#define M F(8)\nM + 1",
    "across": "#define F(x) x\n#define M F\nM(8) + 1",
    "cross_split": "#define F(a,b) a+b\n#define M F(1\nM, 2)",
    "bounded": "#define F(x) x\n#define ID(x) x\nID(F)(7)",
    "forward": "#define PAIR 2,3\n#define ADD(a,b) a+b\n#define WRAP(x) ADD(x)\nWRAP(PAIR)",
    "line": "#define L __LINE__\nL\n__LINE__",
    "line_fn": "#define L(x) __LINE__\nL(1)",
    "hides": "#define A F\n#define F(x) A\nA(0)",
    "unused": "#define F(x,y) 0\n#define DROP(x)\nDROP(F(1)) 8",
    "hash_in_macro": "#define H #define X 1\nH\nX",
}

def tokenize(text: str) -> str:
    return " ".join(re.findall(r"[a-zA-Z_][a-zA-Z_0-9]*|[0-9]+|[^\s]", text))

def run_pp(cmd, path: pathlib.Path) -> str:
    p = sp.run(cmd + [str(path)], text=True, capture_output=True, timeout=3)
    if p.returncode != 0:
        raise RuntimeError(f"command {cmd} failed rc={p.returncode}: {p.stderr}")
    return tokenize(p.stdout)

failures = 0
for name, source in cases.items():
    path = work_dir / f"{name}.c"
    path.write_text(source + "\n", encoding="utf-8")
    gcc_out = run_pp([cc, "-E", "-P"], path)
    ttc_out = run_pp([str(ttc), "-E"], path)
    if gcc_out != ttc_out:
        print(f"MISMATCH {name}: gcc={gcc_out!r} ttc={ttc_out!r}", file=sys.stderr)
        failures += 1
    if clang:
        clang_out = run_pp([clang, "-E", "-P"], path)
        if clang_out != ttc_out:
            print(f"MISMATCH(clang) {name}: clang={clang_out!r} ttc={ttc_out!r}", file=sys.stderr)
            failures += 1

# 关键端到端回归：避免嵌套宏未展开导致静默读取同名局部变量 B=9。
silent_src = work_dir / "nested_exec.c"
silent_src.write_text(
    "int main(void) {\n"
    "    int B = 9;\n"
    "#define A B\n"
    "#define B 1\n"
    "    return A;\n"
    "}\n",
    encoding="utf-8",
)
s_out = sp.run([str(ttc), "-S", str(silent_src)], text=True, capture_output=True, timeout=3)
if s_out.returncode != 0:
    print(f"ttc -S failed on nested_exec.c: {s_out.stderr}", file=sys.stderr)
    failures += 1
else:
    asm_path = work_dir / "nested_exec.s"
    bin_path = work_dir / "nested_exec"
    asm_path.write_text(s_out.stdout, encoding="utf-8")
    sp.run([cc, str(asm_path), "-o", str(bin_path)], check=True, timeout=5)
    rc = sp.run([str(bin_path)], timeout=3).returncode
    if rc != 1:
        print(f"nested_exec returned {rc}, expected 1", file=sys.stderr)
        failures += 1

# 失败路径：CLI 必须报错退出且不输出预处理内容。
bad_cases = {
    "bad_param_num": "#define F(1) 2\nF(1)\n",
    "bad_param_dup": "#define F(a, a) a\nF(1, 2)\n",
    "bad_arity_zero": "#define F() 7\nF(1)\n",
    "bad_unterminated": "#define F(x) x\nF(1\n",
}
for name, source in bad_cases.items():
    path = work_dir / f"{name}.c"
    path.write_text(source, encoding="utf-8")
    p = sp.run([str(ttc), "-E", str(path)], text=True, capture_output=True, timeout=3)
    if p.returncode == 0 or p.stdout.strip() != "":
        print(f"Expected failure for {name}, got rc={p.returncode} stdout={p.stdout!r}", file=sys.stderr)
        failures += 1

if failures:
    sys.exit(1)
PY
