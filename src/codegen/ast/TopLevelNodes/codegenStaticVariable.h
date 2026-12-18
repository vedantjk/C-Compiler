#pragma once

#include "../../../types/types.h"
#include "codegenTopLevelNode.h"
#include <string>
#include <vector>

namespace cc::codegen
{

class codegenStaticVariable : public codegenTopLevelNode
{
  public:
    std::string name;
    bool global;
    // Flat data image (scalars: one entry; arrays: a sequence + trailing zero).
    std::vector<types::StaticInit> inits;
    int align;

    codegenStaticVariable(const int line_, const int col_, std::string name_, bool global_,
                          std::vector<types::StaticInit> inits_, int align_)
        : codegenTopLevelNode(CodegenNodeKind::StaticVariable, line_, col_), name(std::move(name_)),
          global(global_), inits(std::move(inits_)), align(align_)
    {
    }
    static bool classof(CodegenNodeKind k) { return k == CodegenNodeKind::StaticVariable; }
};

} // namespace cc::codegen
