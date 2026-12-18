#pragma once

#include "../tacky/instructions/val.h"
#include "../types/TypeQueries.h"
#include "instructions/instructions.h"
#include "instructions/operand.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace cc::codegen
{

// ---------------------------------------------------------------------------
// System V AMD64 eightbyte classification (reduced to our scalar set).
//
// A struct of <=16 bytes travels in one or two registers; each eightbyte is SSE
// when every scalar overlapping it is a `double`, otherwise INTEGER. A struct
// >16 bytes is class MEMORY: passed on the stack, returned via a hidden pointer.
// ---------------------------------------------------------------------------
enum class Eightbyte
{
    Integer,
    SSE
};

struct StructABI
{
    long long size = 0;
    int align = 1;
    bool inMemory = false;          // size > 16
    std::vector<Eightbyte> classes; // one entry per eightbyte (empty if inMemory)
};

StructABI classifyStruct(const std::string &tag, const types::TypeContext &ctx);

// ---------------------------------------------------------------------------
// ABI — abstract interface for calling-convention / ABI decisions.
//
// A single concrete implementation (SysVx86_64ABI) carries the System V
// AMD64 rules.  The codegen driver holds a const ABI& (injected at
// construction) and calls it instead of its former hardcoded logic.
//
// Vocabulary types Slot and Arg are defined here because they are the
// currency exchanged between computeSlots (ABI's job) and the emission
// code in the driver (driver's job).
// ---------------------------------------------------------------------------

// One 8-byte transfer unit of an argument/parameter.
struct Slot
{
    enum Where
    {
        GP_REG,
        SSE_REG,
        STACK
    } where;
    RegisterName reg; // for GP_REG / SSE_REG
    int width;        // bytes to move (scalars 1..8; struct eightbytes always 8)
    int objOff;       // byte offset within a struct argument (0 for scalars)
    int stackIndex;   // for STACK: index among stack slots
    bool scalar;      // scalar argument (source/dest is `val`, not a struct slot)
    tacky::TackyVal val{tacky::TackyConstant(0, tacky::ConstantType::INT)};
};

struct Arg
{
    bool isStruct = false;
    bool isStatic = false; // struct object has static storage
    std::string name;      // struct object name
    std::string structTag; // struct tag, stamps slot PseudoMems
    StructABI abi;         // struct classification
    tacky::TackyVal val{tacky::TackyConstant(0, tacky::ConstantType::INT)}; // scalar value
    AssemblyType stype = AssemblyType::LONGWORD;                            // scalar width
    bool sdouble = false;
};

// ---------------------------------------------------------------------------

struct ABI
{
    virtual ~ABI() = default;

    // The ordered GP argument registers (DI, SI, DX, CX, R8, R9).
    virtual const std::vector<RegisterName> &intArgRegs() const = 0;

    // The ordered SSE argument registers (XMM0..XMM7).
    virtual const std::vector<RegisterName> &sseArgRegs() const = 0;

    // Return registers for integer and SSE values.
    virtual RegisterName returnIntReg() const = 0;  // AX
    virtual RegisterName returnIntReg2() const = 0; // DX  (second eightbyte)
    virtual RegisterName returnSseReg() const = 0;  // XMM0
    virtual RegisterName returnSseReg2() const = 0; // XMM1

    // Hidden return-pointer register (DI in SysV — occupies the first GP slot).
    virtual RegisterName hiddenReturnPtrReg() const = 0;

    // Stack alignment in bytes (16 for SysV).
    virtual int stackAlignment() const = 0;

    // Allocation alignment for a standalone object (local array or static var).
    // SysV AMD64 promotes arrays >= 16 bytes to 16-byte alignment.
    virtual int objectAlign(long long size, int naturalAlign, bool isArray) const = 0;

    // True when the struct must be returned via a hidden memory pointer.
    virtual bool returnsInMemory(const StructABI &sabi) const = 0;

    // Assign each argument to registers and/or the stack.
    // `returnsMemory` reserves the first GP register for the hidden return pointer.
    // `stackCount` is set to the number of stack slots used.
    virtual std::vector<std::vector<Slot>>
    computeSlots(const std::vector<Arg> &args, bool returnsMemory, int &stackCount) const = 0;

    // x86 encoding legalization pass: rewrite instructions that violate
    // encoding constraints (mem-to-mem, large immediates, SSE reg requirements,
    // shift-count in CX, etc.) by inserting scratch-register staging.
    virtual void legalize(std::vector<std::unique_ptr<Instruction>> &instrs) const = 0;
};

// ---------------------------------------------------------------------------
// SysVx86_64ABI — System V AMD64 ABI, AT&T / ELF x86-64.
// ---------------------------------------------------------------------------

struct SysVx86_64ABI : ABI
{
    const std::vector<RegisterName> &intArgRegs() const override;
    const std::vector<RegisterName> &sseArgRegs() const override;

    RegisterName returnIntReg() const override;
    RegisterName returnIntReg2() const override;
    RegisterName returnSseReg() const override;
    RegisterName returnSseReg2() const override;
    RegisterName hiddenReturnPtrReg() const override;

    int stackAlignment() const override;

    int objectAlign(long long size, int naturalAlign, bool isArray) const override;

    bool returnsInMemory(const StructABI &sabi) const override;

    // --- computeSlots -------------------------------------------------------
    // Assign each argument to registers and/or the stack per the System V rules:
    // an integer/SSE scalar takes one register of its bank (else the stack); a
    // <=16-byte struct takes one register per eightbyte if both fit (all-or-nothing,
    // else the whole struct goes on the stack); a >16-byte struct goes on the stack.
    // `returnsMemory` reserves RDI for the hidden return pointer.
    std::vector<std::vector<Slot>> computeSlots(const std::vector<Arg> &args, bool returnsMemory,
                                                int &stackCount) const override;

    // --- legalize -----------------------------------------------------------
    // x86 encoding fixup pass: rewrite instructions that violate x86 encoding
    // constraints. Operates on one function's instruction list in place.
    void legalize(std::vector<std::unique_ptr<Instruction>> &instrs) const override;

  private:
    // Register banks (returned by const-ref from intArgRegs/sseArgRegs).
    const std::vector<RegisterName> intArgRegs_{RegisterName::DI, RegisterName::SI,
                                                RegisterName::DX, RegisterName::CX,
                                                RegisterName::R8, RegisterName::R9};
    const std::vector<RegisterName> sseArgRegs_{
        RegisterName::XMM0, RegisterName::XMM1, RegisterName::XMM2, RegisterName::XMM3,
        RegisterName::XMM4, RegisterName::XMM5, RegisterName::XMM6, RegisterName::XMM7};

    // --- helpers used only by legalize() ------------------------------------

    static bool isImmediate(const Operand &op);

    static bool isData(const Operand &op);

    static bool isMemory(const Operand &op);

    static bool isXmmReg(const Operand &op);

    static bool isLargeImmediate(const Operand &op);

    static std::unique_ptr<Register> reg(RegisterName n, int bytes);

    static std::unique_ptr<Operand> cloneMemory(const Operand *op);

    // Assembly width of an AssemblyType in bytes.
    static int bytesOf(AssemblyType t);
};

} // namespace cc::codegen
