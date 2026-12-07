#!/usr/bin/env bash
# 单个测试用例的驱动脚本
# 用法: run_case.sh <hamc 路径> <eval|ast|tokens|ir|run|error> <用例.ham> <golden 文件>
#
# - eval/ast/tokens: 期望退出码为 0，stdout 与 golden 完全一致
# - ir:              发射的 IR 与 golden 完全一致，且 golden IR 能经 clang 链接、
#                    运行退出码为 0（允许随机性，不校验 stdout；可用 .stdin 喂输入）
# - error:           --eval 与 --emit=- 各跑一遍，至少一个非零退出，
#                    且某一模式的输出包含 golden 中的每一行（子串匹配）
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
  ir)
    tmpdir=$(mktemp -d)
    trap 'rm -rf "$tmpdir"' EXIT
    out=$("$HAMC" "$CASE" --emit="$tmpdir/a.ll" 2>&1)
    code=$?
    if [ "$code" -ne 0 ]; then
      echo "FAIL(退出码 $code): $CASE"
      echo "$out"
      exit 1
    fi
    if ! diff -u "$GOLDEN" "$tmpdir/a.ll"; then
      echo "FAIL(输出与 golden 不一致): $CASE"
      exit 1
    fi
    # golden 的 IR 也要能编译运行：clang 链接后执行，要求退出码为 0
    # （ir 用例允许含随机性，不校验 stdout；可用同名 .stdin 文件喂输入）
    err=$(clang -Wno-override-module "$tmpdir/a.ll" -o "$tmpdir/a.out" 2>&1)
    code=$?
    if [ "$code" -ne 0 ]; then
      echo "FAIL(golden IR 链接失败，退出码 $code): $CASE"
      echo "$err"
      exit 1
    fi
    stdin_file="${CASE%.ham}.stdin"
    if [ -f "$stdin_file" ]; then
      "$tmpdir/a.out" < "$stdin_file" > /dev/null
    else
      "$tmpdir/a.out" > /dev/null
    fi
    code=$?
    if [ "$code" -ne 0 ]; then
      echo "FAIL(golden IR 运行失败，退出码 $code): $CASE"
      exit 1
    fi
    ;;
  run)
    # 编译为可执行文件并运行，stdout 与 golden 一致；可用同名 .stdin 文件喂输入
    tmpdir=$(mktemp -d)
    trap 'rm -rf "$tmpdir"' EXIT
    err=$("$HAMC" "$CASE" --exe="$tmpdir/a.out" 2>&1)
    code=$?
    if [ "$code" -ne 0 ]; then
      echo "FAIL(编译失败，退出码 $code): $CASE"
      echo "$err"
      exit 1
    fi
    stdin_file="${CASE%.ham}.stdin"
    if [ -f "$stdin_file" ]; then
      out=$("$tmpdir/a.out" < "$stdin_file")
    else
      out=$("$tmpdir/a.out")
    fi
    if ! diff -u "$GOLDEN" <(printf '%s\n' "$out"); then
      echo "FAIL(运行输出与 golden 不一致): $CASE"
      exit 1
    fi
    ;;
  error)
    # 两种模式各跑一遍：至少一个非零退出，且期望内容出现在某一模式的输出中
    # （部分类型错误只在建图时发生；部分深度递归在 eval 下会栈溢出）
    out_eval=$("$HAMC" "$CASE" --eval 2>&1)
    code_eval=$?
    out_emit=$("$HAMC" "$CASE" --emit=- 2>&1)
    code_emit=$?
    if [ "$code_eval" -eq 0 ] && [ "$code_emit" -eq 0 ]; then
      echo "FAIL(本应报错却成功): $CASE"
      echo "$out_eval"
      exit 1
    fi
    while IFS= read -r line; do
      [ -z "$line" ] && continue
      if ! grep -qF "$line" <<<"$out_eval" && ! grep -qF "$line" <<<"$out_emit"; then
        echo "FAIL(错误信息不含期望内容): $CASE"
        echo "期望包含: $line"
        echo "实际输出(--eval): $out_eval"
        echo "实际输出(--emit): $out_emit"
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
