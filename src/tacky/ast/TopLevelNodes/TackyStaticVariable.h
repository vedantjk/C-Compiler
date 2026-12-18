#pragma once
#include "../../../types/types.h"
#include "TackyTopLevelNode.h"
#include <string>
#include <vector>

namespace cc::tacky
{

class TackyStaticVariable : public TackyTopLevelNode
{
  public:
    std::string identifier;
    bool global;
    // Flat data image (scalars: one entry; arrays: a sequence + trailing zero).
    std::vector<types::StaticInit> inits;
    int align;
    // Target-independent size and array flag so backends can apply ABI-specific
    // standalone alignment rules (e.g., SysV 16-byte alignment for arrays >= 16B).
    long long byteSize = 0;
    bool isArray = false;
    TackyStaticVariable(int line_, int col_, std::string identifier_, bool global_,
                        std::vector<types::StaticInit> inits_, int align_, long long byteSize_ = 0,
                        bool isArray_ = false)
        : TackyTopLevelNode(TackyNodeKind::StaticVariable, line_, col_),
          identifier(std::move(identifier_)), global(global_), inits(std::move(inits_)),
          align(align_), byteSize(byteSize_), isArray(isArray_)
    {
    }
    static bool classof(TackyNodeKind k) { return k == TackyNodeKind::StaticVariable; }
};

} // namespace cc::tacky
