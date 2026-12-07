# HAM compiler (hamc)

HAM 4.0 种子编译器，C++20，零第三方依赖。语义范围见 `../0x02 HAM 4.0 自举子集.md`。

## 构建

```sh
cmake -S . -B build
cmake --build build
```

## 测试

```sh
ctest --test-dir build --output-on-failure
```

测试约定（新增用例无需改动 CMake）：

| 目录 | 断言 |
| --- | --- |
| `tests/eval/` | `hamc --eval` 退出码为 0，stdout 与同名 `.golden` 完全一致 |
| `tests/ast/` | `--ast` 同上 |
| `tests/tokens/` | `--tokens` 同上 |
| `tests/error/` | 退出码非 0，stderr 包含同名 `.golden` 中的每一行 |

纪律：语义裁决不进代码，除非带着用例。

## 使用

```sh
hamc <file.ham> [--tokens | --ast | --eval]
```
