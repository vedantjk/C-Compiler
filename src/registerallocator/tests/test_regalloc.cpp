#include "registerallocator/registerAllocator.h"

#include "support/TestAssert.h"
#include <iostream>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace cc;
using namespace cc::codegen;
using namespace cc::regalloc;

namespace
{

std::unique_ptr<codegenProgram> makeProg(std::vector<std::unique_ptr<Instruction>> instrs)
{
    std::vector<std::unique_ptr<codegenTopLevelNode>> nodes;
    nodes.push_back(std::make_unique<codegenFunction>(1, 1, "f", true, std::move(instrs)));
    return std::make_unique<codegenProgram>(1, 1, std::move(nodes));
}

const std::vector<std::unique_ptr<Instruction>> &fnInstrs(const codegenProgram &prog)
{
    return cast<codegenFunction>(prog.nodes[0].get())->instructions;
}

void testCoalescingEliminatesRedundantMoves()
{
    // mov $42, a; mov a, b; mov b, %eax; ret
    // Coalescing should merge a -> b -> %eax and drop redundant self-moves.
    std::vector<std::unique_ptr<Instruction>> instrs;
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<Immediate>(42),
        std::make_unique<PseudoRegister>("a", AssemblyType::LONGWORD), AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<PseudoRegister>("a", AssemblyType::LONGWORD),
        std::make_unique<PseudoRegister>("b", AssemblyType::LONGWORD), AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<PseudoRegister>("b", AssemblyType::LONGWORD),
        std::make_unique<Register>(RegisterName::AX, 4), AssemblyType::LONGWORD));
    instrs.push_back(
        std::make_unique<ReturnInstruction>(std::vector<RegisterName>{RegisterName::AX}));

    auto prog = makeProg(std::move(instrs));
    RegisterAllocator ra;
    ra.buildGraph(*prog);

    const auto &out = fnInstrs(*prog);
    // Should collapse to just: mov $42, %eax; ret
    CC_CHECK(out.size() == 2);
    auto *m = dyn_cast<MoveInstruction>(out[0].get());
    CC_CHECK(m != nullptr);
    CC_CHECK(isa<Immediate>(m->src.get()));
    auto *dst = dyn_cast<Register>(m->dst.get());
    CC_CHECK(dst && dst->name == RegisterName::AX);
    CC_CHECK(isa<ReturnInstruction>(out[1].get()));
}

void testInterferingPseudosGetDistinctRegisters()
{
    // a = 1; b = 2; a = a + b; %eax = a; ret
    std::vector<std::unique_ptr<Instruction>> instrs;
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<Immediate>(1),
        std::make_unique<PseudoRegister>("a", AssemblyType::LONGWORD), AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<Immediate>(2),
        std::make_unique<PseudoRegister>("b", AssemblyType::LONGWORD), AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<BinaryInstruction>(
        std::make_unique<PseudoRegister>("b", AssemblyType::LONGWORD),
        std::make_unique<PseudoRegister>("a", AssemblyType::LONGWORD), BinaryOp::Add,
        AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<PseudoRegister>("a", AssemblyType::LONGWORD),
        std::make_unique<Register>(RegisterName::AX, 4), AssemblyType::LONGWORD));
    instrs.push_back(
        std::make_unique<ReturnInstruction>(std::vector<RegisterName>{RegisterName::AX}));

    auto prog = makeProg(std::move(instrs));
    RegisterAllocator ra;
    ra.buildGraph(*prog);

    // Find the BinaryInstruction and verify its two operands are distinct hard registers.
    const BinaryInstruction *bin = nullptr;
    for (const auto &i : fnInstrs(*prog))
        if (auto *b = dyn_cast<BinaryInstruction>(i.get()))
            bin = b;
    CC_CHECK(bin != nullptr);
    auto *s = dyn_cast<Register>(bin->src.get());
    auto *d = dyn_cast<Register>(bin->dst.get());
    CC_CHECK(s && d);
    CC_CHECK(s->name != d->name);
}

