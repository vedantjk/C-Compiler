#pragma once

#include "../registerallocator/registerAllocator.h"
#include "../support/RTTI.h"
#include "../tacky/ast/ASTNodes/TackyProgram.h"
#include "../tacky/ast/TopLevelNodes/TackyFunction.h"
#include "ABI.h"
#include "ast/TopLevelNodes/codegenStaticConstant.h"
#include "ast/TopLevelNodes/codegenStaticVariable.h"
#include "instructions/instructions.h"
#include "tacky/ast/TopLevelNodes/TackyStaticVariable.h"

#include <algorithm>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>

namespace cc::codegen
{
class codegenDriver
{
    const ABI &abi_;
    const types::TypeContext &typeCtx_;

    StructABI classifyStruct(const std::string &tag) const
    {
        return codegen::classifyStruct(tag, typeCtx_);
    }

    // Per-name object facts recovered from self-typed operands at the start of the
    // stack-slot pass: whether the name is static (RIP-relative) and, for an
    // aggregate, the data needed to size and align its slot. Built fresh per function.
    struct ObjInfo
    {
        bool isStatic = false;
        long long objSize = 0; // array byte size; 0 unless an array
        int objAlign = 0;      // array alignment
        std::string structTag; // non-empty => struct (classified on demand)
    };

    int constCounter = 0;
    std::map<std::pair<uint64_t, int>, std::string> constLabels;
    std::vector<std::unique_ptr<codegenStaticConstant>> constPool;

    // Unique local labels for branch targets synthesized in codegen (e.g. the
    // out-of-range path in unsigned->double conversion).
    int labelCounter = 0;
    std::string uniqueLabel(const std::string &prefix);

    std::string internDouble(double value, int alignment);

  public:
    codegenDriver(const ABI &abi, const types::TypeContext &typeCtx) : abi_(abi), typeCtx_(typeCtx)
    {
    }

    static bool isImmediate(const Operand &op);

    // Assembly width of a TACKY value: char -> 1-byte, long/pointer -> 8-byte
    // quadword, double -> SSE, else 4-byte longword.
    static AssemblyType toAssemblyType(const tacky::ConstantType t);
    static AssemblyType assemblyTypeOf(const tacky::TackyVal &v);
    // Register width that matches an assembly type. Quadword and double are both
    // 8 bytes; longword is 4; byte is 1.
    static int bytesOf(const AssemblyType t);

    std::unique_ptr<Operand> tackyValToOperand(const tacky::TackyVal &t);

    void processTackyUnary(const tacky::TackyUnary &tackyUnary,
                           std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyReturn(const tacky::TackyReturn &tackyReturn,
                            std::vector<std::unique_ptr<Instruction>> &instructions);

    void processDivision(const tacky::TackyBinary &tackyBinary,
                         std::vector<std::unique_ptr<Instruction>> &instructions);

    void processRemainder(const tacky::TackyBinary &tackyBinary,
                          std::vector<std::unique_ptr<Instruction>> &instructions);

    static bool isRelationalOp(const BinaryOp op);

    static CondCode binaryOpToCondCode(const BinaryOp op, const bool uns);

    void processTackyBinary(const tacky::TackyBinary &tackyBinary,
                            std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyJump(const tacky::TackyJump &tackyJump,
                          std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyJumpIfZero(const tacky::TackyJumpIfZero &tackyJIZ,
                                std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyJumpIfNotZero(const tacky::TackyJumpIfNotZero &tackyJIZ,
                                   std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyCopy(const tacky::TackyCopy &tackyCopy,
                          std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyLabel(const tacky::TackyLabel &tackyLabel,
                           std::vector<std::unique_ptr<Instruction>> &instructions);

    // --- System V struct argument/return classification ------------------- //

    // Per-function return state, set in processFunction and read by tacky::TackyReturn.
    bool curReturnsStruct = false;
    StructABI curReturnABI;
    std::string curRetPtrName; // slot holding the hidden destination pointer

    // Slot and Arg are defined in ABI.h (ABI vocabulary shared with the driver).

    Arg makeArg(const tacky::TackyVal &v);

    // A PseudoMem into a named aggregate, carrying the object's static-ness and struct
    // tag so the stack-slot pass can recover both placement (RIP data vs stack slot)
    // and slot size from any one reference to it.
    static std::unique_ptr<PseudoMem> aggMem(const std::string &name, int off, AssemblyType t,
                                             const std::string &structTag, bool isStatic);

    // The memory operand for a slot's struct eightbyte (scalars use tackyValToOperand).
    std::unique_ptr<Operand> slotMem(const Arg &a, const Slot &s);

    // Load one eightbyte of struct object `name` (at byte `off`) into register
    // `reg`. A full 8-byte eightbyte (or any SSE eightbyte) is a single mov; a
    // partial tail (<8 bytes) is assembled byte by byte so we never read past the
    // object — required when it sits at the end of a mapped page.
    void emitLoadEightbyte(const std::string &name, int off, int byteCount, bool sse,
                           RegisterName reg,
                           std::vector<std::unique_ptr<Instruction>> &instructions,
                           const std::string &structTag, bool isStatic);

    void processTackyFunctionCall(const tacky::TackyFunctionCall &tackyFunctionCall,
                                  std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackySignExtend(const tacky::TackySignExtend &tackySignExtend,
                                std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyZeroExtend(const tacky::TackyZeroExtend &tackyZeroExtend,
                                std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyTruncate(const tacky::TackyTruncate &tackyTruncate,
                              std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyIntToDouble(const tacky::TackyIntToDouble &tackyIntToDouble,
                                 std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyDoubleToInt(const tacky::TackyDoubleToInt &tackyDoubleToInt,
                                 std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyUIntToDouble(const tacky::TackyUIntToDouble &tackyUIntToDouble,
                                  std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyDoubleToUInt(const tacky::TackyDoubleToUInt &tackyDoubleToUInt,
                                  std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyLoad(const tacky::TackyLoad &tackyLoad,
                          std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyStore(const tacky::TackyStore &tackyStore,
                           std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyGetAddress(const tacky::TackyGetAddress &tackyGetAddress,
                                std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyCopyToOffset(const tacky::TackyCopyToOffset &copy,
                                  std::vector<std::unique_ptr<Instruction>> &instructions);

    void processTackyInstructions(
        const std::vector<std::unique_ptr<tacky::TackyInstruction>> &tackyInstructions,
        std::vector<std::unique_ptr<Instruction>> &instructions);

    std::unique_ptr<codegenFunction> processFunction(const tacky::TackyFunction &functionNode);

    // The object name and self-typing fields a pseudo operand carries. Returns false
    // for non-pseudo operands (immediates, real registers, already-lowered memory).
    static bool pseudoSelfType(const Operand &op, std::string &name, ObjInfo &info);

    void lowerPseudoSlot(std::unique_ptr<Operand> &slot,
                         std::unordered_map<std::string, int> &pseudoToOffset, int &used,
                         const std::unordered_map<std::string, ObjInfo> &objInfo);

    void removePseudosFromFunction(codegenFunction &func);

    void removePseudos(codegenProgram &prog);

    std::unique_ptr<codegenStaticVariable>
    processStaticVariable(const tacky::TackyStaticVariable &variable);

    std::unique_ptr<codegenProgram> codegen(const tacky::TackyProgram &prog);
};

} // namespace cc::codegen
