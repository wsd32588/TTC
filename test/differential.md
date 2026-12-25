# TTC 第一阶段自动化差分测试

这套工具用 Python + Hypothesis 生成合法 C 程序，再把同一份源码分别送进四条路径比较完整返回值：

1. `ttc -S`：正式路径（开启常量折叠）
2. `test_emit_expr`：同一 IR/codegen 路径，关闭折叠
3. `gcc -O0`
4. `clang -O0`（存在时）

生成的程序定义一个 `int target(void)`；统一的 `driver.c` 调用它并用 `printf("%d\n", target())` 打印完整的 32 位返回值，因此不会只比较进程退出码的低 8 位。

## 文件与依赖

```text
test/
├── differential.py              # CLI、Hypothesis 驱动、差分运行、工件/报告、replay
├── differential_selftest.py     # 属性测试 + 模拟错误/缩减/复现自检
├── differential-requirements.txt
├── differential.md              # 本说明
├── diffgen/                     # 按语法功能拆分的生成器
│   ├── types.py                 # C 整数类型/提升/字面量后缀/C 语义
│   ├── expressions.py           # 表达式 AST、渲染、Hypothesis 策略
│   └── programs.py              # 局部声明、赋值、嵌套块、程序策略
└── differential_regressions/    # 少量确认过的永久回归用例（见其 README）
```

临时文件全部放在 `build/differential/`（或 `--work-dir` 指定目录）下；正常样例只记录源码哈希，不保留大量随机源码。

安装依赖（仓库根目录；虚拟环境放在 `build/` 下，不污染系统 Python）：

```bash
python3 -m venv build/differential-venv
build/differential-venv/bin/pip install -r test/differential-requirements.txt
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
```

`test_emit_expr` 是未折叠路径必需的；默认查找 `ttc` 同目录的 `test_emit_expr`，也可用 `--test-emit-expr` 显式指定。

如果系统 `python3` 没装 Hypothesis、但存在 `build/differential-venv`，脚本会自动切换到该虚拟环境的解释器；也可以始终显式使用上面的 `build/differential-venv/bin/python`。

## 运行

```bash
# 默认 all，每个被选功能各跑 100 个 Hypothesis 用例（即 100 表达式 + 100 赋值）
build/differential-venv/bin/python test/differential.py build/ttc --count 100

# 只跑表达式 / 只跑赋值
build/differential-venv/bin/python test/differential.py build/ttc --only expression --count 100 --seed 42
build/differential-venv/bin/python test/differential.py build/ttc --only assignment --count 100 --seed 42

# 复现失败工件或永久回归目录（文件或目录；目录只读顶层 .c）
build/differential-venv/bin/python test/differential.py build/ttc --replay <source.c>
build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions

# 把确认过的失败源码提升到永久回归目录（需要 --replay 单个失败文件）
build/differential-venv/bin/python test/differential.py build/ttc --replay <source.c> --promote bug_name
```

常用选项：`--seed N`、`--only {all,expression,assignment}`、`--max-depth N`、`--max-variables N`、`--max-statements N`、`--max-block-depth N`、`--work-dir DIR`、`--no-clang`、`--test-emit-expr PATH`、`--gcc PATH`、`--clang PATH`。

`--count` 是每个被选功能的 Hypothesis `max_examples`；`--only all` 会依次跑 `expression`、`assignment`，都使用同一个 `--seed`。固定种子由 Hypothesis 的 `@seed()` 保证复现；报告中的 `case_digests` 可用于逐例核对。

## 第一阶段生成能力

### 表达式（`expression`）

- 十进制整数字面量，以及 TTC 已支持的 `u`、`l`、`ll`、`ul`/`lu`、`ull`/`llu` 后缀（含大小写变体）；
- 一元 `+`、`-`、`~`；
- 二元 `+`、`-`、`*`、`/`、`%`；
- 任意括号组合：按运算优先级只加必要括号，并用额外的括号节点生成冗余括号；
- 表达式递归深度由 `--max-depth` 控制；
- 只生成返回结果在 `int` 范围内的表达式，避免返回值转换的实现定义行为。

### 变量/赋值/块（`assignment`）

- 只使用当前 Parser 支持的 `int` 局部变量；
- 声明总是带初始化，读取前变量必已初始化；
- 强制包含至少一次赋值；后续可包含声明、赋值和嵌套 `{}` 语句块；
- 变量引用、赋值和声明初始化中的表达式都经过同一套类型/安全求值；
- 嵌套块可修改外层变量；块内局部变量离开作用域后不再被引用；
- `--max-variables`、`--max-statements`、`--max-block-depth` 控制程序规模；表达式深度由 `--max-depth` 控制。

### 语义约束

`diffgen/types.py` 实现生成器自己的 C 整数模型：

