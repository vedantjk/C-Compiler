#pragma once
#include "../../instructions/instructions.h"
#include "../../instructions/val.h"
#include "./TackyTopLevelNode.h"

#include <string>
#include <utility>
#include <vector>

namespace cc::tacky
{

// A function parameter, self-typed: name + scalar width, plus a struct tag when
// the parameter is a by-value struct (so codegen can classify and slot it without
// a side-map). structTag is empty for scalar/pointer parameters.
struct TackyParam
{
    std::string name;
    ConstantType type;
    std::string structTag;
};

class TackyFunction : public TackyTopLevelNode
{
  public:
    std::string name;
    std::vector<std::unique_ptr<TackyInstruction>> instructions;
    // each parameter carries its name and width, so codegen sizes the prologue move
    std::vector<TackyParam> params;
    bool global;
    // Non-empty when the function returns a struct by value; target backends
    // classify the tag using their own ABI rules (hidden pointer vs registers).
    std::string returnStructTag;

    bool returnsStruct() const { return !returnStructTag.empty(); }

    TackyFunction(const int line_, const int column_, std::string name_, bool global_,
                  std::vector<std::unique_ptr<TackyInstruction>> instructions_,
                  std::vector<TackyParam> params_)
        : TackyTopLevelNode(TackyNodeKind::Function, line_, column_), name(std::move(name_)),
          instructions(std::move(instructions_)), params(std::move(params_)), global(global_) {};
    static bool classof(TackyNodeKind k) { return k == TackyNodeKind::Function; }
};

} // namespace cc::tacky
