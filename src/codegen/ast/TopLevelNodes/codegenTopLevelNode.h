#pragma once
#include "../ASTNodes/codegenASTNode.h"

namespace cc::codegen
{

class codegenTopLevelNode : public codegenASTNode
{
  public:
    codegenTopLevelNode(CodegenNodeKind k, const int line_, const int col_)
        : codegenASTNode(k, line_, col_) {};
};

} // namespace cc::codegen
