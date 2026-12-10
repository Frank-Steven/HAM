#!/usr/bin/env bash
# bootstrap 阶段一测试：库文件（lexer/parser/emit）与 tests/*.tail.ham 拼接后跑 hamc --eval，diff golden
# 用法: test.sh [hamc 路径]（默认 ../HAM compiler/build/hamc）
set -u
cd "$(dirname "$0")"
HAMC="${1:-../HAM compiler/build/hamc}"
MODULES="lexer.ham parser.ham cat.ham state.ham box.ham env.ham array.ham instr.ham call.ham eval.ham"

fail=0
for tail in tests/*.tail.ham; do
  name=$(basename "$tail" .tail.ham)
  golden="tests/$name.golden"
  tmp=$(mktemp /tmp/ham_bootstrap_XXXXXX.ham)
  cat $MODULES "$tail" > "$tmp"
  out=$("$HAMC" "$tmp" --eval 2>&1)
  code=$?
  rm -f "$tmp"
  if [ "$code" -ne 0 ]; then
    echo "FAIL(exit $code): $name"
    echo "$out"
    fail=1
    continue
  fi
  if ! diff -u "$golden" <(printf '%s\n' "$out"); then
    echo "FAIL(golden 不一致): $name"
    fail=1
    continue
  fi
  # 发射器用例：编译产物经 clang 链接运行，行为与 runout 一致
  if [ -f "tests/$name.runout" ]; then
    ll="/tmp/ham_boot_$name.ll"
    bindir=$(mktemp -d)
    err=$(clang -Wno-override-module "$ll" -o "$bindir/a.out" 2>&1)
    if [ $? -ne 0 ]; then
      echo "FAIL(产物 IR 链接失败): $name"
      echo "$err"
      rm -rf "$bindir"
      fail=1
      continue
    fi
    if [ -f "tests/$name.stdin" ]; then
      runout=$("$bindir/a.out" < "tests/$name.stdin")
    else
      runout=$("$bindir/a.out")
    fi
    rm -rf "$bindir"
    if ! diff -u "tests/$name.runout" <(printf '%s\n' "$runout"); then
      echo "FAIL(产物运行输出不一致): $name"
      fail=1
      continue
    fi
  fi
  echo "PASS: $name"
done
exit $fail
