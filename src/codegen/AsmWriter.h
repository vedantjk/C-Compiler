#pragma once
#include "../utils/common.h"
#include "instructions/operand.h"
#include <iomanip>
#include <ostream>
#include <string>

namespace cc::codegen
{

// ---------------------------------------------------------------------------
// AsmWriter — abstract interface for assembly SYNTAX decisions.
//
// The printer (codegenASTPrinter) owns the structural walk: which operands
// each instruction has and in what order they appear.  Every concrete token
// (register names with their % sigil, size suffixes b/l/q, $N immediates,
// (%rip) and @PLT decorators, section directives, frame sequences) is
// delegated here.  Adding a new target (e.g. Intel/MASM syntax) requires
// only a new subclass — no changes to the printer.
// ---------------------------------------------------------------------------

struct AsmWriter
{
    virtual ~AsmWriter() = default;

    // ---- operand tokens ----------------------------------------------------

    // "%rax", "%eax", "%al", "%xmm0", … (includes the % sigil)
    virtual std::string reg(RegisterName name, int bytes) const = 0;

    // Size suffix character for integer operations: 'b' / 'l' / 'q'.
    // DOUBLE has no integer-size suffix and returns '\0'.
    virtual char suffix(AssemblyType t) const = 0;

    // Immediate operand: "$N"
    virtual std::string immediate(long long value) const = 0;

    // Displacement + base-register memory: "off(%rbase)" or "(%rbase)"
    // The base register is always addressed as 64-bit.
    virtual std::string memory(RegisterName base, int offset) const = 0;

    // RIP-relative data reference: "name(%rip)" or "name+off(%rip)"
    virtual std::string dataRef(const std::string &name, int offset) const = 0;

    // Call target with the appropriate PLT/GOT decoration: "name@PLT"
    virtual std::string callTarget(const std::string &name) const = 0;

    // Local label reference: ".Lid"
    virtual std::string localLabelRef(const std::string &id) const = 0;

    // Local label definition: ".Lid:"
    virtual std::string localLabelDef(const std::string &id) const = 0;

    // ---- instruction tokens ------------------------------------------------

    // cdq / cqo based on type (LONGWORD → cdq, QUADWORD → cqo)
    virtual std::string cdqMnemonic(AssemblyType t) const = 0;

    // movsd (scalar double move)
    virtual std::string movsdMnemonic() const = 0;

    // ucomisd (scalar double compare — unordered, sets ZF/CF)
    virtual std::string ucomisdMnemonic() const = 0;

    // Scalar double arithmetic mnemonic: addsd / subsd / mulsd / divsd / xorpd
    virtual std::string doubleBinaryMnemonic(BinaryOp op) const = 0;

    // cvtsi2sd{l|q}: integer-to-double; suffix is the SOURCE integer width
    virtual std::string cvtsi2sdMnemonic(AssemblyType srcType) const = 0;

    // cvttsd2si{l|q}: double-to-integer (truncating); suffix is DEST integer width
    virtual std::string cvttsd2siMnemonic(AssemblyType dstType) const = 0;

    // leaq — load effective address, always quadword
    virtual std::string leaqMnemonic() const = 0;

    // pushq — push, always quadword
    virtual std::string pushqMnemonic() const = 0;

    // popq — pop, always quadword
    virtual std::string popqMnemonic() const = 0;

    // ---- frame sequences ---------------------------------------------------

    // Emit the function prologue lines (after the label):
    //   pushq %rbp
    //   movq  %rsp, %rbp
    virtual void emitFunctionPrologue(std::ostream &out) const = 0;

    // Emit the return sequence (restores frame + ret), without trailing newline:
    //   movq %rbp, %rsp
    //   popq %rbp
    //   ret
    virtual void emitReturnSequence(std::ostream &out) const = 0;

    // ---- section + data directives -----------------------------------------

    virtual void emitGlobal(std::ostream &out, const std::string &name) const = 0;
    virtual void emitTextSection(std::ostream &out) const = 0;
    virtual void emitDataSection(std::ostream &out) const = 0;
    virtual void emitBssSection(std::ostream &out) const = 0;
    virtual void emitRodataSection(std::ostream &out) const = 0;
    virtual void emitAlign(std::ostream &out, int align) const = 0;

    // Static initializer directives
    virtual void emitInitByte(std::ostream &out, long long val) const = 0;
    virtual void emitInitInt(std::ostream &out, long long val) const = 0;
    virtual void emitInitLong(std::ostream &out, long long val) const = 0;
    virtual void emitInitDouble(std::ostream &out, double val) const = 0;
    virtual void emitInitZero(std::ostream &out, int bytes) const = 0;
    virtual void emitInitString(std::ostream &out, const std::string &body,
                                bool nullTerminated) const = 0;
    virtual void emitInitPointerLabel(std::ostream &out, const std::string &label,
                                      long long offset) const = 0;

    // End-of-file marker (e.g. .note.GNU-stack on ELF targets)
    virtual void emitFileEpilogue(std::ostream &out) const = 0;
};

// ---------------------------------------------------------------------------
// SysVAsmWriter — AT&T syntax, System V / ELF x86-64 ABI.
// This is the only concrete implementation today; a second one can be added
// without touching the printer.
// ---------------------------------------------------------------------------

struct SysVAsmWriter : AsmWriter
{
    // ---- operand tokens ----------------------------------------------------

    std::string reg(RegisterName name, int bytes) const override;

    char suffix(AssemblyType t) const override;

    std::string immediate(long long value) const override;

    std::string memory(RegisterName base, int offset) const override;

    std::string dataRef(const std::string &name, int offset) const override;

    std::string callTarget(const std::string &name) const override;

    std::string localLabelRef(const std::string &id) const override;

    std::string localLabelDef(const std::string &id) const override;

    // ---- instruction tokens ------------------------------------------------

    std::string cdqMnemonic(AssemblyType t) const override;

    std::string movsdMnemonic() const override;

    std::string ucomisdMnemonic() const override;

    std::string doubleBinaryMnemonic(BinaryOp op) const override;

    std::string cvtsi2sdMnemonic(AssemblyType srcType) const override;

    std::string cvttsd2siMnemonic(AssemblyType dstType) const override;

    std::string leaqMnemonic() const override;

    std::string pushqMnemonic() const override;

    std::string popqMnemonic() const override;

    // ---- frame sequences ---------------------------------------------------

    void emitFunctionPrologue(std::ostream &out) const override;

    void emitReturnSequence(std::ostream &out) const override;

    // ---- section + data directives -----------------------------------------

    void emitGlobal(std::ostream &out, const std::string &name) const override;

    void emitTextSection(std::ostream &out) const override;

    void emitDataSection(std::ostream &out) const override;

    void emitBssSection(std::ostream &out) const override;

    void emitRodataSection(std::ostream &out) const override;

    void emitAlign(std::ostream &out, int align) const override;

    void emitInitByte(std::ostream &out, long long val) const override;

    void emitInitInt(std::ostream &out, long long val) const override;

    void emitInitLong(std::ostream &out, long long val) const override;

    void emitInitDouble(std::ostream &out, double val) const override;

    void emitInitZero(std::ostream &out, int bytes) const override;

    void emitInitString(std::ostream &out, const std::string &body,
                        bool nullTerminated) const override;

    void emitInitPointerLabel(std::ostream &out, const std::string &label,
                              long long offset) const override;

    void emitFileEpilogue(std::ostream &out) const override;
};

} // namespace cc::codegen