void testCalleeSavedPreservationAcrossCall()
{
    // x = 7; call helper; %eax = x; ret
    // Since x is live across `call`, it must be allocated to a callee-saved register,
    // with matching push/pop and even stack-alignment padding.
    std::vector<std::unique_ptr<Instruction>> instrs;
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<Immediate>(7),
        std::make_unique<PseudoRegister>("x", AssemblyType::LONGWORD), AssemblyType::LONGWORD));
    instrs.push_back(std::make_unique<CallInstruction>("helper"));
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<PseudoRegister>("x", AssemblyType::LONGWORD),
        std::make_unique<Register>(RegisterName::AX, 4), AssemblyType::LONGWORD));
    instrs.push_back(
        std::make_unique<ReturnInstruction>(std::vector<RegisterName>{RegisterName::AX}));

    auto prog = makeProg(std::move(instrs));
    RegisterAllocator ra;
    ra.buildGraph(*prog);

    int pushes = 0;
    int pops = 0;
    for (const auto &i : fnInstrs(*prog))
    {
        if (isa<PushInstruction>(i.get()))
            ++pushes;
        if (isa<PopInstruction>(i.get()))
            ++pops;
    }
    CC_CHECK(pushes >= 1);
    CC_CHECK(pushes == pops);
}

void testSpillingWhenLiveCountExceedsHardRegs()
{
    // Create 15 simultaneously live GP pseudos (> 12 allocatable GP registers).
    // At least one must stay as an uncolored PseudoRegister (spilled), while the
    // allocated ones get distinct hardware registers.
    constexpr int N = 15;
    std::vector<std::unique_ptr<Instruction>> instrs;
    for (int k = 0; k < N; ++k)
    {
        instrs.push_back(std::make_unique<MoveInstruction>(
            std::make_unique<Immediate>(k + 1),
            std::make_unique<PseudoRegister>("v" + std::to_string(k), AssemblyType::LONGWORD),
            AssemblyType::LONGWORD));
    }
    // Accumulate all 15 into v0 so every pseudo is live at the same point.
    for (int k = 1; k < N; ++k)
    {
        instrs.push_back(std::make_unique<BinaryInstruction>(
            std::make_unique<PseudoRegister>("v" + std::to_string(k), AssemblyType::LONGWORD),
            std::make_unique<PseudoRegister>("v0", AssemblyType::LONGWORD), BinaryOp::Add,
            AssemblyType::LONGWORD));
    }
    instrs.push_back(std::make_unique<MoveInstruction>(
        std::make_unique<PseudoRegister>("v0", AssemblyType::LONGWORD),
        std::make_unique<Register>(RegisterName::AX, 4), AssemblyType::LONGWORD));
    instrs.push_back(
        std::make_unique<ReturnInstruction>(std::vector<RegisterName>{RegisterName::AX}));

    auto prog = makeProg(std::move(instrs));
    RegisterAllocator ra;
    ra.buildGraph(*prog);

    std::set<std::string> spilled;
    std::set<RegisterName> assigned;
    for (const auto &i : fnInstrs(*prog))
    {
        if (auto *m = dyn_cast<MoveInstruction>(i.get()))
        {
            if (auto *p = dyn_cast<PseudoRegister>(m->dst.get()))
                spilled.insert(p->name);
            else if (auto *r = dyn_cast<Register>(m->dst.get()))
                assigned.insert(r->name);
        }
    }
    CC_CHECK(!spilled.empty());
    CC_CHECK(!assigned.empty());
}

} // namespace

int main()
{
    testCoalescingEliminatesRedundantMoves();
    testInterferingPseudosGetDistinctRegisters();
    testCalleeSavedPreservationAcrossCall();
    testSpillingWhenLiveCountExceedsHardRegs();
    std::cout << "test_regalloc: all assertions passed\n";
    return 0;
}
