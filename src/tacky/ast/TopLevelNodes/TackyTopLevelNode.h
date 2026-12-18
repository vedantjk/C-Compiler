#pragma once
#include "../ASTNodes/TackyASTNode.h"

namespace cc::tacky
{

class TackyTopLevelNode : public TackyASTNode
{
  public:
    TackyTopLevelNode(TackyNodeKind k, const int line_, const int col_)
        : TackyASTNode(k, line_, col_) {};
};

} // namespace cc::tacky
