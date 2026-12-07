#!/usr/bin/env bash
# 单个测试用例的驱动脚本
# 用法: run_case.sh <hamc 路径> <eval|ast|tokens|error> <用例.ham> <golden 文件>
#
# - eval/ast/tokens: 期望退出码为 0，stdout 与 golden 完全一致
# - error:           期望退出码非 0，stderr 包含 golden 中的每一行（子串匹配）
set -u

HAMC="$1"; MODE="$2"; CASE="$3"; GOLDEN="$4"

case "$MODE" in
  eval|ast|tokens)
    out=$("$HAMC" "$CASE" "--$MODE" 2>&1)
    code=$?
    if [ "$code" -ne 0 ]; then
      echo "FAIL(退出码 $code): $CASE"
      echo "$out"
      exit 1
    fi
    if ! diff -u "$GOLDEN" <(printf '%s\n' "$out"); then
      echo "FAIL(输出与 golden 不一致): $CASE"
      exit 1
    fi
    ;;
  error)
    out=$("$HAMC" "$CASE" --eval 2>&1)
    code=$?
    if [ "$code" -eq 0 ]; then
      echo "FAIL(本应报错却成功): $CASE"
      echo "$out"
      exit 1
    fi
    while IFS= read -r line; do
      [ -z "$line" ] && continue
      if ! grep -qF "$line" <<<"$out"; then
        echo "FAIL(错误信息不含期望内容): $CASE"
        echo "期望包含: $line"
        echo "实际输出: $out"
        exit 1
      fi
    done < "$GOLDEN"
    ;;
  *)
    echo "unknown mode: $MODE" >&2
    exit 2
    ;;
esac

echo "PASS: $CASE"
