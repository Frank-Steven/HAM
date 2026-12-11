#!/usr/bin/env bash
# fixpoint 流水线：hamc₁ 组装与对拍
#   阶段A：seed --eval driver.ham（{...} 全提取导入由 seed 展开），driver 读
#          /tmp/hamc1_input.ham（内容为 {...} = import ("./driver.ham") 转发行）自编译
#   阶段B：clang 链接 libc 得 hamc₁（build/hamc1）——无 runtime.c 垫片，
#           全部 ham_* 调用翻转 runtime.ham 的 HAM 实现（compile 自动并入）
#   阶段C：hamc₁ 编译小程序，与参照物（seed --eval 同源码编译）对拍
#   阶段D：hamc₁ 编译自身源码 → fixpoint 对拍闭合
# 用法: fixpoint.sh [hamc 路径]（默认 ../HAM compiler/build/hamc）
set -u
cd "$(dirname "$0")"
HAMC="${1:-../HAM compiler/build/hamc}"
mkdir -p build
fail=0

# ---- 阶段A：seed 自编译（85KB 源，需数十秒）----
echo '{...} = import ("./driver.ham")' > /tmp/hamc1_input.ham
"$HAMC" driver.ham --eval > /dev/null 2>&1
if [ ! -f /tmp/hamc1_out.ll ]; then
  echo "FAIL: seed 自编译未产出 /tmp/hamc1_out.ll"
  exit 1
fi
# 只统计指令行里的 ERROR 注释；编译器自身的错误消息字符串（unnamed_addr 数据行）不算
nerr=$(grep -v "unnamed_addr" /tmp/hamc1_out.ll | grep -c "; ERROR" || true)
if [ "$nerr" -ne 0 ]; then
  echo "FAIL: 自编译 IR 含 $nerr 个 ERROR 标记"
  grep "; ERROR" /tmp/hamc1_out.ll
  exit 1
fi
cp /tmp/hamc1_out.ll /tmp/hamc1_seed_out.ll
echo "A: seed 自编译完成（0 ERROR）"

# ---- 阶段B：组装 hamc₁ ----
# hamc₁ 运行的递归深度与源码规模成正比（词法逐字符递归结合 O0 帧大），
# 需要大栈；macOS 与 Linux 的链接器标志不同
case "$(uname -s)" in
  Darwin) STACKFLAG="-Wl,-stack_size,0x20000000" ;;
  *)      STACKFLAG="-Wl,-zstack-size=536870912" ;;
esac
err=$(clang -Wno-override-module "$STACKFLAG" /tmp/hamc1_out.ll -o build/hamc1 2>&1)
if [ $? -ne 0 ]; then
  echo "FAIL: hamc₁ 链接失败"
  echo "$err"
  exit 1
fi
echo "B: hamc₁ 组装完成"

# ---- 阶段C：小程序对拍 ----
# 结构化比较：去注释/空行，@ 全局名按出现顺序重编号
# （seed 与 hamc 自描述发射器的全局编号策略不同，语义等价即可）
norm_ir() {
  awk '
    /^[[:space:]]*;/ { next }
    /^[[:space:]]*$/ { next }
    {
      line = $0; out = ""
      while (match(line, /@\.[A-Za-z0-9_.]+/)) {
        tok = substr(line, RSTART, RLENGTH)
        if (!(tok in seen)) { n++; seen[tok] = "@G" n }
        out = out substr(line, 1, RSTART - 1) seen[tok]
        line = substr(line, RSTART + RLENGTH)
      }
      print out line
    }' "$1"
}
cat > /tmp/hamc1_input.ham <<'EOF'
{ os } = import("os")
main = os.output("hello from hamc1")
EOF
./build/hamc1
# 参照物与 hamc₁ 走同一条翻转路径：seed --eval 运行编译器的 compile(src)
# （seed 自身 --emit 的 C++ codegen 走 legacy shim 路径，与翻转产物不可文本对拍）
cat > build/ref_tail.ham <<'EOF'
{...} = import ("../compiler.ham")
{ os } = import ("os")
src = "{ os } = import(\"os\")\nmain = os.output(\"hello from hamc1\")\n"
main = os.writeFile("/tmp/hamc1_ref.ll", compile(src, "main"))
EOF
"$HAMC" build/ref_tail.ham --eval > /dev/null 2>&1
if ! diff -q <(norm_ir /tmp/hamc1_ref.ll) <(norm_ir /tmp/hamc1_out.ll) > /dev/null; then
  echo "FAIL: hamc₁ 小程序输出与参照物不一致"
  diff <(norm_ir /tmp/hamc1_ref.ll) <(norm_ir /tmp/hamc1_out.ll) | head -20
  fail=1
else
  echo "C: 小程序对拍一致"
fi

# ---- 阶段D：fixpoint——hamc₁ 编译自身，与 seed 产出对拍 ----
echo '{...} = import ("./driver.ham")' > /tmp/hamc1_input.ham
./build/hamc1
cp /tmp/hamc1_out.ll /tmp/hamc2_out.ll
if ! diff -q /tmp/hamc2_out.ll /tmp/hamc1_seed_out.ll > /dev/null; then
  echo "FAIL: hamc₁ 自编译输出与 seed 自编译输出不一致（fixpoint 未闭合）"
  diff /tmp/hamc1_seed_out.ll /tmp/hamc2_out.ll | head -20
  fail=1
else
  echo "D: fixpoint 闭合——hamc₁ 与 seed 自编译输出一致"
fi

exit $fail
