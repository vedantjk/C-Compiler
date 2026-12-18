#pragma once

#include "../ASTNodes/ASTNode.h"

namespace cc::types
{
class Type;
} // namespace cc::types

namespace cc::ast
{

class Expression : public ASTNode
{
  public:
    std::shared_ptr<types::Type> resolvedType;
    bool isLvalue = false;

    Expression(NodeKind k, int line_, int col_) : ASTNode(k, line_, col_) {}
    virtual ~Expression() = default;

    static bool classof(NodeKind k)
    {
        return k >= NodeKind::_FirstExpr && k <= NodeKind::_LastExpr;
    }
};

} // namespace cc::ast
