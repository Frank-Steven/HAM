#pragma once

#include <string>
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

// 文本 LLVM IR 构造器：管理基本块、全局常量与声明
class IrBuilder {
public:
  IrBuilder();

  std::string fresh();                             // 新的 SSA 名 %N
  std::string freshLabel(const std::string& hint); // 新的块标签
  const std::string& curLabel() const;
  bool curTerminated() const;

  void emit(const std::string& line);   // 当前块追加一条指令
  std::string emitValue(const std::string& rhs); // "%N = rhs"，返回 %N

  void beginBlock(const std::string& label);
  void br(const std::string& label);

  std::string addGlobalString(const std::string& s); // 返回 @.str.N

  void needPrintf();
  void needScanf();
  void needRand();

  // 组装完整 module：声明、全局、define i32 @main()
  std::string build();

private:
  struct Block {
    std::string label;
    std::vector<std::string> lines;
    bool terminated = false;
  };

  std::vector<std::string> decls_;
  std::vector<std::string> globals_;
  std::vector<Block> blocks_;
  int counter_ = 0;
  int labelCounter_ = 0;
  bool hasPrintf_ = false;
  bool hasScanf_ = false;
  bool hasRand_ = false;
};

} // namespace ham