- 字面量类型选择与 TTC 的 `decimal_literal_type()` 一致（`int`/`long`/`long long` 及无符号版本，64 位目标布局）；
- 整数提升与通常算术转换；
- 有符号溢出、除零、`INT_MIN / -1` 直接拒绝生成（不会悄悄算错）；
- 无符号 `+`、`-`、`*` 按 `2**bits` 回绕；
- 负数的 `/`、`%` 使用 C 的向零截断规则（不用 Python 的 `//`、`%` 直接模拟负数）；
- 表达式中没有副作用，赋值都是独立语句，避免未定义求值顺序。

## 差分判定与失败分类

运行后会区分这些类别（报告里用英文键）：

| 键 | 含义 |
| --- | --- |
| `compile_failure` | 任一编译器（`ttc`、`test_emit_expr`、GCC、Clang）非零退出 |
| `assemble_or_link_failure` | 编译出汇编后，GCC 汇编/链接 driver 失败 |
| `run_failure` | 生成程序自身非零退出 |
| `timeout` | 编译、链接或运行超时（复用 `benchmark.py` 的超时常量） |
| `result_mismatch` | TTC 正式/未折叠路径与期望值或参考编译器结果不一致 |
| `reference_disagreement` | GCC 与 Clang 的结果互相不一致 |
| `generator_error` | 生成器/期望值问题，或参考编译器结果与期望值不一致 |

判定顺序：先检查阶段失败（编译、链接、运行及其超时），再比较完整返回值；参考编译器结果与生成器期望不一致时归为 `generator_error`，TTC 路径与参考/期望不一致时归为 `result_mismatch`。失败时不会修改 TTC 源码。

## 失败工件与缩减

Hypothesis 使用 `@given` 和自定义异常类，失败时自动缩减；不同类别使用不同异常子类，Hypothesis 可分别给出每类错误的精简样例。确认失败后保存：

```text
build/differential/run-<时间>-<pid>/
├── report.json
├── cases/                         # 正常用例目录，成功即清理
└── failures/<feature>-<hash>/
    ├── metadata.json
    ├── original/
    │   ├── source.c
    │   ├── driver.c
    │   ├── ttc.s / ttc.compile.stdout / ttc.compile.stderr / ...
    │   ├── unfolded.s / ...
    │   ├── gcc.s / ...
    │   └── clang.s / ...
    └── shrunk-1/
        ├── source.c
        └── ...（同上，每个后端独立的汇编、编译/链接/运行 stdout/stderr）
```

`metadata.json` 和 `report.json` 包含类别、错误信息、随机种子、原始/缩减源码路径、各后端结果、复现命令（`--replay <source.c>`，以及带 `--seed`/`--count` 的 `seed_reproduce_command`）。`--replay` 会重新执行所有路径并保留工件；如果只想比较参考编译器，不依赖 Python 期望值，replay 会以 GCC/Clang 的一致结果为基准。

只有确认过的失败才应进入 `test/differential_regressions/`；使用 `--promote NAME`（或手工放入 `.c` 文件）并提交。随机生成的正常样例不要提交。

## 自检与模拟错误

```bash
build/differential-venv/bin/python test/differential_selftest.py
```

自检包括：

- Hypothesis 属性测试：负数除法/取模恒等式、无符号 32/64 位回绕、字面量后缀、生成程序安全性与括号平衡；
- 独立模拟错误：在 `build/differential/selftest/` 生成一个假 `test_emit_expr`，只对包含 `*` 的程序返回错误结果，验证检测、Hypothesis 自动缩减、工件保存、`--replay`、`--promote` 和目录 replay；再模拟一个总是编译失败的假后端，验证 `compile_failure` 分类；
- 固定种子复现：对真实 TTC 用相同 `--seed` 跑两次，比较报告里的 `case_digests`。

自检不会修改 TTC 核心源码。

## 已知边界与扩展方向

- 第一版只生成当前已稳定支持的 `int` 局部变量、表达式、赋值和嵌套块；不生成指针、函数调用、条件分支、循环、`void`/`char` 等尚未完整支持或不在第一阶段的语法。
- 条件分支/循环/函数调用等未来功能建议新增独立的 `diffgen/*.py` 功能模块与 `Program` 分支，在 `differential.py` 的 `FEATURES`/策略选择和 `--only` 选项注册；不要把所有语法揉进一个生成器。
- 变量声明、赋值和返回值的类型目前限制在 `int` 及可无损转换到 `int` 的表达式，避免 `int` 越界转换的实现定义行为；未来引入显式转换/更宽变量类型时，应在 `diffgen/types.py` 扩展语义模型并补属性测试。
- 每个用例独立执行四个后端，100 个用例通常需要几十秒（Debug `ttc` 与参考编译器进程启动是主要开销）；更大规模运行可用 `--count` 和 `--seed`，或未来将同阶段用例批处理/并行化。
- 失败分类与工件逻辑集中在 `differential.py`；复用 `benchmark.py` 的 `Case`/`Sample`、`check_values`、`time_compiles`、`check_assembly`、`failure_text` 及超时常量。
