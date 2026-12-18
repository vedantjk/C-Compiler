#pragma once

#include "../../types/types.h"
#include "../Expressions/Expressions.h"
#include "../StorageClass.h"
#include "./TopLevelNode.h"
#include <iostream>
#include <memory>
#include <optional>
#include <string>

namespace cc::ast
{

class VarDecl : public TopLevelNode
{
  public:
    std::string name;
    std::shared_ptr<types::Type> type;
    std::unique_ptr<Expression> initialization;
    bool global;
    std::optional<StorageClass> storageClass;

    VarDecl(int line_, int col_, std::string name_, std::shared_ptr<types::Type> type_,
            std::unique_ptr<Expression> initialization_, bool global = false,
            std::optional<StorageClass> storageClass_ = std::nullopt)
        : TopLevelNode(NodeKind::VarDecl, line_, col_), name(name_), type(type_),
          initialization(std::move(initialization_)), global(global), storageClass(storageClass_)
    {
    }

    static bool classof(NodeKind k) { return k == NodeKind::VarDecl; }

    void print(std::ostream &out, int tab) const override
    {
        out << type->toString() << " ";
        if (storageClass != std::nullopt)
            out << toString(*storageClass) << " ";
        out << name;
        if (initialization)
        {
            out << " = ";
            initialization->print(out, tab);
        }
    }
};

} // namespace cc::ast
