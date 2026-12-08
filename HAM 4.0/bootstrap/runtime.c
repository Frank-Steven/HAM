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
  HamValue *slots;     // HamValue[nslots]
  HamString **keys;    // HamString*[nslots]，可为 NULL（编译期键表路径不填）
} HamComb;

// 闭包：代码指针 + 捕获环境（捕获值装箱为 HamValue 数组）
typedef struct {
  void *fn;
  HamArray *env;
} HamClosure;

typedef HamValue (*HamFn1)(HamArray *, HamValue);
typedef HamValue (*HamFn2)(HamArray *, HamValue, HamValue);

// eval 全函数语义的前置声明：定义域外一律返回 {}（tag 0），不 trap
static HamValue emptyVal(void);
HamValue ham_force(HamValue v);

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

// 取字节（种子期 ASCII 子集）；越界按 eval 语义返回 {}（词法器扫描器依赖此终止）
HamValue ham_str_at(const HamString *s, long long i) {
  if (i < 0 || i >= s->len) return emptyVal();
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
  for (long long i = 0; i < a->len; i++) r->slots[i] = f(c->env, ham_force(a->slots[i]));
  return r;
}

// 谓词结果为 Bool（tag 4）payload 非 0 时保留；收缩 len（多余槽位泄漏）
HamArray *ham_array_filter(const HamArray *a, const HamClosure *c) {
  HamFn1 f = (HamFn1)c->fn;
  HamArray *r = ham_array_new(a->len);
  long long n = 0;
  for (long long i = 0; i < a->len; i++) {
    HamValue v = ham_force(a->slots[i]);
    HamValue p = f(c->env, v);
    if (p.tag == 4 && p.payload) r->slots[n++] = v;
  }
  r->len = n;
  return r;
}

HamValue ham_array_fold(const HamArray *a, HamValue init, const HamClosure *c) {
  HamFn2 f = (HamFn2)c->fn;
  HamValue acc = init;
  for (long long i = 0; i < a->len; i++) acc = f(c->env, acc, ham_force(a->slots[i]));
  return acc;
}

HamComb *ham_comb_new(long long nslots) {
  if (nslots < 0) ham_trap("组合槽位数为负");
  HamComb *c = malloc(sizeof(HamComb));
  c->nslots = nslots;
  c->slots = malloc((size_t)(nslots > 0 ? nslots : 1) * sizeof(HamValue));
  c->keys = NULL;
  return c;
}

