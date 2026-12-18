#pragma once
#include "../TopLevelNodes/codegenTopLevelNode.h"
#include "./codegenASTNode.h"
#include <memory>
#include <vector>

namespace cc::codegen
{

class codegenProgram : public codegenASTNode
{
  public:
    std::vector<std::unique_ptr<codegenTopLevelNode>> nodes;
    codegenProgram(const int line_, const int column_,
                   std::vector<std::unique_ptr<codegenTopLevelNode>> nodes_)
        : codegenASTNode(CodegenNodeKind::Program, line_, column_), nodes(std::move(nodes_)) {};
    static bool classof(CodegenNodeKind k) { return k == CodegenNodeKind::Program; }
};

} // namespace cc::codegen
