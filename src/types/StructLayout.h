#pragma once

#include "types.h"

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cc::types
{

// Computed layout of a struct type: the byte offset of every member (in
// declaration order), the total size including trailing padding, and the
// alignment (the maximum member alignment).
struct MemberEntry
{
    std::string name;
    std::shared_ptr<Type> type;
    int offset;
};

struct StructLayout
{
    int size = 0;
    int alignment = 1;
    std::vector<MemberEntry> members;
};

// Per-translation-unit registry of type metadata (currently struct layouts,
// keyed by each tag's resolved unique name). Owned explicitly by the driver or
// test harness and passed into semantic analysis, TACKY lowering, and codegen
// so multiple compilations in the same process never share hidden global state.
//
// A tag that is declared but not defined has no entry here — that absence is
// what makes its type incomplete.
class TypeContext
{
    std::unordered_map<std::string, StructLayout> structLayouts_;

  public:
    void defineStructLayout(const std::string &tag, StructLayout layout)
    {
        structLayouts_[tag] = std::move(layout);
    }

    const StructLayout *findStructLayout(const std::string &tag) const
    {
        auto it = structLayouts_.find(tag);
        return it == structLayouts_.end() ? nullptr : &it->second;
    }

    const StructLayout *structLayoutOf(const std::shared_ptr<Type> &t) const
    {
        if (t && t->getKind() == TypeKind::Struct)
            return findStructLayout(static_cast<const StructType *>(t.get())->getName());
        return nullptr;
    }

    bool hasStructLayout(const std::string &tag) const
    {
        return structLayouts_.find(tag) != structLayouts_.end();
    }
};

} // namespace cc::types
