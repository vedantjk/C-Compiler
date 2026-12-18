#pragma once

#include "../TopLevelNodes/StructDecl.h"
#include "../TopLevelNodes/VarDecl.h"
#include "./Statement.h"
#include <iostream>
#include <variant>
#include <vector>

namespace cc::ast
{

class DeclareStmt : public Statement
{
  public:
    std::variant<std::vector<std::unique_ptr<VarDecl>>, std::unique_ptr<StructDecl>> variables;

    DeclareStmt(
        int line_, int col_,
        std::variant<std::vector<std::unique_ptr<VarDecl>>, std::unique_ptr<StructDecl>> variables_)
        : Statement(NodeKind::DeclareStmt, line_, col_), variables(std::move(variables_))
    {
    }

    static bool classof(NodeKind k) { return k == NodeKind::DeclareStmt; }

    void print(std::ostream &out, int tab) const override
    {
        for (int i = 0; i < tab; i++)
        {
            out << "  ";
        }
        if (std::holds_alternative<std::vector<std::unique_ptr<VarDecl>>>(variables))
        {
            auto &val = std::get<std::vector<std::unique_ptr<VarDecl>>>(variables);
            for (size_t i = 0; i < val.size(); i++)
            {
                val[i]->print(out, tab + 1);
                if (i != val.size() - 1)
                    out << ",";
            }
            out << ";";
        }
        else
        {
            auto &val = std::get<std::unique_ptr<StructDecl>>(variables);
            val->print(out, tab + 1);
        }
    }
};

} // namespace cc::ast
