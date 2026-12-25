# TTC 自动化差分测试（第二阶段）

这套工具用 Python + Hypothesis 生成合法 C 程序，把同一份源码分别送进四条路径比较完整返回值：

1. `ttc -S`：正式路径（开启常量折叠）
2. `test_emit_expr`：同一 IR/codegen 路径，关闭折叠
3. `gcc -O0`
4. `clang -O0`（存在时）

一个翻译单元可以包含多个独立测试函数（符号 `target_0`、`target_1`...），统一的 GCC driver 逐个调用并打印完整 int 返回值；支持 `int target(int p0, ...)` 的 1～6 个参数，每个函数会按固定参数表被调用多次。`--batch-size 1` 保留原有单用例执行模式作为对照。

## 文件与依赖

```text
test/
├── differential.py              # CLI、Hypothesis 驱动、批量执行/拆分、工件、报告、replay
├── differential_selftest.py     # 属性测试 + 模拟错误/批量拆分/缩减/复现/覆盖自检
├── differential-requirements.txt
├── differential.md              # 本说明
├── diffgen/
│   ├── types.py                 # C 整数类型、提升、字面量后缀、C 语义求值
│   ├── expressions.py           # 表达式 AST、括号/优先级渲染、Hypothesis 策略
│   ├── programs.py              # 语句 AST、多环境求值、渲染、生成状态
│   ├── dependencies.py          # 新增：数据依赖赋值模式
│   ├── scopes.py                # 新增：嵌套作用域遮蔽模式
│   ├── parameters.py            # 新增：1～6 个 int 参数与实参表
│   └── stats.py                 # 新增：源码覆盖、语法特征、依赖敏感性、耗时统计
└── differential_regressions/    # 少量确认过的永久回归用例（见其 README）
```

临时文件全部放在 `build/differential/`（或 `--work-dir` 指定目录）下；正常样例只保留源码哈希和统计，不把随机样本提交到 Git。

安装依赖（仓库根目录；虚拟环境放在 `build/` 下）：

```bash
python3 -m venv build/differential-venv
build/differential-venv/bin/pip install -r test/differential-requirements.txt
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
```

`test_emit_expr` 是未折叠路径必需的；默认查找 `ttc` 同目录的 `test_emit_expr`，也可用 `--test-emit-expr` 指定。系统 `python3` 没有 Hypothesis 但存在 `build/differential-venv` 时，脚本会自动切换解释器。

## 运行

```bash
# 默认 all，对 expression/assignment/dependency/scope/params 每个功能各跑 count 个用例
build/differential-venv/bin/python test/differential.py build/ttc --count 100

# 验收/常用模式（默认 batch-size=20）
build/differential-venv/bin/python test/differential.py build/ttc --only expression --count 500 --seed 42
build/differential-venv/bin/python test/differential.py build/ttc --only dependency --count 500 --seed 42
build/differential-venv/bin/python test/differential.py build/ttc --only scope --count 200 --seed 42
build/differential-venv/bin/python test/differential.py build/ttc --only params --count 200 --seed 42

# 原有单用例执行模式（对照；每个函数单独编译/链接/运行）
build/differential-venv/bin/python test/differential.py build/ttc --only expression --count 100 --seed 42 --batch-size 1

# 复现失败工件或永久回归目录（目录只读顶层 .c）
build/differential-venv/bin/python test/differential.py build/ttc --replay <source.c>
build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions

# 把确认过的失败源码提升到永久回归目录（需要 --replay 单个失败文件）
build/differential-venv/bin/python test/differential.py build/ttc --replay <source.c> --promote bug_name
```

常用选项：`--seed N`、`--only {all,expression,assignment,dependency,scope,params}`、`--batch-size N`（默认 20）、`--shrink-search-count N`（默认 100）、`--max-depth N`、`--max-variables N`、`--max-statements N`、`--max-block-depth N`、`--work-dir DIR`、`--no-clang`、`--test-emit-expr PATH`、`--gcc PATH`、`--clang PATH`。

`--count` 是每个被选功能的目标用例数；批量模式下实际执行数为
`ceil(count / min(count, batch-size)) * min(count, batch-size)`，可能略高于目标（例如 count=25、batch=20 会执行 40 例）。失败或 Hypothesis 重试时 `executed` 会包含实际尝试次数，报告另有 `passed`、`batches`、`unique_sources` 等字段。固定种子由 Hypothesis 的 `@seed()` 保证复现；`case_digests` 可用于逐例核对。

