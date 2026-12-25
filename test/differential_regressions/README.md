# TTC 差分永久回归用例

这里只放**已确认**的 TTC 失败用例（通常是生成器缩减后的最小源码），不要把随机生成的正常样例提交进来。

- 文件命名：`<简短描述>.c`，每个文件只定义一个 `int target(...)` 函数。
  - 无参数：`int target(void)`，driver 调用一次；
  - 有参数：`int target(int p0, ...)`，支持 1～6 个 `int` 参数，driver 按 `diffgen/parameters.py` 中 `arg_sets_for_arity()` 的固定实参表逐次调用并比较全部返回值。
- 运行整个目录：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions
  ```

- 运行单个文件：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay test/differential_regressions/<name>.c
  ```

- 从确认的失败文件提升到本目录（会拒绝覆盖同名文件）：

  ```bash
  build/differential-venv/bin/python test/differential.py build/ttc --replay <shrunk-source.c> --promote <name>
  ```

replay 会同时跑正式 TTC 路径、未折叠 TTC 路径、GCC -O0 和可用的 Clang -O0，并以参考编译器的一致结果作为判定基准；失败时的汇编、stdout/stderr 和 JSON 报告保存在 `build/differential/` 下的运行目录。批量失败会先拆分成单函数源码再保存/提升，因此永久回归用例始终是独立的单函数文件。
