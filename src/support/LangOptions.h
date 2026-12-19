#pragma once

#include <string>

namespace cc
{

// The -std= dialect. cc89 is C89-first, so the default is C89; the preprocessor
// uses this for __STDC_VERSION__ and standard-mode behavior.
enum class CStandard
{
    C89,
    C99,
    C11,
    C23
};

// --target= triples. Only X86_64Linux has codegen today; the driver rejects
// unimplemented targets before codegen starts while allowing -E / --parse / etc.
enum class TargetTriple
{
    X86_64Linux, // default
    AArch64Linux,
    AArch64MacOS
};

// A -D<name>[=<value>] macro definition.
struct MacroDefine
{
    std::string name;
    std::string value;
};

// Ordered -D / -U preprocessor macro action preserving CLI sequence.
struct MacroAction
{
    bool isDefine = true; // true for -D, false for -U
    std::string name;
    std::string value; // used when isDefine == true
};

} // namespace cc
