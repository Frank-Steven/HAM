// HAM 4.0 bootstrap 运行时垫片
// 实现《0x04 HAM 4.0 运行时内存模型》的 shim ABI：emit 只依赖这些外部符号。
// 种子期策略：泄漏式分配（malloc 不 free），立即值槽位，无 thunk。

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- 统一值表示：{ i32 tag, i64 payload }，16 字节 ----

typedef struct {
  int tag;             // 0 Empty, 1 Int, 2 Float, 3 Char, 4 Bool,
                       // 5 String, 6 Array, 7 Comb, 8 Closure, 9 Thunk
  long long payload;   // 标量直接值（Float 为位模式），非标量为堆指针
} HamValue;

typedef struct {
  long long len;
  char *bytes;         // UTF-8，shim 补 \0 方便 printf
} HamString;

typedef struct {
  long long len;
  HamValue *slots;     // HamValue[len]
} HamArray;

typedef struct {
  long long nslots;
  HamValue *slots;     // HamValue[nslots]，键在编译期拆散为索引
} HamComb;

// 闭包：代码指针 + 捕获环境（捕获值装箱为 HamValue 数组）
typedef struct {
  void *fn;
  HamArray *env;
} HamClosure;

typedef HamValue (*HamFn1)(HamArray *, HamValue);
typedef HamValue (*HamFn2)(HamArray *, HamValue, HamValue);

HamClosure *ham_closure_new(void *fn, HamArray *env) {
  HamClosure *c = malloc(sizeof(HamClosure));
  c->fn = fn;
  c->env = env;
  return c;
}

// ---- 终止 ----

void ham_trap(const char *msg) {
  fprintf(stderr, "ham trap: %s\n", msg);
  abort();
}

// ---- 字符串 ----

HamString *ham_str_concat(const HamString *a, const HamString *b) {
  HamString *r = malloc(sizeof(HamString));
  r->len = a->len + b->len;
  r->bytes = malloc((size_t)r->len + 1);
  memcpy(r->bytes, a->bytes, (size_t)a->len);
  memcpy(r->bytes + a->len, b->bytes, (size_t)b->len + 1); // 含 b 的 \0
  return r;
}

// 边界检查后取字节（种子期 ASCII 子集）
HamValue ham_str_at(const HamString *s, long long i) {
  if (i < 0 || i >= s->len) ham_trap("字符串下标越界");
  HamValue v = {3, (unsigned char)s->bytes[i]};
  return v;
}

int ham_str_eq(const HamString *a, const HamString *b) {
  return a->len == b->len && memcmp(a->bytes, b->bytes, (size_t)a->len) == 0;
}

HamString *ham_int_to_str(long long x) {
  char buf[24];
  int n = snprintf(buf, sizeof buf, "%lld", x);
  HamString *r = malloc(sizeof(HamString));
  r->len = n;
  r->bytes = malloc((size_t)n + 1);
  memcpy(r->bytes, buf, (size_t)n + 1);
  return r;
}

// 与 seed 的 fmtDouble 同规则：%g
HamString *ham_double_to_str(double x) {
  char buf[32];
  int n = snprintf(buf, sizeof buf, "%g", x);
  HamString *r = malloc(sizeof(HamString));
  r->len = n;
  r->bytes = malloc((size_t)n + 1);
  memcpy(r->bytes, buf, (size_t)n + 1);
  return r;
}

HamString *ham_char_to_str(long long c) {
  HamString *r = malloc(sizeof(HamString));
  r->len = 1;
  r->bytes = malloc(2);
  r->bytes[0] = (char)c;
  r->bytes[1] = '\0';
  return r;
}

// ---- 数组 / 组合 ----

HamArray *ham_array_new(long long len) {
  if (len < 0) ham_trap("数组长度为负");
  HamArray *a = malloc(sizeof(HamArray));
  a->len = len;
  a->slots = malloc((size_t)(len > 0 ? len : 1) * sizeof(HamValue));
  return a;
}

HamArray *ham_array_concat(const HamArray *a, const HamArray *b) {
  HamArray *r = ham_array_new(a->len + b->len);
  memcpy(r->slots, a->slots, (size_t)a->len * sizeof(HamValue));
  memcpy(r->slots + a->len, b->slots, (size_t)b->len * sizeof(HamValue));
  return r;
}

HamArray *ham_array_modify(const HamArray *a, long long i, HamValue v) {
  if (i < 0 || i >= a->len) ham_trap("Array.modify 下标越界");
  HamArray *r = ham_array_new(a->len);
  memcpy(r->slots, a->slots, (size_t)a->len * sizeof(HamValue));
  r->slots[i] = v;
  return r;
}

// ---- 惰性 thunk（0x04 §0x03）：state 0 未求值 / 1 求值中 / 2 已求值 ----

typedef struct {
  void *fn;            // HamValue (*)(HamArray *env)
  HamArray *env;
  HamValue result;
  int state;
} HamThunk;

