#!/usr/bin/env bash
# bootstrap 阶段一测试：库文件（lexer.ham 等）与 tests/*.tail.ham 拼接后跑 hamc --eval，diff golden
# 用法: test.sh [hamc 路径]（默认 ../HAM compiler/build/hamc）
set -u
cd "$(dirname "$0")"
HAMC="${1:-../HAM compiler/build/hamc}"

fail=0
for tail in tests/*.tail.ham; do
  name=$(basename "$tail" .tail.ham)
  golden="tests/$name.golden"
  tmp=$(mktemp /tmp/ham_bootstrap_XXXXXX.ham)
  cat lexer.ham "$tail" > "$tmp"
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
  echo "PASS: $name"
done
exit $fail
