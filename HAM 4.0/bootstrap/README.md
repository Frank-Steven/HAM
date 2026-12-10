# HAM 4.0 自举编译器（bootstrap）

HAM 书写的 HAM 4.0 编译器：源码经 `compile(src, "main")` 编译为文本 LLVM IR，
再经 `clang`（仅链接 libc）出可执行文件。无 C 垫片——运行时全部由
`runtime.ham`（HAM 实现）承担。语义子集见 `../0x02 HAM 4.0 自举子集.md`。

## 文件结构

| 文件 | 职责 |
| --- | --- |
| `lexer.ham` | 词法（122 行） |
| `parser.ham` | 语法，产出 AST（403 行） |
| `cat.ham` | 编译期值表示、范畴代数、条件范畴与终止性模式匹配 |
| `state.ham` | 编译器状态、声明与全局常量 |
| `box.ham` | 装箱/拆箱（`%HamValue`）、类型描述符 |
| `env.ham` | 环境（id 间接表）、组合值、运行时覆写、操作数 |
| `array.ham` | 数组/字符串的运行时操作、惰性数组元素 |
| `instr.ham` | 指令发射、神谕、unsafe 内建（runtime.ham 专用） |
| `call.ham` | 函数调用编译、自由变量分析、参数包、泛型、spread 分派 |
| `eval.ham` | 表达式求值（兼编译期建图）、入口与组装 |
| `runtime.ham` | 运行时：全部 `ham_*` 的 HAM 实现（编译任何源码前前置） |
| `driver.ham` | fixpoint 驱动：readFile → compile → writeFile |

`cat.ham` ~ `eval.ham` 由原 `emit.ham` 按段头拆分，拼接后与原文件字节一致；
拼接顺序即定义顺序（顶层惰性绑定按名解析，顺序无关正确性，但保持原序
以便对照历史）。

## 验证协议（改编译器模块后必须执行）

```sh
make regen      # 1. 重生成全部 golden/runout（模块变动会改变 IR 文本）
make test       # 2. 回归：golden diff + runout 运行对拍
make fixpoint   # 3. 不动点：seed 自编译 → hamc₁ → 对拍闭合
```

四者关系：golden 锁定「编译器输出 IR 文本」，runout 锁定「产物运行行为」，
fixpoint 锁定「自举一致性」。只改注释/文档可跳过 regen。

## 测试约定（tests/）

每个用例至多 4 个文件，以 `foo` 为例：

- `foo.tail.ham`：测试体。拼在编译器模块后整体 `--eval`；编译类用例
  经 `compile(rt + src, "main")` 产出 IR，写 `/tmp/ham_boot_foo.ll`
- `foo.golden`：`--eval` 输出的锁定文本（错误模型用例锁定 IR 里的
  `; ERROR:` 注释）
- `foo.stdin` / `foo.runout`：可选。存在 runout 时 test.sh 自动 clang
  链接产物、运行、对拍输出

## 注意事项（踩过的坑）

- **命名卫生**：runtime.ham 与用户源码共用顶层命名空间。用户 `src`
  不得定义 `u`（底层神谕组合）与任何 `rtXxx`，否则运行时辅助函数的
  自由变量解析到用户绑定，报出误导性的「捕获运行时值」错误
- **`&&` / `||` 是严格运算符**（不短路）。类型守卫后接宿主敏感操作
  （`code`、算术、字符串下标）必须用嵌套 `if`，不能靠 `&&` 链
- **神谕投影即调用**：`os.inputInt` / `os.input` / `os.random` 写法是
  `os.inputInt.value`，**不是** `os.inputInt()`（会对结果二次调用）
- **常量不折叠**：`interpretCall` 对字面量算术也发射指令（折叠交给
  LLVM），所以「编译期求值」的结果常是符号值，设计判定期望时注意
- **运行时值捕获**：普通编译函数（compileCall 路径）不支持捕获运行时
  值，跨函数引用须显式传参
- 自编译递归深度大，`hamc₁` 需要大栈（fixpoint.sh 已带链接标志）
