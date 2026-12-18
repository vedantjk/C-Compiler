#pragma once
#include "../cfg/CFG.h"
#include "../codegen/ast/ASTNodes/codegenProgram.h"
#include "../codegen/ast/TopLevelNodes/codegenFunction.h"
#include "../codegen/instructions/instructions.h"
#include "../codegen/instructions/operand.h"
#include "../support/RTTI.h"

#include <initializer_list>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cc::regalloc
{

struct Node
{
    std::unique_ptr<codegen::Operand> id;
    std::vector<std::weak_ptr<Node>> neighbours;
    double spillCost = 0.0;
    int color = -1;
    bool pruned = false;
    Node(std::unique_ptr<codegen::Operand> id_) : id(std::move(id_)) {}
};

// Classify assembly instructions for the shared CFG builder (cfg/CFG.h): which instructions
// open a block (labels) or end one (jumps, branches, returns), and a terminator's target.
struct AsmCFGClassify
{
    bool isLabel(const codegen::Instruction &i) const
    {
        return i.getKind() == codegen::InstrKind::Label;
    }
    std::string labelOf(const codegen::Instruction &i) const
    {
        return cast<codegen::Label>(&i)->identifier;
    }
    cfg::TermKind termKind(const codegen::Instruction &i) const
    {
        switch (i.getKind())
        {
        case codegen::InstrKind::JumpInstruction:
            return cfg::TermKind::Jump;
        case codegen::InstrKind::JumpCCInstruction:
            return cfg::TermKind::Branch;
        case codegen::InstrKind::ReturnInstruction:
            return cfg::TermKind::Return;
        default:
            return cfg::TermKind::None;
        }
    }
    std::string targetOf(const codegen::Instruction &i) const
    {
        switch (i.getKind())
        {
        case codegen::InstrKind::JumpInstruction:
            return cast<codegen::JumpInstruction>(&i)->identifier;
        case codegen::InstrKind::JumpCCInstruction:
            return cast<codegen::JumpCCInstruction>(&i)->identifier;
        default:
            return {};
        }
    }
};

class RegisterAllocator
{
    std::vector<std::shared_ptr<Node>> geNodes;
    std::vector<std::shared_ptr<Node>> sseNodes;
    std::size_t geBaseCount = 0;
    std::size_t sseBaseCount = 0;

    // Build a base graph: one node per allocatable hardware register, fully connected.
    // Every register interferes with every other (no two physical registers can share a
    // color), so the hardware registers form a clique. Their spill cost is infinite so the
    // spill-metric step never picks a hardware register. Pseudoregister nodes and the
    // liveness-derived edges are layered on top of this per function.
    static void buildBaseGraph(std::initializer_list<codegen::RegisterName> pool,
                               std::vector<std::shared_ptr<Node>> &nodes);

    // Allocatable GP pool: 12 registers, excluding R10/R11 (fixup scratch) and SP/BP.
    void createGEBaseGraph();

    // Allocatable SSE pool: XMM0-XMM13, excluding XMM14/XMM15 (fixup scratch).
    void createSSEBaseGraph();

    // Start the next function from the persistent base: drop the previous function's pseudo
    // nodes, trim each base node's neighbours back to its clique prefix (the symmetric
    // edges to those pseudos are gone), and clear the per-function color/pruned state. The
    // clique itself is never rebuilt.
    void clearPseudos();

    // Add one node per distinct allocation candidate in `fn`: a PseudoRegister that is
    // neither static (those live in a RIP-relative Data slot) nor aliased nor already
    // added. A pseudo is aliased when its address is taken, which surfaces as the source
    // of a Lea, so those are gathered first and excluded — they must stay in memory.
    // Doubles route to the SSE graph and every other width to the GP graph; aggregates are
    // PseudoMem, a different operand kind, so the PseudoRegister cast already skips them.
    void addFunctionPseudos(codegen::codegenFunction &fn);

    // A set of live registers, keyed so hardware registers and pseudoregisters share one
    // set: "r:<codegen::RegisterName>" for a hardware register, "p:<name>" for a pseudo.
    using RegSet = std::unordered_set<std::string>;

    static std::string regKeyName(codegen::RegisterName r);
    static std::string keyOf(const codegen::Operand &op);
    static bool isPseudo(const codegen::Operand &op);
    static bool isSSE(const codegen::Operand &op);

    // The registers an operand reads in a use position: a register/pseudo reads itself, a
    // memory operand reads its base; immediates and data read nothing.
    static void addUse(const codegen::Operand &op, RegSet &uses);

    // The SysV caller-saved registers a call clobbers (GP plus every XMM).
    static const std::vector<codegen::RegisterName> &callerSaved();

    // The registers an instruction reads (uses) and writes (defs), including the effects
    // not visible in its operands: a call reads its argument registers and clobbers all
    // caller-saved ones, a return reads the return register, idiv/div/cdq touch AX/DX, and
    // a variable-count shift is lowered through CX. A read-modify-write operand (a unary or
    // a binary accumulator) is both a use and a def; a memory destination writes memory,
    // not a register, but still reads its base.
    static void useDef(codegen::Instruction &instr, RegSet &uses, RegSet &defs);

    // Backward, may-analysis liveness over the assembly CFG: LIVE_OUT[b] is the union of
    // its successors' LIVE_IN, and the per-block transfer walks instructions in reverse
    // applying (live - defs) ∪ uses. A worklist iterates to a fixed point, requeuing
    // predecessors whenever a block's LIVE_IN grows. Returns LIVE_IN for every block.
    static std::vector<RegSet> analyzeLiveness(cfg::CFG<codegen::Instruction> &graph);

    // Turn the liveness result into interference edges: replay each block backward from its
    // LIVE_OUT set, and at every instruction make each defined register interfere with all
    // registers live afterward — except, for a plain move, its source (so the two stay
    // coalescing candidates). Edges are undirected (both endpoints list each other), within
    // a register class, and deduplicated; an edge between two hardware registers is skipped
    // since the base clique already has it.
    void addInterferenceEdges(cfg::CFG<codegen::Instruction> &graph,
                              const std::vector<RegSet> &liveIn);

    // Spill cost per pseudo: an estimate of the load/store traffic added if it is spilled
    // to memory. A use becomes a load and a def a store, so add one per membership in an
    // instruction's use/def sets — a read-modify-write operand naturally scores two.
    // Unweighted for now; scaling each reference by 10^loop-depth is the usual refinement
    // once loop nesting is available.
    void computeSpillCosts(cfg::CFG<codegen::Instruction> &graph);

    // --- register coalescing -------------------------------------------------------

    // Undirected adjacency over the interference-graph nodes. Edges are stored as a
    // weak_ptr both ways; addEdge dedups so degrees stay exact, removeEdge drops the pair.
    static bool areNeighbors(const Node *a, const Node *b);
    static void addEdge(const std::shared_ptr<Node> &a, const std::shared_ptr<Node> &b);
    static void removeEdge(const std::shared_ptr<Node> &a, const std::shared_ptr<Node> &b);
    // A node's current interference degree: its live (non-expired) neighbour count.
    // Coalescing runs before any pruning, so every node is live.
    static int graphDegree(const Node *n);

    // Briggs's conservative test: coalescing x and y is safe if the merged node has fewer
    // than k neighbours of significant degree (>= k). A neighbour adjacent to both loses one
    // edge to the merge, so its degree is counted one lower. Low-degree neighbours always
    // find a color regardless, so they cannot make the merged node uncolorable.
    static bool briggsTest(const std::shared_ptr<Node> &x, const std::shared_ptr<Node> &y, int k);

    // George's conservative test for coalescing a pseudo into a hard register: safe if every
    // neighbour of the pseudo is already constrained enough — it either interferes with the
    // hard register already or has insignificant degree, so the merge adds no new constraint
    // that could make it harder to prune.
    static bool georgeTest(const std::shared_ptr<Node> &hardreg,
                           const std::shared_ptr<Node> &pseudoreg, int k);

    // Try Briggs first (works for any pair); fall back to George when one side is a hard
    // register, passing the hard register first since George is asymmetric.
    static bool conservativeCoalesceable(const std::shared_ptr<Node> &a,
                                         const std::shared_ptr<Node> &b, int k);

    // Approximate graph update after a coalescing decision: fold `toMerge` into `toKeep` by
    // moving each of its edges onto `toKeep`, then drop it from the node set. This can leave
    // a stale edge where the merged-away node had broken an interference, which only weakens
    // George's guarantee to "no worse than the start of this build round" — never a
    // miscompile, since coalescing decisions can't change observable behavior.
    void updateGraph(const std::shared_ptr<Node> &toMerge, const std::shared_ptr<Node> &toKeep,
                     std::unordered_map<std::string, std::shared_ptr<Node>> &nodeByKey);

    // The disjoint-set map from coalescing: a coalesced register's key -> the key it was
    // merged into. find() chases the chain to the surviving representative; a key with no
    // entry (a constant, memory operand, or an un-coalesced register) is its own rep.
    using CoalesceMap = std::unordered_map<std::string, std::string>;
    static std::string findRep(const CoalesceMap &m, std::string k);

    // One coalescing round over the freshly built graph: for every mov whose source and
    // destination are distinct, non-interfering nodes that pass the conservative test, merge
    // them. A hard register always stays as the representative (we never replace a hard
    // register with a pseudo); two pseudos keep the destination, matching the book. Returns
    // the coalescing decisions; an empty map means the allocation has converged.
    CoalesceMap coalesce(cfg::CFG<codegen::Instruction> &graph);

    // Rewrite every operand to its coalescing representative, then drop any mov whose source
    // and destination collapsed to the same register (the coalesced copies, plus any move
    // that was already redundant). A pseudo merged into a hard register becomes that register
    // at this slot's width; a pseudo merged into another pseudo is just renamed.
    void rewriteCoalesced(codegen::codegenFunction &fn, const CoalesceMap &coalesced);

    // Two operands name the same physical location: the same hard register or the same
    // pseudo. Used to drop coalesced self-moves; width differences don't matter here.
    static bool sameRegister(const codegen::Operand &a, const codegen::Operand &b);

    // Walk each operand slot together with the register width that slot uses, the width set
    // by the instruction (movsx's two ends differ, setcc is a byte, lea/push are quadwords),
    // not the pseudo's declared type. Both the coalescing rewrite and the final pseudo->
    // register rewrite go through this so they agree on every slot's width.
    template <class F> static void forEachTypedSlot(codegen::Instruction &instruction, F &&fn)
    {
        switch (instruction.getKind())
        {
        case codegen::InstrKind::MoveInstruction:
        {
            auto *m = cast<codegen::MoveInstruction>(&instruction);
            fn(m->src, regBytes(m->type));
            fn(m->dst, regBytes(m->type));
            break;
        }
        case codegen::InstrKind::MoveSXInstruction:
        {
            auto *m = cast<codegen::MoveSXInstruction>(&instruction);
            fn(m->src, regBytes(m->srcType));
            fn(m->dst, regBytes(m->dstType));
            break;
        }
        case codegen::InstrKind::MoveZeroExtendInstruction:
        {
            auto *m = cast<codegen::MoveZeroExtendInstruction>(&instruction);
            fn(m->src, regBytes(m->srcType));
            fn(m->dst, regBytes(m->dstType));
            break;
        }
        case codegen::InstrKind::UnaryInstruction:
        {
            auto *u = cast<codegen::UnaryInstruction>(&instruction);
            fn(u->operand, regBytes(u->type));
            break;
        }
        case codegen::InstrKind::BinaryInstruction:
        {
            auto *b = cast<codegen::BinaryInstruction>(&instruction);
            fn(b->src, regBytes(b->type));
            fn(b->dst, regBytes(b->type));
            break;
        }
        case codegen::InstrKind::CmpInstruction:
        {
            auto *c = cast<codegen::CmpInstruction>(&instruction);
            fn(c->a, regBytes(c->type));
            fn(c->b, regBytes(c->type));
            break;
        }
        case codegen::InstrKind::IDivInstruction:
            fn(cast<codegen::IDivInstruction>(&instruction)->operand,
               regBytes(cast<codegen::IDivInstruction>(&instruction)->type));
            break;
        case codegen::InstrKind::DivInstruction:
            fn(cast<codegen::DivInstruction>(&instruction)->operand,
               regBytes(cast<codegen::DivInstruction>(&instruction)->type));
            break;
        case codegen::InstrKind::SetCCInstruction:
            fn(cast<codegen::SetCCInstruction>(&instruction)->a, 1);
            break;
        case codegen::InstrKind::PushInstruction:
            fn(cast<codegen::PushInstruction>(&instruction)->a, 8);
            break;
        case codegen::InstrKind::PopInstruction:
            fn(cast<codegen::PopInstruction>(&instruction)->reg, 8);
            break;
        case codegen::InstrKind::LeaInstruction:
        {
            auto *l = cast<codegen::LeaInstruction>(&instruction);
            fn(l->src, 8);
            fn(l->dst, 8);
            break;
        }
        case codegen::InstrKind::CVTSI2SD:
        {
            auto *c = cast<codegen::CVTSI2SD>(&instruction);
            fn(c->src, regBytes(c->type));
            fn(c->dst, 8);
            break;
        }
        case codegen::InstrKind::CVTTSD2SI:
        {
            auto *c = cast<codegen::CVTTSD2SI>(&instruction);
            fn(c->src, 8);
            fn(c->dst, regBytes(c->type));
            break;
        }
        default:
            break;
        }
    }

    // The allocatable callee-saved GP registers (the ones whose use forces a prologue
    // save/restore). They take the highest available color so pseudos, which take the
    // lowest, prefer the caller-saved registers. No XMM is callee-saved under SysV.
    static bool isCalleeSavedReg(codegen::RegisterName r);
    static bool isCalleeSavedHardReg(const codegen::Operand &op);

    // The book's graph coloring (Chaitin-Briggs), one register class at a time, with the
    // recursion unrolled into an explicit prune stack. Prune phase: repeatedly remove a node
    // of degree < k, or — when none remains — the cheapest spill candidate (lowest
    // spillCost / degree). Color phase: pop in reverse and give each node a color none of
    // its colored neighbours use, taking the lowest such color (a callee-saved hardware
    // register takes the highest). A node that finds no free color stays pruned and
    // uncolored: an actual spill.
    static void colorGraph(std::vector<std::shared_ptr<Node>> &nodes, int k);

    // Map each colored pseudo to a hardware register. The colored hardware-register nodes
    // give color -> register; a pseudo sharing that color is assigned that register. Pseudos
    // left uncolored (spilled) get no entry. Adds into `regMap` so both classes share one.
    static void createRegisterMap(const std::vector<std::shared_ptr<Node>> &nodes,
                                  std::unordered_map<std::string, codegen::RegisterName> &regMap);

    static int regBytes(codegen::AssemblyType t);

    // An 8-byte stack-pointer adjustment (subq/addq $8, %rsp), used to pad the callee-saved
    // saves to an even count so the stack stays 16-byte aligned at calls.
    static std::unique_ptr<codegen::Instruction> stackAdjust(BinaryOp op);

    // Apply the coloring: rewrite each colored pseudo operand to its hardware register, drop
    // the moves that coalescing turned into register-to-same-register, and save/restore the
    // callee-saved registers the allocation used (pushed at entry, popped in reverse before
    // each return, with a lone padding adjustment keeping the stack 16-byte aligned when an
    // odd number is saved). Pseudos with no color are spills, left for the existing
    // stack-slot pass to lower.
    void rewritePseudos(codegen::codegenFunction &fn,
                        const std::unordered_map<std::string, codegen::RegisterName> &regMap);

    // Allocate registers for one function. Each round builds a fresh interference graph and
    // coalesces away the moves it safely can; if anything coalesced, the body is rewritten to
    // its representatives and the process repeats, since the merges change liveness and open
    // up further coalescing. Once a round coalesces nothing the graph has converged, so we
    // colour it, map the colored pseudos to hardware registers, and rewrite the body to use
    // them. The CFG owns the instructions while it lives, so the body is flattened back onto
    // the function before each rewrite.
    void buildFunctionGraph(codegen::codegenFunction &fn);

  public:
    RegisterAllocator()
    {
        createGEBaseGraph();
        createSSEBaseGraph();
        geBaseCount = geNodes.size();
        sseBaseCount = sseNodes.size();
    }

    void buildGraph(codegen::codegenProgram &program);
};

} // namespace cc::regalloc
