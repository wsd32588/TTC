# TTC 差分永久回归用例

这里只放**已确认**的 TTC 失败用例（通常是生成器缩减后的最小源码），不要把随机生成的正常样例提交进来。

- 文件命名：`<简短描述>.c`，每个文件只定义一个 `int target(void)` 函数。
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

replay 会同时跑正式 TTC 路径、未折叠 TTC 路径、GCC -O0 和可用的 Clang -O0，并以参考编译器的一致结果作为判定基准；失败时的汇编、stdout/stderr 和 JSON 报告保存在 `build/differential/` 下的运行目录。
