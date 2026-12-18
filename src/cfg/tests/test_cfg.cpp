#include "cfg/CFG.h"

#include "support/TestAssert.h"
#include <algorithm>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace cc::cfg;

namespace
{

struct MockInstr
{
    enum class Kind
    {
        Nop,
        Label,
        Jump,
        Branch,
        Ret
    } kind;
    std::string text;
};

struct MockClassify
{
    bool isLabel(const MockInstr &i) const { return i.kind == MockInstr::Kind::Label; }
    std::string labelOf(const MockInstr &i) const { return i.text; }
    TermKind termKind(const MockInstr &i) const
    {
        switch (i.kind)
        {
        case MockInstr::Kind::Jump:
            return TermKind::Jump;
        case MockInstr::Kind::Branch:
            return TermKind::Branch;
        case MockInstr::Kind::Ret:
            return TermKind::Return;
        default:
            return TermKind::None;
        }
    }
    std::string targetOf(const MockInstr &i) const { return i.text; }
};

bool hasEdge(const std::vector<int> &adj, int dst)
{
    return std::find(adj.begin(), adj.end(), dst) != adj.end();
}

void testEmptyCFG()
{
    std::vector<std::unique_ptr<MockInstr>> instrs;
    auto g = makeControlFlowGraph(std::move(instrs), MockClassify{});
    CC_CHECK(g.blocks.size() == 2); // ENTRY + EXIT
    CC_CHECK(hasEdge(g.blocks[g.entryId()].successors, g.exitId()));
    CC_CHECK(hasEdge(g.blocks[g.exitId()].predecessors, g.entryId()));
    CC_CHECK(flatten(g).empty());
}

void testStraightLineAndFlatten()
{
    std::vector<std::unique_ptr<MockInstr>> instrs;
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Nop, "a"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Nop, "b"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Ret, ""}));

    auto g = makeControlFlowGraph(std::move(instrs), MockClassify{});
    CC_CHECK(g.blocks.size() == 3); // ENTRY, B1, EXIT
    CC_CHECK(hasEdge(g.blocks[g.entryId()].successors, 1));
    CC_CHECK(hasEdge(g.blocks[1].successors, g.exitId()));
    CC_CHECK(g.blocks[1].instructions.size() == 3);

    auto flat = flatten(g);
    CC_CHECK(flat.size() == 3);
    CC_CHECK(flat[0]->text == "a");
    CC_CHECK(flat[1]->text == "b");
    CC_CHECK(flat[2]->kind == MockInstr::Kind::Ret);
}

void testBranchAndUnreachableRemoval()
{
    // B1: branch L_else
    // B2: nop "then"; jump L_end
    // B3: label L_dead; nop "dead"   (unreachable!)
    // B4: label L_else; nop "else"
    // B5: label L_end; ret
    std::vector<std::unique_ptr<MockInstr>> instrs;
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Branch, "L_else"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Nop, "then"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Jump, "L_end"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Label, "L_dead"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Nop, "dead"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Label, "L_else"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Nop, "else"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Label, "L_end"}));
    instrs.push_back(std::make_unique<MockInstr>(MockInstr{MockInstr::Kind::Ret, ""}));

    auto g = makeControlFlowGraph(std::move(instrs), MockClassify{});
    CC_CHECK(g.blocks.size() == 7); // ENTRY(0), B1..B5, EXIT(6)

    // B1 branches to B4 (L_else) and falls through to B2.
    CC_CHECK(hasEdge(g.blocks[1].successors, 2));
    CC_CHECK(hasEdge(g.blocks[1].successors, 4));
    CC_CHECK(g.blocks[1].successors.size() == 2);

    // B2 jumps directly to B5 (L_end), NOT to B3.
    CC_CHECK(hasEdge(g.blocks[2].successors, 5));
    CC_CHECK(!hasEdge(g.blocks[2].successors, 3));

    // B3 (L_dead) has no predecessors.
    CC_CHECK(g.blocks[3].predecessors.empty());

    // B4 falls through to B5; B5 returns to EXIT.
    CC_CHECK(hasEdge(g.blocks[4].successors, 5));
    CC_CHECK(hasEdge(g.blocks[5].successors, g.exitId()));

    // Marking B3 removed omits it from flatten().
    g.blocks[3].removed = true;
    auto flat = flatten(g);
    for (const auto &i : flat)
        CC_CHECK(i->text != "L_dead" && i->text != "dead");
    CC_CHECK(flat.size() == 7);
}

} // namespace

int main()
{
    testEmptyCFG();
    testStraightLineAndFlatten();
    testBranchAndUnreachableRemoval();
    std::cout << "test_cfg: all assertions passed\n";
    return 0;
}
