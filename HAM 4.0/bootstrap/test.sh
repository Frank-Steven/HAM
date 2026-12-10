#!/usr/bin/env bash
# bootstrap 回归测试：tests/*.tail.ham 自带 import("../compiler.ham") 声明，
# seed --eval 直接求值，diff golden；编译类用例再经 clang 链接产物对拍 runout
# 用法: test.sh [hamc 路径]（默认 ../HAM compiler/build/hamc）
set -u
cd "$(dirname "$0")"
HAMC="${1:-../HAM compiler/build/hamc}"

fail=0
for tail in tests/*.tail.ham; do
  name=$(basename "$tail" .tail.ham)
  golden="tests/$name.golden"
  out=$("$HAMC" "$tail" --eval 2>&1)
  code=$?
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