## 第一阶段/第二阶段生成能力

### expression（原有随机表达式）

- 十进制整数字面量及 `u`/`l`/`ll`/`ul`/`lu`/`ull`/`llu` 大小写后缀；一元 `+ - ~`；二元 `+ - * / %`；按优先级最小括号和额外括号节点；`--max-depth` 控制递归深度。
- 边界值权重提高：字面量 20% 采边界值，另有边界叶子和负边界表达式；不安全的运算（溢出、除零、`INT_MIN / -1`）在生成阶段被拒绝。
- int 范围回退不再总是落到 `0`；批量列表要求批次内源码唯一，明显降低重复率。

### assignment（原有随机赋值，保留作对照）

- 原来的随机局部变量/初始化/赋值/嵌套块策略保持不变；它不保证返回值读取变量，适合作为“改进前”基线，不作默认有效性依据。

### dependency（数据依赖模式）

每个程序包含：

- 声明依赖链（两变量及以上时 `v1` 的初始化读取 `v0`）；
- 强制自身更新（表达式读取目标变量且值确实改变）；
- 强制变量间赋值（`target = f(source)`）；
- 强制连续赋值（`a = b = expr;`，两变量及以上时）；
- 强制返回发生变化的 sink 变量：生成结束时会比较 sink 的最终值与声明初值，若相同则追加一次安全的赋值使其不同。

因此删除全部独立赋值后，返回值必然改变；`changed_when_assignments_removed` 应接近 100%。声明都在赋值之前，避免删除赋值后初始化器变得不安全。

### scope（嵌套作用域遮蔽）

生成的形状刻意让两层恢复都可观察：

```c
int v0 = A; int v1 = B;
{
    int v0 = ...;       // 遮蔽外层 v0
    v0 = D;             // D != A
    { int v0 = ...; v0 = F; }  // F != D（max-block-depth >= 2 且有两个外层变量时）
    v1 = v0;            // 必须恢复内层值 D，而不是泄漏 F
}
return v0 <op> v1;      // 外层 v0 必须恢复 A；v1 携带 D
```

生成器保证内层最终值不同于外层值，以及嵌套层值不同于待恢复值；返回表达式选择所有参数/变量值都安全的运算符。`--max-block-depth` 默认 2，scope 模式至少使用一层。

### params（1～6 个 int 参数）

- 参数个数从 1..6 生成；每个参数至少通过一个局部声明读取，确保 6 个参数寄存器都被使用。
- 每个元数使用固定实参表 `arg_sets_for_arity(k)`：全 0、全 1、全 -1、混合小值、`INT_MAX`/0 交替、`INT_MIN`/-1/2 等边界组合；统一 driver 对每个函数调用全部实参组合。
- 多环境求值：表达式的每个运算都同时在所有实参对应的变量值上验证，任一组合不安全就回退到安全表达式/字面量，保证 driver 的任何一次调用都没有 UB。
- 赋值目标限制为局部变量，保证参数本身不被覆盖；返回表达式强制引用参数，并在所有实参下结果不变时回退到 `p0`，因此 `param_sensitivity_ratio` 为 100%。
- `--max-variables` 在 params 模式下至少为参数个数（每个参数一个局部变量）。

### 语义约束

`diffgen/types.py` 实现生成器自己的 C 整数模型：

- 字面量类型与 TTC 的 `decimal_literal_type()` 一致（`int`/`long`/`long long` 及无符号版本，64 位目标布局）；
- 整数提升与通常算术转换；有符号溢出、除零、`INT_MIN / -1` 直接拒绝；
- 无符号 `+ - *` 按位宽回绕；负数 `/`、`%` 用 C 的向零截断规则（不使用 Python 负数 `//`、`%`）；
- 声明初始化表达式禁止读取正在声明的变量；遮蔽声明初始化器会排除遮蔽名；表达式无副作用，赋值都是独立语句，避免未定义求值顺序。

## 差分判定与失败分类

| 键 | 含义 |
| --- | --- |
| `compile_failure` | 任一编译器（`ttc`、`test_emit_expr`、GCC、Clang）非零退出 |
| `assemble_or_link_failure` | 编译出汇编后，GCC 汇编/链接 driver 失败 |
| `run_failure` | 生成程序自身非零退出 |
| `timeout` | 编译、链接或运行超时（复用 `benchmark.py` 的超时常量） |
| `result_mismatch` | TTC 正式/未折叠路径与期望值或参考编译器结果不一致 |
| `reference_disagreement` | GCC 与 Clang 的结果互相不一致 |
| `generator_error` | 生成器/期望值问题，或参考编译器结果与期望值不一致 |