// 带运行时键表的构造：动态投影（ham_comb_proj）依赖键名字符串表
HamComb *ham_comb_newk(long long nslots, HamString **keys) {
  HamComb *c = ham_comb_new(nslots);
  c->keys = keys;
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

// ---- 动态分派（编译期类型未知的装箱值操作回退；bootstrap 正确性优先）----

// 装箱值转 HamString：String 直出，Char/Int/Float/Bool 转换，其余 trap
HamString *ham_str_of(HamValue v) {
  v = ham_force(v);
  switch (v.tag) {
  case 5: return (HamString *)(size_t)v.payload;
  case 3: return ham_char_to_str(v.payload);
  case 1: return ham_int_to_str(v.payload);
  case 2: {
    double d;
    memcpy(&d, &v.payload, sizeof d);
    return ham_double_to_str(d);
  }
  case 4: {
    const char *s = v.payload ? "true" : "false";
    long long n = (long long)strlen(s);
    HamString *r = malloc(sizeof(HamString));
    r->len = n;
    r->bytes = malloc((size_t)n + 1);
    memcpy(r->bytes, s, (size_t)n + 1);
    return r;
  }
  default: ham_trap("str_of: 非字符串标量");
  }
  return NULL; // 不可达
}

// 运行时组合投影：按键名字符串线性查表（种子期正确性优先）；
// 非组合/无键表/键不存在均按 eval 语义返回 {}
HamValue ham_comb_proj(HamValue hv, const HamString *key) {
  hv = ham_force(hv);
  if (hv.tag != 7) return emptyVal();
  HamComb *c = (HamComb *)(size_t)hv.payload;
  if (!c->keys) return emptyVal();
  for (long long i = 0; i < c->nslots; i++)
    if (ham_str_eq(c->keys[i], key)) return ham_force(c->slots[i]);
  return emptyVal();
}

// 统一下标：数组（槽位 force 后返回）或字符串（字符）；定义域外返回 {}
HamValue ham_at(HamValue hv, HamValue iv) {
  hv = ham_force(hv);
  iv = ham_force(iv);
  if (iv.tag != 1) return emptyVal();
  if (hv.tag == 6) {
    HamArray *a = (HamArray *)(size_t)hv.payload;
    if (iv.payload < 0 || iv.payload >= a->len) return emptyVal();
    return ham_force(a->slots[iv.payload]);
  }
  if (hv.tag == 5) return ham_str_at((HamString *)(size_t)hv.payload, iv.payload);
  return emptyVal();
}

// 统一长度：数组或字符串；其余（组合/{} 等）按 eval 语义返回 {}
HamValue ham_len(HamValue hv) {
  hv = ham_force(hv);
  if (hv.tag == 6) {
    HamValue r = {1, ((HamArray *)(size_t)hv.payload)->len};
    return r;
  }
  if (hv.tag == 5) {
    HamValue r = {1, ((HamString *)(size_t)hv.payload)->len};
    return r;
  }
  return emptyVal();
}

static int ham_is_int_like(HamValue v) { return v.tag == 1 || v.tag == 3 || v.tag == 4; }

static double ham_as_double(HamValue v) {
  if (v.tag == 2) {
    double d;
    memcpy(&d, &v.payload, sizeof d);
    return d;
  }
  return (double)v.payload;
}

// 动态算术：op 0+ 1- 2* 3/ 4%；任一 Float 按浮点；
// 整数除不尽按 HAM 语义得 Float（与 seed eval 一致）；
// "+" 对字符串/字符按 eval 语义拼接；定义域外（{}、组合等）返回 {}
HamValue ham_arith(int op, HamValue a, HamValue b) {
  a = ham_force(a);
  b = ham_force(b);
  if (op == 0 && (a.tag == 5 || a.tag == 3) && (b.tag == 5 || b.tag == 3)) {
    HamString *sa = a.tag == 5 ? (HamString *)(size_t)a.payload : ham_char_to_str(a.payload);
    HamString *sb = b.tag == 5 ? (HamString *)(size_t)b.payload : ham_char_to_str(b.payload);
    HamValue r = {5, (long long)(size_t)ham_str_concat(sa, sb)};
    return r;
  }
  // 数组 + 数组 = 拼接（装箱未知形状的回退路径；eval 语义同 emit 的 arrayConcatV）
  if (op == 0 && a.tag == 6 && b.tag == 6) {
    HamValue r = {6, (long long)(size_t)ham_array_concat((HamArray *)(size_t)a.payload,
                                                         (HamArray *)(size_t)b.payload)};
    return r;
  }
  if (a.tag == 2 || b.tag == 2) {
    if (!(a.tag == 2 || ham_is_int_like(a)) || !(b.tag == 2 || ham_is_int_like(b)))
      return emptyVal(); // Float 与非数值：定义域外
    double x = ham_as_double(a), y = ham_as_double(b), z = 0.0;
    switch (op) {
    case 0: z = x + y; break;
    case 1: z = x - y; break;
    case 2: z = x * y; break;
    case 3: z = x / y; break;
    default: return emptyVal(); // 浮点取余：定义域外
    }
    HamValue r = {2, 0};
    memcpy(&r.payload, &z, sizeof z);
    return r;
  }
  if (!ham_is_int_like(a) || !ham_is_int_like(b)) return emptyVal();
  long long x = a.payload, y = b.payload;
  HamValue r = {1, 0};
  switch (op) {
  case 0: r.payload = x + y; return r;
  case 1: r.payload = x - y; return r;
  case 2: r.payload = x * y; return r;
  case 3:
    if (y == 0) return emptyVal(); // 除以零：定义域外
    if (x % y == 0) {
      r.payload = x / y;
      return r;
    }
    {
      double z = (double)x / (double)y;
      HamValue f = {2, 0};
      memcpy(&f.payload, &z, sizeof z);
      return f;
    }
  default:
    if (y == 0) return emptyVal();
    r.payload = x % y;
    return r;
  }
}

// 动态比较：op 0< 1> 2<= 3>= 4== 5!=；数值域互比，字符串走 ham_str_eq（仅等值），
// 组合/数组/闭包按指针同一性（浅比较，种子期语义近似）；
// 跨域/不支持序比较按 eval 语义返回 {}（falsy）
HamValue ham_cmp(int op, HamValue a, HamValue b) {
  a = ham_force(a);
  b = ham_force(b);
  if (a.tag == 0 || b.tag == 0) return emptyVal(); // {} 参与比较得 {}
  long long res = 0;
  if (a.tag == 5 && b.tag == 5) {
    int eq = ham_str_eq((HamString *)(size_t)a.payload, (HamString *)(size_t)b.payload);
    if (op == 4) res = eq;
    else if (op == 5) res = !eq;
    else return emptyVal(); // 字符串序比较：定义域外
    HamValue r0 = {4, res};
    return r0;
  }
  if ((a.tag == 2 || ham_is_int_like(a)) && (b.tag == 2 || ham_is_int_like(b))) {
    if (a.tag == 2 || b.tag == 2) {
      double x = ham_as_double(a), y = ham_as_double(b);
      switch (op) {
      case 0: res = x < y; break;
      case 1: res = x > y; break;
      case 2: res = x <= y; break;
      case 3: res = x >= y; break;
      case 4: res = x == y; break;
      default: res = x != y; break;
      }
    } else {
      long long x = a.payload, y = b.payload;
      switch (op) {
      case 0: res = x < y; break;
      case 1: res = x > y; break;
      case 2: res = x <= y; break;
      case 3: res = x >= y; break;
      case 4: res = x == y; break;
      default: res = x != y; break;
      }
    }
    HamValue r1 = {4, res};
    return r1;
  }
  if (op == 4 || op == 5) {
    // 同 tag 指针同一性等值；跨类型得 {}（eval 语义）
    if (a.tag != b.tag) return emptyVal();
    res = (a.payload == b.payload);
    if (op == 5) res = !res;
    HamValue r2 = {4, res};
    return r2;
  }
  return emptyVal();
}

// code：字符转整数；非字符按 eval 语义返回 {}
HamValue ham_code(HamValue hv) {
  hv = ham_force(hv);
  if (hv.tag != 3) return emptyVal();
  HamValue r = {1, hv.payload};
  return r;
}

// 数组下标（含 force）：越界按 eval 语义返回 {}（parser 的 tokAt 依赖 {} 哨兵终止）
HamValue ham_arr_at(const HamArray *a, long long i) {
  if (i < 0 || i >= a->len) return emptyVal();
  return ham_force(a->slots[i]);
}

// 动态 Array.modify：装箱数组 + 装箱下标；定义域外（非数组/非整数下标/越界）返回 {}
HamValue ham_dyn_modify(HamValue hv, HamValue iv, HamValue v) {
  hv = ham_force(hv);
  iv = ham_force(iv);
  if (hv.tag != 6 || iv.tag != 1) return emptyVal();
  HamArray *a = (HamArray *)(size_t)hv.payload;
  if (iv.payload < 0 || iv.payload >= a->len) return emptyVal();
  HamValue r = {6, (long long)(size_t)ham_array_modify(a, iv.payload, v)};
  return r;
}

// 高阶内建的动态入口：装箱数组分派
HamArray *ham_dyn_map(HamValue hv, HamClosure *c) {
  hv = ham_force(hv);
  if (hv.tag != 6) ham_trap("Array.map 需要数组与函数");
  return ham_array_map((HamArray *)(size_t)hv.payload, c);
}

HamArray *ham_dyn_filter(HamValue hv, HamClosure *c) {
  hv = ham_force(hv);
  if (hv.tag != 6) ham_trap("Array.filter 需要数组与函数");
  return ham_array_filter((HamArray *)(size_t)hv.payload, c);
}

HamValue ham_dyn_fold(HamValue hv, HamValue init, HamClosure *c) {
  hv = ham_force(hv);
  if (hv.tag != 6) ham_trap("Array.fold 需要数组与函数");
  return ham_array_fold((HamArray *)(size_t)hv.payload, init, c);
}

// 运行时组合覆写（<|）：rhs 同名键覆写 lhs，rhs 新键追加；需两侧键表；
// 非组合/缺键表按 eval 语义返回 {}
HamValue ham_comb_override(HamValue a, HamValue b) {
  a = ham_force(a);
  b = ham_force(b);
  if (a.tag != 7 || b.tag != 7) return emptyVal();
  HamComb *ca = (HamComb *)(size_t)a.payload;
  HamComb *cb = (HamComb *)(size_t)b.payload;
  if (!ca->keys || !cb->keys) return emptyVal();
  long long cap = ca->nslots + cb->nslots;
  HamString **keys = malloc((size_t)(cap > 0 ? cap : 1) * sizeof(HamString *));
  HamValue *slots = malloc((size_t)(cap > 0 ? cap : 1) * sizeof(HamValue));
  long long n = 0;
  for (long long i = 0; i < ca->nslots; i++) {
    long long j = 0;
    for (; j < cb->nslots; j++)
      if (ham_str_eq(ca->keys[i], cb->keys[j])) break;
    keys[n] = ca->keys[i];
    slots[n] = j < cb->nslots ? cb->slots[j] : ca->slots[i];
    n++;
  }
  for (long long j = 0; j < cb->nslots; j++) {
    long long i = 0;
    for (; i < ca->nslots; i++)
      if (ham_str_eq(cb->keys[j], ca->keys[i])) break;
    if (i >= ca->nslots) {
      keys[n] = cb->keys[j];
      slots[n] = cb->slots[j];
      n++;
    }
  }
  HamComb *r = malloc(sizeof(HamComb));
  r->nslots = n;
  r->slots = slots;
  r->keys = keys;
  HamValue v = {7, (long long)(size_t)r};
  return v;
}