typedef HamValue (*HamFn0)(HamArray *);

HamThunk *ham_thunk_new(void *fn, HamArray *env) {
  HamThunk *t = malloc(sizeof(HamThunk));
  t->fn = fn;
  t->env = env;
  t->result = (HamValue){0, 0};
  t->state = 0;
  return t;
}

// force：记忆化；state 1 说明自引用循环，trap
HamValue ham_thunk_force(HamThunk *t) {
  if (t->state == 2) return t->result;
  if (t->state == 1) ham_trap("无限循环：thunk 自引用");
  HamFn0 f = (HamFn0)t->fn;
  t->state = 1;
  t->result = f(t->env);
  t->state = 2;
  return t->result;
}

// 统一 force 入口：thunk 求值并记忆化，其余值原样返回（槽位格式统一的关键）
HamValue ham_force(HamValue v) {
  if (v.tag == 9) return ham_thunk_force((HamThunk *)(size_t)v.payload);
  return v;
}

// 高阶内建：闭包按 boxed 约定回调（fn(env, elem) / fn(env, acc, elem)）

HamArray *ham_array_map(const HamArray *a, const HamClosure *c) {
  HamFn1 f = (HamFn1)c->fn;
  HamArray *r = ham_array_new(a->len);
  for (long long i = 0; i < a->len; i++) r->slots[i] = f(c->env, a->slots[i]);
  return r;
}

// 谓词结果为 Bool（tag 4）payload 非 0 时保留；收缩 len（多余槽位泄漏）
HamArray *ham_array_filter(const HamArray *a, const HamClosure *c) {
  HamFn1 f = (HamFn1)c->fn;
  HamArray *r = ham_array_new(a->len);
  long long n = 0;
  for (long long i = 0; i < a->len; i++) {
    HamValue p = f(c->env, a->slots[i]);
    if (p.tag == 4 && p.payload) r->slots[n++] = a->slots[i];
  }
  r->len = n;
  return r;
}

HamValue ham_array_fold(const HamArray *a, HamValue init, const HamClosure *c) {
  HamFn2 f = (HamFn2)c->fn;
  HamValue acc = init;
  for (long long i = 0; i < a->len; i++) acc = f(c->env, acc, a->slots[i]);
  return acc;
}

HamComb *ham_comb_new(long long nslots) {
  if (nslots < 0) ham_trap("组合槽位数为负");
  HamComb *c = malloc(sizeof(HamComb));
  c->nslots = nslots;
  c->slots = malloc((size_t)(nslots > 0 ? nslots : 1) * sizeof(HamValue));
  return c;
}

// ---- 神谕 ----

// 按 tag 分派打印（Bool 与 emit 的 %d 路径一致，打印整数）；thunk 先 force
void ham_os_output(HamValue v) {
  v = ham_force(v);
  switch (v.tag) {
  case 1: printf("%lld", v.payload); break;
  case 2: {
    double d;
    memcpy(&d, &v.payload, sizeof d);
    printf("%f", d);
    break;
  }
  case 3: printf("%c", (char)v.payload); break;
  case 4: printf("%lld", v.payload); break;
  case 5: printf("%s", ((HamString *)(size_t)v.payload)->bytes); break;
  default: break;
  }
}

static HamValue emptyVal(void) {
  HamValue v = {0, 0};
  return v;
}

// fgets 读一行，去掉尾部换行
HamValue ham_os_input(void) {
  char buf[4096];
  if (!fgets(buf, sizeof buf, stdin)) return emptyVal();
  size_t n = strlen(buf);
  if (n > 0 && buf[n - 1] == '\n') buf[--n] = '\0';
  HamString *r = malloc(sizeof(HamString));
  r->len = (long long)n;
  r->bytes = malloc(n + 1);
  memcpy(r->bytes, buf, n + 1);
  HamValue v = {5, (long long)(size_t)r};
  return v;
}

HamValue ham_os_random(void) {
  HamValue v = {1, (long long)rand()};
  return v;
}

// 读取失败得 {}（Empty）
HamValue ham_os_read_file(const HamString *path) {
  FILE *f = fopen(path->bytes, "rb");
  if (!f) return emptyVal();
  if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return emptyVal(); }
  long n = ftell(f);
  if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return emptyVal(); }
  HamString *r = malloc(sizeof(HamString));
  r->len = n;
  r->bytes = malloc((size_t)n + 1);
  size_t got = fread(r->bytes, 1, (size_t)n, f);
  fclose(f);
  if (got != (size_t)n) { free(r->bytes); free(r); return emptyVal(); }
  r->bytes[n] = '\0';
  HamValue v = {5, (long long)(size_t)r};
  return v;
}

HamValue ham_os_write_file(const HamString *path, const HamString *content) {
  FILE *f = fopen(path->bytes, "wb");
  if (!f) return emptyVal();
  fwrite(content->bytes, 1, (size_t)content->len, f);
  fclose(f);
  return emptyVal();
}