先检查阶段失败（编译、链接、运行及其超时），再比较完整返回值列表；参考编译器结果与生成器期望不一致时归为 `generator_error`，TTC 与参考/期望不一致时归为 `result_mismatch`。失败时不会修改 TTC 源码。

## 批量编译、拆分与失败缩减

- 一个翻译单元包含 `batch-size` 个独立函数，符号 `target_0`... 唯一；`test_emit_expr` 接口一次只接受一个函数，因此未折叠路径仍按函数调用并把汇编片段拼接，其余三个路径按批编译一次。
- driver 输出顺序固定，由 `benchmark.check_values` 校验每个返回值；`compile`/`link`/`run` 分阶段记录耗时。
- 批量模式下关闭 Hypothesis 对批次列表的 shrink 阶段，避免对整批固定长度列表反复编译导致失败缩减过慢。
- 失败处理以原始批次的 `category` 为目标（后续验证和缩减都要求复现该类别）：
  1. **可隔离失败**：二分拆分递归检查子集；只有单函数也能复现原始类别时才算隔离成功。隔离出的单函数是真实失败输入，作为 `original` 重新执行确认；随后在该功能的**单程序策略**上运行独立 Hypothesis 属性测试（预算 `--shrink-search-count`，默认 100，使用同一 seed），仍只接受同一失败类别，由 Hypothesis 自动缩减为 `shrunk`。
  2. **仅组合失败**：所有单函数都不复现原始类别时，保留**完整失败批次**作为 `original`，绝不退化成第一个函数。对完整函数序列执行按函数集合的 delta debugging（ddmin：分块删除、取子集，每个候选重新执行，只保留仍触发原始类别的组合），最终得到仍触发原始失败的最小函数组合作为 `shrunk`。`original` 和 `shrunk` 都会重新执行并确认类别；若最小组合就是完整批次，也按原始输入回退记录。
  3. **缩减回退**：delta debugging 异常/无法确认，或 `shrunk` 重新执行不再失败、类别与原始类别不符时，回退到完整 `original` 批次，保留原始错误类别，记录 `shrink_fallback=true`。报告类别始终不会因重跑意外通过而变成 `None`。
- 失败条目的 `original_source`/`shrunk_source` 可能是单函数，也可能是包含 `target_0`、`target_1`... 的多函数翻译单元；同时记录 `failure_scope`（`single`/`batch`）、`original_function_count`、`shrunk_function_count`、`original_confirmed`、`shrunk_confirmed`、`shrink_fallback` 和 `delta_debug`（`calls`、`original_functions`、`shrunk_functions`、`reduced`、`fallback`）。`original_result`/`shrunk_result` 保存重新执行后的 `expected_values`、实际返回值、各后端阶段状态与诊断。
- 单用例模式（`--batch-size 1`）仍直接使用 Hypothesis 对单个程序的自动缩减，保留原有行为作为对照。

失败工件仍保存到：

```text
build/differential/run-<时间>-<pid>/
├── report.json
├── cases/                         # 正常用例临时目录，成功即清理
└── failures/<feature>-<hash>/
    ├── metadata.json
    ├── original/{source.c,driver.c,*.s,*.compile.stdout/stderr,*.link.*,*.run.*}
    └── shrunk-1/{source.c,driver.c,...}
```

多函数失败时，`original/` 与 `shrunk-1/` 的 `source.c` 包含多个 `target_N` 函数，`driver.c` 是对应多函数 driver（逐函数、逐实参组打印返回值），metadata 记录 `function_count`、`function_names`、`expected_values` 与完整结果。`metadata.json`/`report.json` 还包含类别、错误信息、种子、批次设置、来源路径、`replay_command` 与 `seed_reproduce_command`。

`--replay` 支持以下输入：

- 单函数 `int target(void)` 或 1～6 个 `int` 参数的 `int target(int p0, ...)`；
- 多函数 `int target_0(...)`、`int target_1(...)`...（0～6 个 `int` 参数）；replay 会为所有函数生成统一 driver，按各自实参表逐个调用并校验全部返回值；
- 失败工件中的 `source.c`：自动发现同目录 `driver.c` 并复用对应 driver；对提升到永久回归目录或单独复制出来的多函数源码，则按函数签名自动生成 driver；
- 同时含 `source.c` 与 `driver.c` 的工件目录（例如 `--replay failures/.../shrunk-1`）；
- 永久回归目录（顶层 `.c` 文件逐个 replay，`driver.c` 不会被误当作测试源码）。

