# TTC 的第一批自举

在原生 x86-64 Linux（含 WSL）执行以下命令。使用宿主 GCC 或 Clang 工具链，保持 `TTC_LAYOUT_FLAGS` 为空。

```sh
cmake -S . -B build -DBUILD_TESTING=ON -DTTC_BOOTSTRAP=ON
cmake --build build -j4
ctest --test-dir build -R 'cli.tags|bootstrap\.' --output-on-failure
build/bootstrap/ttc_stage2 --dump-ir bootstrap/lexer.c
```

| 可执行文件 | 谁编译了 `bootstrap/lexer.c` |
| --- | --- |
| `build/ttc` | 宿主 C 编译器 |
| `build/bootstrap/ttc_stage1` | `build/ttc -S` |
| `build/bootstrap/ttc_stage2` | `ttc_stage1 -S` |

三者共享同一批 C++ 对象。后两代用宿主工具链汇编和链接，只链接本代的字符分类对象。宿主版的 `libttc_frontend.a` 不进入两代链接，缺少符号会直接报错。普通开发可只构建 `--target ttc`，或配置 `-DTTC_BOOTSTRAP=OFF`。

## 如何验收

- `cmake --build build --target bootstrap -j4` 比较两次产生的 `lexer1.s`、`lexer2.s` 和对应的目标文件。不同宿主工具链的产物无需互相相同。
- `bootstrap.bytes` 用宿主 C 调用第二代的三个函数，逐一检查 -128 到 255 的输入。两代产物一致也可能保留相同的错误，因此还需要独立的结果对照。
- `bootstrap.rebuild` 让第二代再次编译自身的 C 部分，再比较三代的 Token、IR 和汇编，最后汇编链接样例并检查退出码 14。
- `cli.tags` 验证宿主驱动调用 TTC 生成的函数，同时检查非法声明和作用域。

## 当前 C 子集

文件作用域支持具名 `enum` 和 `struct`。枚举常量可隐式递增或指定有符号十进制整数，限制在 32 位 int 范围内。枚举常量作为 int，局部枚举对象在当前 SysV 目标按是否含负值选用 int 或 unsigned int。

局部结构体支持单个 int 字段声明、按顺序的花括号初始化、缺省字段补零和 `object.field` 读写。每个字段绑定独立的 VarDeclId 并沿用整数槽位。字段不保证有连续地址。暂不支持嵌套结构体、整体赋值、取地址、sizeof、按值传递和跨模块结构体布局。关键字表中的预留项也要经过 Parser 和后端实现才能使用。

下一批迁移先选无外部调用、参数和返回值均为 int 的小函数。保持 C 接口与 `include/lexer/byte_class.h` 一致，并补宿主侧独立对照。
