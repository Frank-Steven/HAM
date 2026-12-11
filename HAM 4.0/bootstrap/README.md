# HAM 4.0 自举编译器（bootstrap）

HAM 书写的 HAM 4.0 编译器：`compile(src, "main")` 把源码编译为文本 LLVM IR，
再经 `clang`（仅链接 libc）出可执行文件。无 C 垫片——运行时全部由
`runtime.ham`（HAM 实现）承担，且由 `compile` 自动并入，编译只需指定
入口 monad 表达式。语义子集见 `../0x02 HAM 4.0 自举子集.md`。

## 组装：文件即组合（0x00 §模块，无 shell 拼接）

模块组装一律用 HAM 原生语法表达。文件导入的唯一形式是全提取声明
`{...} = import ("./x.ham")`（裸 `import("...")` 声明与键提取
`{ a } = import ("./x.ham")` 均已移除/报错）：include 语义，目标文件的
顶层声明拼进当前作用域（DFS 前序展开、按路径字符串记忆化去重、相对
引入文件所在目录解析）。文件即组合：每个文件做闭合检查，引用的名字必须
由本文件的键、全提取导入的模块闭包的键、或根环境内建提供。
**`compiler.ham` 是模块依赖的唯一权威清单**；seed（C++）与自举编译器
（HAM）实现了同一套展开与闭合规则。

- 编译器模块（`lexer/parser/cat/state/box/env/array/instr/call/eval`）
  只经 `compiler.ham` 引入，不在脚本里维护文件列表；各模块自身也用
  `{...} = import ("./x.ham")` 显式声明依赖
- `compile(src, entry)` 的字符串源码无目录信息：其中的 import 相对
  进程工作目录解析（test.sh / fixpoint.sh 都在 bootstrap/ 下运行）
- 神谕模块不是文件：`import("os")` / `import("unsafe")` 用绑定形式
  `{ os } = import("os")`（或 `{...} = import ("os")`）；表达式位置的
  文件 import 未落地

## 文件结构

| 文件 | 职责 |
| --- | --- |
| `compiler.ham` | 模块依赖清单（`{...} = import` 声明） |
| `lexer.ham` | 词法 |
| `parser.ham` | 语法，产出 AST |
| `cat.ham` | 编译期值表示、范畴代数、条件范畴与终止性模式匹配 |
| `state.ham` | 编译器状态、声明与全局常量 |
| `box.ham` | 装箱/拆箱（`%HamValue`）、类型描述符 |
| `env.ham` | 环境（id 间接表）、组合值、运行时覆写、操作数 |
| `array.ham` | 数组/字符串的运行时操作、惰性数组元素 |
| `instr.ham` | 指令发射、神谕、unsafe 内建（runtime.ham 专用） |
| `call.ham` | 函数调用编译、自由变量分析、参数包、泛型、spread 分派 |
| `eval.ham` | 模块图加载与文件闭合检查、import 展开、表达式求值（兼编译期建图）、入口与组装 |
| `runtime.ham` | 运行时：全部 `ham_*` 的 HAM 实现（compile 自动并入） |
| `driver.ham` | fixpoint 驱动：readFile → compile → writeFile |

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

- `foo.tail.ham`：测试体。首行 `{...} = import ("../compiler.ham")` 引入编译器，
  seed `--eval` 直接求值；编译类用例经 `compile(src, "main")` 产出 IR，
  写 `/tmp/ham_boot_foo.ll`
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
- **组合即作用域**：组合字面量的兄弟值以组合自身键解析——
  `{ i = e, node = f(i) }` 里 `node` 的 `i` 是组合键而非外层变量
  （RHS 看外层，兄弟引用看组合）。撞名时先把外层值提到 `let`
- **`{}` 判等的怪癖**：非空组合 `f == {}` 得 `{}`（非 Bool），`if` 按假
  处理会漏检；神谕令牌组合的失败判定查 `f.value == {}`
- **`! (x == {})` 是执行模式分歧源**：解释态 `comb == {}` 得 `{}`、
  `!{}` 仍是 `{}`（falsy）；编译态经 `hvEqEmpty` 得真 Bool、`!` 正常
  取反——同一源码两模式走不同分支（解释态实际从未走过 then 分支）。
  「命中/未命中」要用显式 `hit` 标志返回（见 `findMod`），禁止否定
  `{}` 判等
- **顶层名全局唯一**：模块间同名顶层绑定会被惰性覆写，且 `<-` 递归的
  自引用在求值时按名解析——参数列表不同的重名（如 `fvList` 撞名）会
   `{}` 传播成无限递归。新加顶层函数先查全工程重名
- **神谕投影即调用**：`os.inputInt` / `os.input` / `os.random` 写法是
  `os.inputInt.value`，**不是** `os.inputInt()`（会对结果二次调用）
- **常量不折叠**：`interpretCall` 对字面量算术也发射指令（折叠交给
  LLVM），所以「编译期求值」的结果常是符号值，设计判定期望时注意
- **运行时值捕获**：普通编译函数（compileCall 路径）不支持捕获运行时
  值，跨函数引用须显式传参
- 自编译递归深度大，`hamc₁` 需要大栈（fixpoint.sh 已带链接标志）