多函数 replay 中，`test_emit_expr` 仍逐函数拆分源码后编译并拼接完整汇编，正式 TTC、GCC、Clang 则编译完整多函数翻译单元，保持四条验证路径。只有重新执行确认过的失败才应 `--promote` 进入 `test/differential_regressions/`。

## 覆盖率与耗时报告

每个功能报告和顶层 `report.json` 都包含 `coverage`，明确分成四块：

1. `source_coverage`（真实源码唯一性/执行覆盖）：
   - `executed_cases`、`passed_cases`、`batches`；
   - `unique_sources`、`duplicate_sources`、`duplicate_rate`、`unique_rate`；
   - 规范化源码哈希：函数符号统一渲染为 `target`，批内用 `unique_by` 约束唯一源码。
2. `syntax_features`（AST 语法特征统计，不是代码覆盖率）：
   - `operators`: `unary`、`binary`、`by_symbol` 计数；
   - `expression_depth_histogram`（每个表达式根深度分布）与 `max_expression_depth_histogram`（每程序最大深度分布）；
   - `variable_declarations`、`assignment_statements`、`assignment_targets`、`variable_reads`、`parameter_reads`、`local_variable_reads`；
   - `chain_assignments`、`self_updates`、`assignments_referencing_variables`、`declarations_referencing_variables`；
   - `nested_scopes`: `blocks`、`max_nested_scope_depth`、`nested_scope_depth_histogram`、`shadowing_declarations`、`programs_with_shadowing`、`shadowing_program_ratio`；
   - `literals`: `literal_count`、`boundary_literals`、`boundary_literal_ratio`、后缀分布、类型分布；
   - `parameter_arity_histogram`。
3. `semantic_dependency`（真实数据依赖）：
   - `returns_referencing_variables(_ratio)`、`returns_referencing_parameters`；
   - `cases_with_assignments`、`cases_without_assignments`；
   - `changed_when_assignments_removed`、`unchanged_when_assignments_removed`、`unsafe_when_assignments_removed`（删除所有独立赋值/连续赋值、保留声明和参数后的语义比较；删除后发生未定义运算的单列，不计作有效敏感）；
   - `assignment_sensitivity_ratio = changed / cases_with_assignments`；
   - `parameterized_cases`、`param_changed_across_arg_sets`、`param_unchanged_across_arg_sets`、`param_sensitivity_ratio`；
   - `semantic_dependency_cases` = 赋值敏感或参数敏感的程序数，`semantic_dependency_ratio = / executed_cases`。
4. `timings`（每后端每阶段）：
   - `ttc`/`unfolded`/`gcc`/`clang` × `compile`/`link`/`run` 的 `seconds`、`calls`、`average_seconds`；
   - 批量模式下 `ttc`/`gcc`/`clang` 的 compile/link/run calls 为批次数，`unfolded` 的 compile calls 为函数数（其 link/run 仍按批）；平均时间按 calls 计算。

## 自检与模拟错误

```bash
build/differential-venv/bin/python test/differential_selftest.py
```

自检包括：

- C 除法/取模、无符号 32/64 位回绕、字面量后缀；
- 失败分类（含多返回值）；
- 原 assignment/expression、dependency、scope、params 生成器属性（依赖敏感性、遮蔽结构、参数元数与实参敏感性、表达式深度上限）；
- 单用例模拟错误：假 `test_emit_expr` 只在源码包含 `*` 时返回错误，验证检测、Hypothesis 缩减、成功者/失败者工件、replay、promote、目录 replay；
- 批量模拟错误：假 `test_emit_expr` 只在源码包含 `+` 时返回错误，验证批次拆分/隔离、独立单程序缩减、工件与 replay；
- 模拟编译失败：检测 `compile_failure` 并缩减；
- 仅多函数组合失败：假 TTC 在翻译单元包含 ≥2 个函数时编译失败、单函数时委托真实 TTC；验证完整原始批次（3 函数）被保存、按函数集合 delta debugging 缩减到最小 2 函数组合、original/shrunk 重跑确认、原始类别 `compile_failure` 保留、多函数 driver/工件、以及原目录/工件目录/独立复制源码的多函数 replay；
- delta debugging 最小组合：在 4 个函数中用定向失败谓词验证只保留真正触发失败的两个特定函数；
- 缩减回退：构造 ddmin 不可用以及 shrunk 重跑通过的情形，验证回退到完整原始批次并保留原始错误类别和确认标记；
- 固定种子复现：单用例模式与批量模式分别重跑并比较 `case_digests`；
- 覆盖/耗时报告字段：dependency 依赖敏感性 100%、params 元数/参数敏感性、后端 compile/link/run 计时存在。

