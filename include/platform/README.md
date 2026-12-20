# TTC 目标平台

在仓库根目录执行下列命令，直接查看目标编译器、选项、文件位置和三张表。缺少的表会自动生成。

```sh
cmake --build build --target show_platform
```

如果整个 `build/` 都被清理了，先执行 `cmake -S . -B build -DBUILD_TESTING=ON`。自定义目标参数也保存在构建目录中，重建时要重新指定。例如，单独保留一份 ARM64 的配置可以这样做。

```sh
cmake -S . -B build/arm64 -DTTC_LAYOUT_COMPILER=clang -DTTC_LAYOUT_FLAGS=--target=aarch64-none-elf
cmake --build build/arm64 --target show_platform
```

## 在代码里使用

让 CMake 目标链接 `ttc_layout`，然后包含 [target.hpp](target.hpp)。以下常量描述被探测的 C 目标。

```cpp
#include "platform/target.hpp"

constexpr TypeId size_id = platform::size_type;
constexpr auto bits = platform::pointer_bits;
constexpr auto alignment = platform::max_fundamental_alignment;
```

| 构建目录下的文件 | 记录的内容 |
| --- | --- |
| `generated/platform/target_layout.def` | 按 `TypeId` 排序的原生类型大小、对齐和符号性 |
| `generated/platform/target_alias.def` | `size_t`、`ptrdiff_t`、C 的 `wchar_t` 和标准整数别名对应的原生类型 |
| `generated/platform/target_features.def` | 字节序、每字节位数、指针大小和对齐、最大基础对齐与编译器最大对齐 |

## 需要修改时

修改 [原生类型清单](../ast/builtin_type.def)、[C 探测模板](../../cmake/platform/target_layout.c.in) 或 [生成脚本](../../cmake/platform/GenerateLayout.cmake)。构建会覆盖生成文件。

探测使用目标编译器的 C11 freestanding 头文件 `<stddef.h>` 和 `<stdint.h>`，只编译到汇编。C11 的 `_Generic` 能区分同样宽的 `long` 和 `long long`。可选的整数别名只在目标提供时生成。要跟踪某个值，可以查看 `generated/platform/probe/` 中的 C 源码和汇编。

切换探测目标只改变这些表。[platform.hpp](platform.hpp) 中的调用约定和 x86-64 后端仍然单独管理。
