# 0x0D ham3 模块与工程化

## 模块

程序小的时候，所有定义放在一个文件里就够了。程序变大之后，一个文件会变得很长，不同的东西混在一起。ham3 用模块来分文件。

一个 `.ham3`文件就是一个模块。文件名就是模块名：

```ham3
// color.ham3
Color = choice { Red, Green, Blue }
```

`color.ham3` 就是模块 `color`，对于放在子目录里的文件，模块名是相对搜索根的路径。例如 `src/util/color.ham3` 就是模块 `"src/util/color"`。

## 导出

模块里的顶层定义默认是私有的，只有用 `export` 或 `exportImpl` 显式导出，才能在模块外访问：

```ham3
// color.ham3
Color = choice { Red, Green, Blue }

Eq(Color) = impl {
  eq = (@Red, @Red) => True
    <| (@Green, @Green) => True
    <| (@Blue, @Blue) => True
    <| _ => False
}

describe: Color -> String
describe = (@Red) => "Red"
        <| (@Green) => "Green"
        <| (@Blue) => "Blue"

Show(Color) = impl {
  show = describe
}

exportImpl {
  Eq(Color),
  Show(Color)
}

export { Color, describe }
```

`export` 用于导出类型、值等顶层定义，使其在模块外可见。`exportImpl` 用于导出类型对接口的实现，使其在模块外可见。二者必须放在模块的最后，即它们的后面不能再有其他顶层定义；它们之间的顺序不限。

`export` 后可以跟任意表达式，特别地，在 `export` 后跟组合时，可以不写键只写值。还可以在 `export` 后跟函数等。

当 `export` 导出类型时，不需要导出它的构造子。因为 `choice` 是结构类型，构造子一直都在，只是因为构造子的期望类型被导出了，所以导入者可以使用构造子来构造该类型。但类型的实现不会自动导出，需要使用 `exportImpl` 显式导出。

`exportImpl` 后可以跟集合表达式，类似于 `choice` 后跟的集合，表示导出多个类型对接口的实现。当有多个 `exportImpl` 时，会导出集合的并集。

泛型实现的导出需要在 `exportImpl` 中把类型及约束写全：

```ham3
// src/util/box.ham3
Box = (A: Type) => choice { Boxed(A) }

Eq(Box(A)) = impl <A: Type | Eq(A)> {
  eq = (@Boxed(x), @Boxed(y)) => eq(x, y)
}

export { Box }

exportImpl {
  <A: Type | Eq(A)> Eq(Box(A))
}
```

## 导入

用 `import` 来导入一个模块。`import` 很像一个函数：

```ham3
color = import("src/util/color")
// color = { Color = choice { Red, Green, Blue }, describe = Color -> String }
```

注意此时 `Red` 等构造子直接可用，而不需要通过 `color.Color` 来访问。

可以用模式绑定来解构模块，语法与正常的模式绑定没有差别：

```ham3
@{ Color } = import("src/util/color")
// Color = choice { Red, Green, Blue }
// describe 无法访问
```

```ham3
color @ { Color } = import("src/util/color")
// Color = choice { Red, Green, Blue }
// color = { Color = choice { Red, Green, Blue }, describe = Color -> String }
```

```ham3
@ = import("src/util/color")
// Color = choice { Red, Green, Blue }
// describe = Color -> String
```

`import` 也可以放在模块的任意位置：

```ham3
describe = import("src/util/color").describe
```

`let ... in` 或 `where` 也可以局部导入模块。

`import` 无法导入实现，要导入实现，需要使用 `importImpl`。`importImpl` 的语法与 `import` 不同，它并不像一个函数：

```ham3
@ = import("src/util/color")
importImpl "src/util/color"

// 此时可以使用 Color 实现的 eq 和 show
```

`importImpl` 只把实现加进当前模块的实例表。如果 `importImpl` 中涉及到独特类型身份的类型，需要先 `import` 进来。`importImpl` 只能放在顶层。

`import` 和 `importImpl` 的路径中不能写 `..`，不能逃逸出项目根目录。

## 重导出

重导出是指在一个模块中导入另一个模块的定义，然后再通过 `export` 或 `exportImpl` 导出，使其在模块外可见。例如：

```ham3
// src/util/index.ham3
importImpl "src/util/color"
importImpl "src/util/box"

exportImpl "src/util/color"
exportImpl "src/util/box"

export {
  @ = import("src/util/color")
  @ = import("src/util/box")
}
```

注意 `exportImpl` 跟字符串时表示导出整个模块的实现，此时该模块的实现必须先被导入。

实例不会自动穿过模块。假设 `palette` 导入了 `color` 的值和实例，`main` 只导入了 `palette`。`main` 不会自动拿到 `Eq(Color)`；`palette` 要写 `exportImpl "color"`，或者显式列出 `Eq(Color)`，`main` 才能用。

两个模块给同一个类型各写一份 `Eq(Color)` 并导出时不会报错。但如果某个模块同时 `importImpl` 它们就会产生冲突，编译器会报错。

菱形导入时不会重复报错，因为同一来源的实现只算一份。`main` 导入 `a` 和 `b`，`a`、`b` 都 `exportImpl "color"`，`main` 的实例表里 `Eq(Color)` 还是只有一份。

