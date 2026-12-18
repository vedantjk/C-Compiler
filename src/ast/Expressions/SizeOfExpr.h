#pragma once
#include "../../types/types.h"
#include "Expressions.h"

namespace cc::ast
{

class SizeOfExpr : public Expression
{
  public:
    std::shared_ptr<types::Type> type;
    std::unique_ptr<Expression> expr;

    SizeOfExpr(int line, int col, std::shared_ptr<types::Type> type = nullptr,
               std::unique_ptr<Expression> expr = nullptr)
        : Expression(NodeKind::SizeOfExpr, line, col), type(std::move(type)), expr(std::move(expr))
    {
    }

    static bool classof(NodeKind k) { return k == NodeKind::SizeOfExpr; }

    void print(std::ostream &out, int tab) const override
    {
        out << "sizeof(";
        if (type)
            out << type->toString();
        if (expr)
            expr->print(out, tab);
        out << ")";
    }
};

} // namespace cc::ast
