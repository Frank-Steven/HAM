#pragma once

#include <string>
#include <utility>
#include <vector>

namespace ham {

// 文本 LLVM IR 的类型标签
enum class IrTy { I64, I1, Double, I8, Ptr };

const char* irTyName(IrTy ty);

// 符号值：编译期未知、运行时才有的 SSA 引用
struct IrRef {
  std::string name; // %N 或 @global
  IrTy ty;
};

// 文本 LLVM IR 构造器：管理函数上下文栈、基本块、全局常量与声明。
// 编译函数体时压入新上下文，指令始终写入栈顶函数，支持嵌套编译。
class IrBuilder {
public:
  IrBuilder(); // 自动创建 main 上下文

  std::string fresh();                             // 新的 SSA 名 %N（函数内唯一）
  std::string freshLabel(const std::string& hint); // 新的块标签（函数内唯一）
  const std::string& curLabel() const;
  bool curTerminated() const;

  void emit(const std::string& line);          // 当前块追加一条指令
  std::string emitValue(const std::string& rhs); // "%N = rhs"，返回 %N

  void beginBlock(const std::string& label);
  void br(const std::string& label);

  // 函数级操作
  void beginFunction(const std::string& name,
                     std::vector<std::pair<IrTy, std::string>> params);
  void ret(IrTy ty, const std::string& value); // 终止当前块
  void endFunction(IrTy retTy);

  std::string addGlobalString(const std::string& s); // 返回 @.str.N

  void needPrintf();
  void needScanf();    // 字符串输入（scanf %255[^\n]）
  void needScanfInt(); // 整数输入（scanf %lld）
  void needRand();

  // 组装完整 module：声明、全局、函数（main 最后）
  std::string build();

private:
  struct Block {
    std::string label;
    std::vector<std::string> lines;
    bool terminated = false;
  };
  struct FuncCtx {
    std::string name;
    std::vector<std::pair<IrTy, std::string>> params; // (类型, SSA 名)
    IrTy retTy = IrTy::I64;
    std::vector<Block> blocks;
    int counter = 0;
    int labelCounter = 0;
    bool isMain = false;
  };

  FuncCtx& cur();
  const FuncCtx& cur() const;
  void ensureScanfDecl();

  std::vector<std::string> decls_;
  std::vector<std::string> globals_;
  std::vector<FuncCtx> funcs_;
  std::vector<std::size_t> ctxStack_;
  bool hasPrintf_ = false;
  bool hasScanf_ = false;
  bool hasScanfInt_ = false;
  bool hasRand_ = false;
};

} // namespace ham