模块之间的 `import` 和 `importImpl` 形成一张图。图里不能有环，编译器会拒绝循环 `import`，并列出环上的模块。

## 标准库

标准库分核心和可选模块两部分。

核心部分自动导入。`Int`、`String`、`List`、`Maybe`、`Eq`、`Show`、`True`、`False` 这些直接可用，`Eq(Int)`、`Eq(String)` 等实现也已经在实例表里。核心的名字也绑定在 `std` 上，想限定访问时写 `std.mapList`、`std.Bool`。

其余的模块按需引入：

```ham3
M = import("std/map")
importImpl "std/map"
```

`import("std/map")` 返回模块导出的组合：`M.Map` 是类型，`M.insert` 是函数。也可以只接需要的名字：

```ham3
@{ Map, insert } = import("std/map")
```

`importImpl` 把模块的实现加进当前模块的实例表。和普通模块一样，实现不会自动跟着 `import` 走；实现挂在独特类型上时，要先引入模块，再 `importImpl`。

`std/` 前缀只留给标准库。用户模块路径不能以 `std/` 开头，项目 `root`、`lib` 里的 `std/...` 不参与解析，写了就报错。标准库的 `std/...` 只从内置 std 根找。

## 项目清单

当一个项目的文件多了以后，需要告诉编译器项目的根在哪里。项目根放一个 `project.ham3` 文件：

```ham3
// project.ham3
export {
  name = "coins",
  root = ".",
  lib = ["lib"],
  main = "src/main.ham3",
  entry = "main"
}
```

其中，`name` 定义了项目的名称；`root` 定义了项目的根目录，这是 `import` 和 `importImpl` 模块时的基准路径；`lib` 定义了库文件所在的目录列表；`main` 定义了主文件；`entry` 定义了程序的入口函数。

所有键都可以省略。`name` 默认是清单所在的目录名；`root` 默认是清单所在的目录；`lib` 默认是空列表；`main` 和 `entry` 没有默认值。`main` 省略时，`ham3 run` 必须显式给入口文件；`entry` 省略时，入口文件的 `export` 值本身就是入口函数。

清单也是程序，会以脚本的形式运行。它自己的 `import` 和 `importImpl` 只按清单所在目录和全局 `lib` 解析，不能用它自己还没求值出的 `root` 和 `lib`。清单里的神谕调用会真的执行，构建结果可能依赖运行环境。清单的 `export` 和 `exportImpl` 不会进入项目的模块系统，其它模块无法 `import` 及 `importImpl` 清单导出的内容。

全局 `lib` 默认是 `~/.ham3/lib`，可以用环境变量 `HAM3_LIB` 换成别的目录或一组目录，分隔符和系统 `PATH` 一样。查找顺序是 `root -> lib -> 全局 lib -> 内置神谕`。

## 入口

清单中 `main` 指向入口文件，而 `entry` 决定调用入口文件的哪个函数。

如果 `entry` 有值，则入口文件必须 `export` 一个组合，`entry` 值对应了组合中的某个键名：

```ham3
// src/main.ham3
os = import("os")

main: affine World(Ready) -> affine World(Done)
main = (w0) =>
  w0 |> os.print("Hello, ham3!") |> os.exit

export { main }
```

```ham3
// project.ham3
export {
  root = ".",
  main = "src/main.ham3",
  entry = "main"
}
```

如果 `entry` 省略，入口文件的 `export` 值本身就应是入口函数。把上面的 `export { main }` 换成 `export main`，再删掉 `project.ham3` 里的 `entry`，效果一样。

入口函数的类型统一是 `affine World(Ready) -> affine World(Done)`。运行时把 `affine World(Ready)` 令牌交给它，执行返回的 `affine World(Done)` 链。

`World` 是原语，按状态值索引；`os` 提供 `print`、`exit` 这些操作。`Ready` 和 `Done` 是入口使用的两个状态，可以由 `os` 或运行时提供，也可以在程序里定义；入口只看最终类型。

`os.print` 对任意状态都成立：`print: String -> affine World(s) -> affine World(s)`。上一章的 `affine World(Running) -> affine World(Running)` 是它在 `Running` 状态下的特化。

上一章的 `atm` 是状态机，不是完整程序。把它接到入口上：

```ham3
// src/main.ham3
os = import("os")
@{ atm } = import("atm")

main: affine World(Ready) -> affine World(Done)
main = (w0) =>
  w0 |> atm |> os.exit

export { main }
```

`atm` 从 `affine World(Ready)` 回到 `affine World(Ready)`，`os.exit` 再把它送到 `affine World(Done)`。完整程序的状态类型要从 `Ready` 到 `Done`。

`entry` 写的名字在入口文件的 `export` 组合里找不到，或者类型不是 `affine World(Ready) -> affine World(Done)`，都会在编译时报错。

`main` 省略时，`ham3 run` 必须显式给入口文件；`entry` 仍然按上面的规则生效。命令行显式给了文件时，以命令行为准，`main` 被覆盖，`entry` 仍然生效。
