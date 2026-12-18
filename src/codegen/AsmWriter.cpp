#include "AsmWriter.h"

namespace cc::codegen
{

// ---- operand tokens ----------------------------------------------------
std::string SysVAsmWriter::reg(RegisterName name, int bytes) const
{
    switch (name)
    {
    case RegisterName::AX:
        if (bytes == 8)
            return "%rax";
        if (bytes == 4)
            return "%eax";
        return "%al";
    case RegisterName::DX:
        if (bytes == 8)
            return "%rdx";
        if (bytes == 4)
            return "%edx";
        return "%dl";
    case RegisterName::CX:
        if (bytes == 8)
            return "%rcx";
        if (bytes == 4)
            return "%ecx";
        return "%cl";
    case RegisterName::DI:
        if (bytes == 8)
            return "%rdi";
        if (bytes == 4)
            return "%edi";
        return "%dil";
    case RegisterName::SI:
        if (bytes == 8)
            return "%rsi";
        if (bytes == 4)
            return "%esi";
        return "%sil";
    case RegisterName::R8:
        if (bytes == 8)
            return "%r8";
        if (bytes == 4)
            return "%r8d";
        return "%r8b";
    case RegisterName::R9:
        if (bytes == 8)
            return "%r9";
        if (bytes == 4)
            return "%r9d";
        return "%r9b";
    case RegisterName::R10:
        if (bytes == 8)
            return "%r10";
        if (bytes == 4)
            return "%r10d";
        return "%r10b";
    case RegisterName::R11:
        if (bytes == 8)
            return "%r11";
        if (bytes == 4)
            return "%r11d";
        return "%r11b";
    case RegisterName::BX:
        if (bytes == 8)
            return "%rbx";
        if (bytes == 4)
            return "%ebx";
        return "%bl";
    case RegisterName::R12:
        if (bytes == 8)
            return "%r12";
        if (bytes == 4)
            return "%r12d";
        return "%r12b";
    case RegisterName::R13:
        if (bytes == 8)
            return "%r13";
        if (bytes == 4)
            return "%r13d";
        return "%r13b";
    case RegisterName::R14:
        if (bytes == 8)
            return "%r14";
        if (bytes == 4)
            return "%r14d";
        return "%r14b";
    case RegisterName::R15:
        if (bytes == 8)
            return "%r15";
        if (bytes == 4)
            return "%r15d";
        return "%r15b";
    // SP and BP are always 64-bit
    case RegisterName::SP:
        return "%rsp";
    case RegisterName::BP:
        return "%rbp";
    // XMM registers: bytes is ignored (no sub-register forms in SSE)
    case RegisterName::XMM0:
        return "%xmm0";
    case RegisterName::XMM1:
        return "%xmm1";
    case RegisterName::XMM2:
        return "%xmm2";
    case RegisterName::XMM3:
        return "%xmm3";
    case RegisterName::XMM4:
        return "%xmm4";
    case RegisterName::XMM5:
        return "%xmm5";
    case RegisterName::XMM6:
        return "%xmm6";
    case RegisterName::XMM7:
        return "%xmm7";
    case RegisterName::XMM8:
        return "%xmm8";
    case RegisterName::XMM9:
        return "%xmm9";
    case RegisterName::XMM10:
        return "%xmm10";
    case RegisterName::XMM11:
        return "%xmm11";
    case RegisterName::XMM12:
        return "%xmm12";
    case RegisterName::XMM13:
        return "%xmm13";
    case RegisterName::XMM14:
        return "%xmm14";
    case RegisterName::XMM15:
        return "%xmm15";
    default:
        return "%??";
    }
}

char SysVAsmWriter::suffix(AssemblyType t) const
{
    if (t == AssemblyType::BYTE)
        return 'b';
    if (t == AssemblyType::QUADWORD)
        return 'q';
    if (t == AssemblyType::LONGWORD)
        return 'l';
    return '\0'; // DOUBLE: no integer size suffix
}

std::string SysVAsmWriter::immediate(long long value) const { return "$" + std::to_string(value); }

std::string SysVAsmWriter::memory(RegisterName base, int offset) const
{
    // Zero displacement is omitted: Memory(BP, 0) → "(%rbp)"
    if (offset != 0)
        return std::to_string(offset) + "(" + reg(base, 8) + ")";
    return "(" + reg(base, 8) + ")";
}

std::string SysVAsmWriter::dataRef(const std::string &name, int offset) const
{
    if (offset != 0)
        return name + "+" + std::to_string(offset) + "(%rip)";
    return name + "(%rip)";
}

std::string SysVAsmWriter::callTarget(const std::string &name) const { return name + "@PLT"; }

std::string SysVAsmWriter::localLabelRef(const std::string &id) const { return ".L" + id; }

std::string SysVAsmWriter::localLabelDef(const std::string &id) const { return ".L" + id + ":"; }

// ---- instruction tokens ------------------------------------------------
std::string SysVAsmWriter::cdqMnemonic(AssemblyType t) const
{
    return t == AssemblyType::QUADWORD ? "cqo" : "cdq";
}

std::string SysVAsmWriter::movsdMnemonic() const { return "movsd"; }

std::string SysVAsmWriter::ucomisdMnemonic() const { return "ucomisd"; }

std::string SysVAsmWriter::doubleBinaryMnemonic(BinaryOp op) const
{
    switch (op)
    {
    case BinaryOp::Add:
        return "addsd";
    case BinaryOp::Subtract:
        return "subsd";
    case BinaryOp::Multiply:
        return "mulsd";
    case BinaryOp::Divide:
        return "divsd";
    case BinaryOp::Xor:
        return "xorpd";
    default:
        return "???sd";
    }
}

std::string SysVAsmWriter::cvtsi2sdMnemonic(AssemblyType srcType) const
{
    return std::string("cvtsi2sd") + suffix(srcType);
}

std::string SysVAsmWriter::cvttsd2siMnemonic(AssemblyType dstType) const
{
    return std::string("cvttsd2si") + suffix(dstType);
}

std::string SysVAsmWriter::leaqMnemonic() const { return "leaq"; }

std::string SysVAsmWriter::pushqMnemonic() const { return "pushq"; }

std::string SysVAsmWriter::popqMnemonic() const { return "popq"; }

// ---- frame sequences ---------------------------------------------------
void SysVAsmWriter::emitFunctionPrologue(std::ostream &out) const
{
    out << "    pushq    %rbp\n";
    out << "    movq    %rsp, %rbp\n";
}

void SysVAsmWriter::emitReturnSequence(std::ostream &out) const
{
    out << "movq    %rbp, %rsp\n";
    out << "    popq    %rbp\n";
    out << "    ret";
}

// ---- section + data directives -----------------------------------------
void SysVAsmWriter::emitGlobal(std::ostream &out, const std::string &name) const
{
    out << "    .globl " << name << "\n";
}

void SysVAsmWriter::emitTextSection(std::ostream &out) const { out << "    .text\n"; }

void SysVAsmWriter::emitDataSection(std::ostream &out) const { out << "    .data\n"; }

void SysVAsmWriter::emitBssSection(std::ostream &out) const { out << "    .bss\n"; }

void SysVAsmWriter::emitRodataSection(std::ostream &out) const { out << "    .section .rodata\n"; }

void SysVAsmWriter::emitAlign(std::ostream &out, int align) const
{
    out << "    .align " << align << "\n";
}

void SysVAsmWriter::emitInitByte(std::ostream &out, long long val) const
{
    out << "    .byte " << val << "\n";
}

void SysVAsmWriter::emitInitInt(std::ostream &out, long long val) const
{
    out << "    .long " << val << "\n";
}

void SysVAsmWriter::emitInitLong(std::ostream &out, long long val) const
{
    out << "    .quad " << val << "\n";
}

void SysVAsmWriter::emitInitDouble(std::ostream &out, double val) const
{
    out << "    .double " << std::setprecision(17) << val << "\n";
}

void SysVAsmWriter::emitInitZero(std::ostream &out, int bytes) const
{
    out << "    .zero " << bytes << "\n";
}

void SysVAsmWriter::emitInitString(std::ostream &out, const std::string &body,
                                   bool nullTerminated) const
{
    out << (nullTerminated ? "    .asciz \"" : "    .ascii \"") << body << "\"\n";
}

void SysVAsmWriter::emitInitPointerLabel(std::ostream &out, const std::string &label,
                                         long long offset) const
{
    // gas accepts `symbol`, `symbol+const`, and `symbol-const` as one
    // relocation-friendly expression; a zero offset stays a bare label.
    if (offset == 0)
        out << "    .quad " << label << "\n";
    else if (offset > 0)
        out << "    .quad " << label << "+" << offset << "\n";
    else
        out << "    .quad " << label << offset << "\n"; // offset carries its own '-'
}

void SysVAsmWriter::emitFileEpilogue(std::ostream &out) const
{
    // Mark the stack non-executable (required for clean SysV/ELF output).
    out << "    .section .note.GNU-stack,\"\",@progbits\n";
}

} // namespace cc::codegen
