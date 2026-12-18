#include "support/RTTI.h"
#include "tacky/Pass.h"
#include "tacky/ast/ASTNodes/TackyProgram.h"
#include "tacky/ast/TopLevelNodes/TackyFunction.h"
#include "tacky/instructions/instructions.h"

#include "support/TestAssert.h"
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace cc;
using namespace cc::tacky;

namespace
{

std::unique_ptr<TackyProgram>
makeSingleFnProg(std::vector<std::unique_ptr<TackyInstruction>> instrs)
{
    std::vector<std::unique_ptr<TackyTopLevelNode>> nodes;
    nodes.push_back(std::make_unique<TackyFunction>(1, 1, "f", true, std::move(instrs),
                                                    std::vector<TackyParam>{}));
    return std::make_unique<TackyProgram>(1, 1, std::move(nodes));
}

const std::vector<std::unique_ptr<TackyInstruction>> &fnInstrs(const TackyProgram &prog)
{
    return cast<TackyFunction>(prog.nodes[0].get())->instructions;
}

void testConstantFoldingAndBranchSimplification()
{
    // t1 = 10 + 32; jump_if_zero 0, L1; return 99; L1: return t1
    std::vector<std::unique_ptr<TackyInstruction>> instrs;
    TackyVar t1("t1", ConstantType::INT);
    instrs.push_back(std::make_unique<TackyBinary>(1, 1, BinaryOp::Add,
                                                   TackyConstant(10, ConstantType::INT),
                                                   TackyConstant(32, ConstantType::INT), t1));
    instrs.push_back(
        std::make_unique<TackyJumpIfZero>(2, 1, TackyConstant(0, ConstantType::INT), "L1"));
    instrs.push_back(std::make_unique<TackyReturn>(3, 1, TackyConstant(99, ConstantType::INT)));
    instrs.push_back(std::make_unique<TackyLabel>(4, 1, "L1"));
    instrs.push_back(std::make_unique<TackyReturn>(5, 1, t1));

    auto prog = makeSingleFnProg(std::move(instrs));
    OptimizationFlags flags;
    flags.foldConstants = true;
    flags.eliminateUnreachableCode = true;
    flags.propagateCopies = true;
    flags.eliminateDeadStores = true;
    optimize(*prog, flags);

    // Entire function should collapse to `return 42`.
    const auto &out = fnInstrs(*prog);
    CC_CHECK(out.size() == 1);
    auto *ret = dyn_cast<TackyReturn>(out[0].get());
    CC_CHECK(ret && ret->val.has_value());
    auto *c = std::get_if<TackyConstant>(&*ret->val);
    CC_CHECK(c && c->value == 42);
}

void testOutOfRangeFloatCastAndSignedDivOverflowDoNotUB()
{
    // Regression test for Issue #23: dead out-of-range float->ulong cast and
    // LLONG_MIN / -1 must not trigger host UB during constant folding, and UCE
    // must delete the dead block cleanly.
    std::vector<std::unique_ptr<TackyInstruction>> instrs;
    TackyVar dead1("dead1", ConstantType::ULONG);
    TackyVar dead2("dead2", ConstantType::LONG);
    instrs.push_back(std::make_unique<TackyJump>(1, 1, "L_live"));
    instrs.push_back(std::make_unique<TackyDoubleToUInt>(
        2, 1, TackyFloatingConstant(200e300, ConstantType::DOUBLE), dead1));
    instrs.push_back(std::make_unique<TackyBinary>(
        3, 1, BinaryOp::Divide,
        TackyConstant(static_cast<unsigned long long>(std::numeric_limits<long long>::min()),
                      ConstantType::LONG),
        TackyConstant(static_cast<unsigned long long>(-1LL), ConstantType::LONG), dead2));
    instrs.push_back(std::make_unique<TackyLabel>(4, 1, "L_live"));
    instrs.push_back(std::make_unique<TackyReturn>(5, 1, TackyConstant(7, ConstantType::INT)));

    auto prog = makeSingleFnProg(std::move(instrs));
    OptimizationFlags flags;
    flags.foldConstants = true;
    flags.eliminateUnreachableCode = true;
    optimize(*prog, flags);

    const auto &out = fnInstrs(*prog);
    CC_CHECK(out.size() == 1);
    CC_CHECK(isa<TackyReturn>(out[0].get()));
}

void testCopyPropagationAndDeadStoreElimination()
{
    // dead = 123; x = 5; y = x; return y -> return 5
    std::vector<std::unique_ptr<TackyInstruction>> instrs;
    TackyVar dead("dead", ConstantType::INT);
    TackyVar x("x", ConstantType::INT);
    TackyVar y("y", ConstantType::INT);
    instrs.push_back(
        std::make_unique<TackyCopy>(1, 1, TackyConstant(123, ConstantType::INT), dead));
    instrs.push_back(std::make_unique<TackyCopy>(2, 1, TackyConstant(5, ConstantType::INT), x));
    instrs.push_back(std::make_unique<TackyCopy>(3, 1, x, y));
    instrs.push_back(std::make_unique<TackyReturn>(4, 1, y));

    auto prog = makeSingleFnProg(std::move(instrs));
    OptimizationFlags flags;
    flags.propagateCopies = true;
    flags.eliminateDeadStores = true;
    optimize(*prog, flags);

    const auto &out = fnInstrs(*prog);
    CC_CHECK(out.size() == 1);
    auto *ret = cast<TackyReturn>(out[0].get());
    CC_CHECK(std::get<TackyConstant>(*ret->val).value == 5);
}

void testVerifierRejectsUndefinedLabel()
{
    std::vector<std::unique_ptr<TackyInstruction>> okInstrs;
    okInstrs.push_back(std::make_unique<TackyJump>(1, 1, "L_ok"));
    okInstrs.push_back(std::make_unique<TackyLabel>(2, 1, "L_ok"));
    okInstrs.push_back(std::make_unique<TackyReturn>(3, 1, TackyConstant(0, ConstantType::INT)));
    auto okProg = makeSingleFnProg(std::move(okInstrs));
    verify(*okProg);

    std::vector<std::unique_ptr<TackyInstruction>> badInstrs;
    badInstrs.push_back(std::make_unique<TackyJump>(1, 1, "L_missing"));
    auto badProg = makeSingleFnProg(std::move(badInstrs));
    bool threw = false;
    try
    {
        verify(*badProg);
    }
    catch (const std::runtime_error &)
    {
        threw = true;
    }
    CC_CHECK(threw);
}

} // namespace

int main()
{
    testConstantFoldingAndBranchSimplification();
    testOutOfRangeFloatCastAndSignedDivOverflowDoNotUB();
    testCopyPropagationAndDeadStoreElimination();
    testVerifierRejectsUndefinedLabel();
    std::cout << "test_tacky_passes: all assertions passed\n";
    return 0;
}
