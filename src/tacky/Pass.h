#pragma once
#include "OptimizationFlags.h"
#include "ast/ASTNodes/TackyProgram.h"

namespace cc::tacky
{

// Run all enabled TACKY optimization passes to a fixed point on every function.
void optimize(TackyProgram &prog, const OptimizationFlags &flags);

// Verify label-resolution invariants on every function in the TACKY program.
// Throws std::runtime_error if a jump targets an undefined label.
void verify(const TackyProgram &prog);

} // namespace cc::tacky
