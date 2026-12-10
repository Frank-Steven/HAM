#!/usr/bin/env bash
# golden/runout 重生成：编译器模块（lexer/parser/cat~eval）变动后必须执行，
# 再跑 test.sh 与 fixpoint.sh（见 README.md 的验证协议）
# 用法: regen.sh [hamc 路径]（默认 ../HAM compiler/build/hamc）
set -u
cd "$(dirname "$0")"
HAMC="${1:-../HAM compiler/build/hamc}"
MODULES="lexer.ham parser.ham cat.ham state.ham box.ham env.ham array.ham instr.ham call.ham eval.ham"

fail=0
for tail in tests/*.tail.ham; do
  name=$(basename "$tail" .tail.ham)
  tmp=$(mktemp /tmp/ham_regen_XXXXXX.ham)
  cat $MODULES "$tail" > "$tmp"
  if ! "$HAMC" "$tmp" --eval > "tests/$name.golden" 2>/dev/null; then
    echo "REGEN-FAIL(golden): $name"
    fail=1
  fi
  rm -f "$tmp"
  # 有 runout 的用例：重新链接产物并运行对拍输出
  if [ -f "tests/$name.runout" ]; then
    ll="/tmp/ham_boot_$name.ll"
    bindir=$(mktemp -d)
    if ! clang -Wno-override-module "$ll" -o "$bindir/a.out" 2>/dev/null; then
      echo "REGEN-FAIL(链接): $name"
      fail=1
    else
      # 与 test.sh 对拍同形归一化：命令替换剥尾部换行后由 printf 补恰好一个
      if [ -f "tests/$name.stdin" ]; then
        runout=$("$bindir/a.out" < "tests/$name.stdin")
      else
        runout=$("$bindir/a.out")
      fi
      printf '%s\n' "$runout" > "tests/$name.runout"
    fi
    rm -rf "$bindir"
  fi
done
[ "$fail" -eq 0 ] && echo "regen 完成（$(ls tests/*.tail.ham | wc -l | tr -d ' ') 项）"
exit $fail