自检不修改 TTC 核心源码。

## 实测参考（2026-12-25，本机 WSL，seed=42，batch-size=20）

| 功能 | 执行 | 唯一源码 | 重复率 | 关键有效性 | 耗时 |
| --- | ---: | ---: | ---: | --- | ---: |
| expression | 500 | 422 | 15.6% | 全部深度/运算符/后缀覆盖 | 26.3s |
| dependency | 500 | 481 | 3.8% | 返回引用变量 100%，删赋值后变化 100% | 25.2s |
| scope | 200 | 199 | 0.5% | 遮蔽程序 100%，嵌套深度 2 占 100% | 15.7s |
| params | 200 | 200 | 0% | 1～6 参数全覆盖，参数敏感 100% | 14.4s |
| assignment（对照） | 500 | 500 | 0% | 返回引用变量 26%，删赋值后变化 11% | 34.1s |

单用例对照（同一生成器、`--batch-size 1`）：expression 100 例约 106.7s，dependency 100 例约 106.3s；批量模式按用例计约快 20 倍。500 例批量生成仅需 25 个翻译单元，TTC/GCC/Clang 各自的编译、链接、运行各 25 次（未折叠路径仍按函数调用 500 次编译、25 次链接/运行）。

### 与基线 d85390b 的对比

- 基线统计（用户给出的 seed=42/123 共 400 例）只有 297 份不同源码（唯一率 74.3%）；200 个赋值测试中 100 个返回值不引用变量，删除独立赋值后仅 43 个返回值变化（21.5%），139 个不变，18 个产生不安全运算。
- 本版新 `dependency` 模式 500 例：唯一源码 481（96.2%），返回值引用变量 100%，删除赋值后变化 100%（0 个不变/不安全）；`scope`/`params` 唯一率 99.5%/100%；`expression` 唯一率 84.4% 也高于基线。
- 原有 `assignment` 随机模式保留作对照，本轮 500 例唯一源码 500，但返回值引用变量仅 26%、删除赋值后变化 11%，说明不能靠原随机赋值模式覆盖数据依赖错误，需使用新的 `dependency`/`scope`/`params` 模式。
- 基线旧版单用例约 81.5s/100（expression）、82.6s/100（assignment）；本版保留的单用例模式约 106.7s/100（含新增的覆盖/耗时统计开销），而批量模式 500 例约 25–26s，按用例计约快 20 倍，并显著减少编译器/链接器进程启动次数。

## 已知边界与扩展方向

- 本轮不测试 namespace、指针、函数调用、分支和循环；测试路径不依赖当前 Namespace/Name Mangling 开发中的内部表示。
- 批量模式当前串行执行，未实现并行；如需并行应限制并发数，避免抢占 WSL 资源。
- 可隔离为单函数的批量失败，单程序独立缩减是在策略上重新寻找同类失败并缩减，`shrunk` 可能与隔离出的原始失败程序不同（但类别一致）。仅组合失败使用按函数集合的 delta debugging，`shrunk` 是原始批次的子集，保持原始函数体不变；不在函数集合缩减后继续做函数体内 Hypothesis 缩减，如需这种缩减需要 Hypothesis 内部缓冲或额外缩减器支持。
- 多函数 replay 按 `int target(...)`/`int target_N(...)` 函数名与 0～6 个 `int` 参数解析；生成源码以外的自定义函数名、指针参数或辅助函数不在自动 driver 支持范围内。
- 未来语法（指针、调用、if/while）建议各加独立的 `diffgen/<feature>.py` 模块并注册到 `FEATURES`/`--only` 与 `_program_strategy`；扩展类型/转换时同步扩展 `diffgen/types.py` 与属性测试。
- 批量主路径复用 `benchmark.py` 的 `Case`/`Sample`、`check_values`、`failure_text` 与超时常量；`test_emit_expr` 的单函数接口导致未折叠路径不能完全批处理，这是当前效率上限之一。
