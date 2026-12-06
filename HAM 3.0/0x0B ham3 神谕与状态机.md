# 0x0B ham3 神谕与状态机

## 纯函数与外部世界

纯函数的输出只依赖输入，不依赖外部状态，也不会产生副作用。对于同样的输入，它总是产生相同的输出。

但程序要读输入、写输出、取时钟、访问网络。这些操作会改变外部世界，不能是普通纯函数。

为了在保持纯函数性质的同时与外部世界交互，ham3 引入了世界令牌来表示外部世界：

```ham3
World: (s: State) -> Type
```

`World(s)` 表示当前状态为 `s` 的世界令牌类型。`s` 是一个状态值，不是状态类型；`World(Running)` 里的 `Running` 是 `ConsoleState` 的一个值。跟变体和组合不同，`World` 是一个抽象类型族，由运行时提供，属于神谕类型。

下面每个例子都会重新写一次 `World: (s: ...) -> Type`，只是为了说明这个例子的状态类型；实际程序里 `World` 是原语，只声明一次。

令牌的操作构成了状态机。

## IO 操作

对于控制台而言，只有一种状态：

```ham3
ConsoleState = choice { Running }

World: (s: ConsoleState) -> Type
initial: World(Running)
```

对控制台令牌的操作，以最简单的读一行及打印一行为例：

```ham3
readLine: World(Running) -> { line: String, next: World(Running) }
print: String -> World(Running) -> World(Running)
```

`readLine` 消费令牌，返回读到的行和下一个令牌。`print` 消费令牌，打印字符串，返回下一个令牌。它们不改变状态，所以前后都是 `World(Running)`。

`print`、`readLine` 来自 `os` 模块；例子里省略了 `os.`，完整程序里写 `os.print`、`os.readLine`。

`os.print` 对任意状态都成立：`print: String -> World(s) -> World(s)`。控制台例子里 `s = Running`，所以写成 `World(Running) -> World(Running)`。

可以用 `let @{ ... } = ... in` 来解构 `readLine` 返回的组合，获取下一个令牌。

由此，我们终于可以写出一个 Hello World 了：

```ham3
hello: World(Running) -> World(Running)
hello = (w) =>
  w |> print("Hello World")
```

试试读操作：

```ham3
readHello: World(Running) -> World(Running)
readHello = (w) =>
  let @{ line, next @ w } = readLine(w) in
  w |> print("Hello " + line)
```

## 状态机

先来看看一扇门，它有两个状态：

```ham3
DoorState = choice { Closed, Open }

World: (s: DoorState) -> Type
```

`World(Closed)` 是门关着的时候的令牌，`World(Open)` 是门开着的时候的令牌。它们的类型不同。

门的状态变化可以用操作来表示：

```ham3
open: World(Closed) -> World(Open)
close: World(Open) -> World(Closed)
ringBell: World(Closed) -> World(Closed)
```

其中，`open` 和 `ringBell` 只作用于关着的门，`close` 只作用于开着的门。类型签名明确规定了每个操作适用的状态。

程序从运行时拿到初始令牌：

```ham3
initial: World(Closed)
```

可以用 `|>` 将初始令牌传递给一系列操作，形成状态机的执行流程：

```ham3
doorProg: World(Closed) -> World(Closed)
doorProg = d => d |> ringBell |> open |> close
```

一个状态可能会转移到多种状态，比如 `tryOpen` 操作可能成功，也可能卡住：

```ham3
tryOpen: World(Closed) ->
         choice { Opened(World(Open)), Jammed(World(Closed)) }

tryOpenProg: World(Closed) -> World(Closed)
tryOpenProg = (d0) =>
  d0 |> tryOpen |> (
    (@Opened(d1)) => d1 |> close
    <| (@Jammed(d2)) => d2
  )
```

`tryOpenProg` 会根据 `tryOpen` 的结果选择不同的执行路径。但最终只会有一个令牌返回，不会复制令牌。

---

再来看看一个 ATM 机的例子：

```ham3
ATMState = choice { Ready, CardInserted, Session }

World: (s: ATMState) -> Type

PIN = newtype String
```

它的操作有：

```ham3
insertCard: World(Ready) -> World(CardInserted)

getPIN: World(CardInserted) ->
        { pin: PIN, next: World(CardInserted) }

checkPIN: PIN -> World(CardInserted) ->
          choice { Correct(World(Session)), Incorrect(World(CardInserted)) }

getAmount: World(Session) ->
           { amount: Nat, next: World(Session) }

dispense: Nat -> World(Session) -> World(Session)
```

`ejectCard` 要把有卡的状态送回 `Ready`。用 `HasCard(s)` 只允许有卡的状态：

```ham3
HasCard: (s: ATMState) -> Type
HasCard = @Ready => Void
       <| @CardInserted => Unit
       <| @Session => Unit

ejectCard: (s: ATMState, HasCard(s)) -> World(s) -> World(Ready)
```

其中 `@Ready` 对应的类型是 `Void`，表示没有卡的状态不允许调用 `ejectCard`；`@CardInserted` 和 `@Session` 对应的类型是 `Unit`，表示有卡的状态允许调用 `ejectCard`，但没有额外信息。

`atm` 从 `Ready` 开始，最后回到 `Ready`：

```ham3
atm: World(Ready) -> World(Ready)
atm = (d0) =>
  let { d1 = insertCard(d0) } in
  let @{ pin, next @ d2 } = getPIN(d1) in
  d2 |> checkPIN(pin) |> (
    (@Correct(d3)) =>
      let @{ amount, next @ d4 } = getAmount(d3) in
        d4 |> dispense(amount) |> ejectCard(Session, {})
    <| (@Incorrect(d3)) => d3 |> ejectCard(CardInserted, {})
  )
```

`atm` 是状态机，不是完整程序。完整程序的入口统一是 `World(Ready) -> World(Done)`；把 `atm` 接到入口上的写法见 0x0C。

可以发现，如果操作是多参函数，ham3 通常会将 `World(s)` 单独柯里化出来。

## 仿射规则

`World(s)` 是仿射的，这意味着每个令牌在程序中最多使用一次，不能复制或重复使用同一个 `World(s)` 令牌，只能将其传递给操作、丢弃令牌或绑定到新的名称。违反仿射规则会导致类型错误：

```ham3
bad: World(Closed) -> World(Closed)
bad = (d0) =>
  let { d1 = ringBell(d0) } in
  d0 |> open // 错误，重复使用令牌。d0 已经被用在 ringBell 中。
```

`<|` 分支里，一个令牌最多进一个分支，每个分支各拿一个令牌。`choice` 里的令牌也一样。

## 纯模型与运行时

`World` 是抽象的，运行时可以实现，纯模型也可以实现。以 Door 为例：

```ham3
PureWorld = (s: DoorState) => { log: List(String), state: s }

pureInitial: PureWorld(Closed) = { log = Nil, state = Closed }

pureOpen: PureWorld(Closed) -> PureWorld(Open)
pureOpen = (w) => { log = Cons("open", w.log), state = Open }
```

在测试时，可以用 `pureOpen` 来模拟开门操作，运行时实现再把令牌映射到系统调用、文件、网络：

```ham3
pureOpen(pureInitial) // { log = Cons("open", Nil), state = Open }
```

类型检查器只看到 `World`、`initial` 和操作的签名，不展开 `World` 的实现。仿射检查在编译期完成，运行时不需要检查令牌是否已使用。
