#pragma once

namespace cc::codegen
{

enum class CodegenNodeKind
{
    Program,
    Function,
    StaticVariable,
    StaticConstant,
};

class codegenASTNode
{
  public:
    const CodegenNodeKind kind;
    int line, column;

    codegenASTNode(CodegenNodeKind k, const int line_, const int column_)
        : kind(k), line(line_), column(column_) {};
    virtual ~codegenASTNode() = default;
    CodegenNodeKind getKind() const { return kind; }
};

} // namespace cc::codegen
