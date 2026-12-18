#pragma once
#include "../../instructions/instructions.h"
#include "./codegenTopLevelNode.h"

#include <vector>

namespace cc::codegen
{

class codegenFunction : public codegenTopLevelNode
{
  public:
    std::string name;
    std::unique_ptr<BinaryInstruction> stackAllocation; // subq $frame, %rsp
    std::vector<std::unique_ptr<Instruction>> instructions;
    bool global;
    codegenFunction(const int line_, const int column_, const std::string name_, bool global_,
                    std::vector<std::unique_ptr<Instruction>> instructions_)
        : codegenTopLevelNode(CodegenNodeKind::Function, line_, column_), name(std::move(name_)),
          instructions(std::move(instructions_)), global(global_) {};
    static bool classof(CodegenNodeKind k) { return k == CodegenNodeKind::Function; }
};

} // namespace cc::codegen
