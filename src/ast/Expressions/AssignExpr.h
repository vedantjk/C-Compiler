#pragma once

#include "Expressions.h"
#include <iostream>

namespace cc::ast
{
class AssignExpr : public Expression
{
  public:
    std::unique_ptr<Expression> lhs, rhs;
    std::string op;
    // For a compound assignment whose operation is performed in a wider type than
    // the lhs (the character types, which promote to int): the type the op runs in.
    // Null for plain `=` and for compound ops done directly at the lhs width.
    std::shared_ptr<types::Type> computeType;

    AssignExpr(std::unique_ptr<Expression> lhs, std::unique_ptr<Expression> rhs, std::string op,
               int line, int col)
        : Expression(NodeKind::AssignExpr, line, col), lhs(std::move(lhs)), rhs(std::move(rhs)),
          op(op) {};

    static bool classof(NodeKind k) { return k == NodeKind::AssignExpr; }

    void print(std::ostream &out, int tab) const override
    {
        lhs->print(out, tab);
        out << " " << op << " (";
        rhs->print(out, tab);
        out << ")";
    }
};

} // namespace cc::ast
