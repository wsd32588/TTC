# TTC 差分永久回归用例

这里只放**已确认**的 TTC 失败用例（通常是生成器缩减后的最小源码），不要把随机生成的正常样例提交进来。

- 文件命名：`<简短描述>.c`。每个文件可以定义一个函数，也可以定义多函数组合失败所需的多个函数：
  - 单函数无参数：`int target(void)`，driver 调用一次；
  - 单函数有参数：`int target(int p0, ...)`，支持 1～6 个 `int` 参数，driver 按 `diffgen/parameters.py` 中 `arg_sets_for_arity()` 的固定实参表逐次调用并比较全部返回值；
  - 多函数：`int target_0(...)`、`int target_1(...)`...（0～6 个 `int` 参数）；replay 会为所有函数生成统一 driver，逐个调用所有实参组合并核对完整返回值列表。
- 运行整个目录（顶层 `.c` 文件逐个 replay；`driver.c` 不会被当作测试源码）：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions
  ```

- 运行单个文件：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions/<name>.c
  ```

- 复现失败工件目录或其中的 `source.c`：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay <artifact-dir>/source.c
  build/differential-venv/bin/python test/differential.py build/ttc --replay <artifact-dir>/shrunk-1
  ```

  若源码同目录存在 `driver.c`，replay 会复用该 driver；否则按函数签名自动生成等价 driver。

- 从确认的失败文件提升到本目录（会拒绝覆盖同名文件）：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay <shrunk-source.c> --promote <name>
  ```

  提升只保存 `source.c`；单函数和多函数源码都可以提升，之后 replay 会自动生成对应 driver。

replay 会同时跑正式 TTC 路径、未折叠 TTC 路径（按函数拆分后拼接汇编）、GCC -O0 和可用的 Clang -O0，并以参考编译器的一致结果作为判定基准；失败时的汇编、stdout/stderr 和 JSON 报告保存在 `build/differential/` 下的运行目录。批量失败若只能作为组合复现，工件的 `original`/`shrunk-*` 会保留完整的多函数源码和对应 driver，而不会被截断成第一个函数。
