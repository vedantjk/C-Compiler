#pragma once
#include "../../../support/RTTI.h"
#include "../../../utils/common.h"
#include "../../instructions/instructions.h"
#include "../../instructions/val.h"
#include "../ASTNodes/TackyASTNode.h"
#include "../ASTNodes/TackyProgram.h"
#include "../TopLevelNodes/TackyFunction.h"
#include "../TopLevelNodes/TackyStaticVariable.h"

#include <iomanip>
#include <ostream>
#include <stdexcept>
#include <variant>

namespace cc::tacky
{

class TackyDebugPrinter
{
    std::ostream &out;

    void visit(const TackyConstant &c) const { out << c.value; }

    // Tag doubles with a trailing 'd' and full precision so they're distinct from
    // ints and exact in the dump (debug-only output).
    void visit(const TackyFloatingConstant &c) const
    {
        out << std::setprecision(17) << c.value << "d";
    }

    void visit(const TackyVar &v) const { out << v.name; }

    void visit(const TackyVal &val) const
    {
        std::visit([this](const auto &v) { visit(v); }, val);
    }

    void visit(UnaryOp op) const
    {
        if (op == UnaryOp::Complement)
            out << "~";
        else if (op == UnaryOp::Negate)
            out << "-";
        else if (op == UnaryOp::Not)
            out << "!";
    }

    void visit(BinaryOp op) const
    {
        switch (op)
        {
        case BinaryOp::Add:
            out << "+";
            break;
        case BinaryOp::Subtract:
            out << "-";
            break;
        case BinaryOp::Multiply:
            out << "*";
            break;
        case BinaryOp::Divide:
            out << "/";
            break;
        case BinaryOp::Remainder:
            out << "%";
            break;
        case BinaryOp::BitwiseAnd:
            out << "&";
            break;
        case BinaryOp::BitwiseOr:
            out << "|";
            break;
        case BinaryOp::BitwiseXor:
            out << "^";
            break;
        case BinaryOp::LeftShift:
            out << "<<";
            break;
        case BinaryOp::RightShift:
            out << ">>";
            break;
        case BinaryOp::UnsignedRightShift:
            // Codegen-only; TACKY never carries it (it appears only after
            // codegen rewrites an unsigned BinaryOp::RightShift).
            out << ">>";
            break;
        case BinaryOp::Equal:
            out << "==";
            break;
        case BinaryOp::NotEqual:
            out << "!=";
            break;
        case BinaryOp::LessThan:
            out << "<";
            break;
        case BinaryOp::LessOrEqual:
            out << "<=";
            break;
        case BinaryOp::GreaterThan:
            out << ">";
            break;
        case BinaryOp::GreaterThanOrEqual:
            out << ">=";
            break;
        case BinaryOp::DivDouble:
            out << "/";
            break;
        case BinaryOp::And:
            out << "&";
            break;
        case BinaryOp::Or:
            out << "|";
            break;
        case BinaryOp::Xor:
            out << "^";
            break;
        }
    }

    void visit(const TackyReturn &node) const
    {
        out << "return";
        if (node.val.has_value())
        {
            out << " ";
            visit(*node.val);
        }
    }

    void visit(const TackyUnary &node) const
    {
        visit(node.dst);
        out << " = ";
        visit(node.op);
        out << " ";
        visit(node.src);
    }

    void visit(const TackyBinary &node) const
    {
        visit(node.dst);
        out << " = ";
        visit(node.src1);
        out << " ";
        visit(node.op);
        out << " ";
        visit(node.src2);
    }

    void visit(const TackyCopy &node) const
    {
        visit(node.dst);
        out << " = ";
        visit(node.src);
    }

    // Width/representation conversions all share the `dst = <name> src` shape.
    template <typename T> void visitConvert(const T &node, const char *name) const
    {
        visit(node.dst);
        out << " = " << name << " ";
        visit(node.src);
    }

    void visit(const TackyFunctionCall &node) const
    {
        visit(node.dst);
        out << " = call " << node.funcName << "(";
        for (size_t i = 0; i < node.args.size(); ++i)
        {
            if (i != 0)
                out << ", ";
            visit(node.args[i]);
        }
        out << ")";
    }

    void visit(const TackyJump &node) const { out << "jump " << node.identifier; }

    void visit(const TackyJumpIfZero &node) const
    {
        out << "jump_if_zero ";
        visit(node.condition);
        out << ", " << node.identifier;
    }

    void visit(const TackyJumpIfNotZero &node) const
    {
        out << "jump_if_not_zero ";
        visit(node.condition);
        out << ", " << node.identifier;
    }

    void visit(const TackyLabel &node) const { out << node.identifier << ":"; }

    void visit(const TackyGetAddress &node) const
    {
        visit(node.dst);
        out << " = &";
        visit(node.src);
    }

    void visit(const TackyLoad &node) const
    {
        visit(node.dst);
        out << " = load ";
        visit(node.srcPtr);
    }

    void visit(const TackyStore &node) const
    {
        out << "store ";
        visit(node.src);
        out << " -> ";
        visit(node.dstPtr);
    }

    void visit(const TackyCopyToOffset &node) const
    {
        out << "copy_to_offset ";
        visit(node.src);
        out << " -> ";
        visit(node.dst);
        out << "[" << node.offset << "]";
    }

    void visit(const types::StaticInit &init) const
    {
        switch (init.kind)
        {
        case types::StaticInit::Kind::Char:
            out << "i8(" << init.intVal << ")";
            break;
        case types::StaticInit::Kind::Int:
            out << "i32(" << init.intVal << ")";
            break;
        case types::StaticInit::Kind::Long:
            out << "i64(" << init.intVal << ")";
            break;
        case types::StaticInit::Kind::Double:
            out << "double(" << std::setprecision(17) << init.dblVal << ")";
            break;
        case types::StaticInit::Kind::Zero:
            out << "zero(" << init.zeroBytes << ")";
            break;
        case types::StaticInit::Kind::String:
            out << (init.strNull ? "stringz(" : "string(") << init.strVal.size() << " bytes)";
            break;
        case types::StaticInit::Kind::PointerString:
            out << "ptr_string(" << init.strVal.size() << " bytes)";
            break;
        case types::StaticInit::Kind::PointerLabel:
            out << "ptr(" << init.strVal;
            if (init.intVal > 0)
                out << "+" << init.intVal;
            else if (init.intVal < 0)
                out << init.intVal;
            out << ")";
            break;
        }
    }

    void dispatch(const TackyInstruction &node) const
    {
        switch (node.getKind())
        {
        case TackyKind::Return:
            visit(*cast<TackyReturn>(&node));
            return;
        case TackyKind::Unary:
            visit(*cast<TackyUnary>(&node));
            return;
        case TackyKind::Binary:
            visit(*cast<TackyBinary>(&node));
            return;
        case TackyKind::Copy:
            visit(*cast<TackyCopy>(&node));
            return;
        case TackyKind::SignExtend:
            visitConvert(*cast<TackySignExtend>(&node), "sign_extend");
            return;
        case TackyKind::Truncate:
            visitConvert(*cast<TackyTruncate>(&node), "truncate");
            return;
        case TackyKind::ZeroExtend:
            visitConvert(*cast<TackyZeroExtend>(&node), "zero_extend");
            return;
        case TackyKind::DoubleToInt:
            visitConvert(*cast<TackyDoubleToInt>(&node), "double_to_int");
            return;
        case TackyKind::DoubleToUInt:
            visitConvert(*cast<TackyDoubleToUInt>(&node), "double_to_uint");
            return;
        case TackyKind::IntToDouble:
            visitConvert(*cast<TackyIntToDouble>(&node), "int_to_double");
            return;
        case TackyKind::UIntToDouble:
            visitConvert(*cast<TackyUIntToDouble>(&node), "uint_to_double");
            return;
        case TackyKind::FunctionCall:
            visit(*cast<TackyFunctionCall>(&node));
            return;
        case TackyKind::Jump:
            visit(*cast<TackyJump>(&node));
            return;
        case TackyKind::JumpIfZero:
            visit(*cast<TackyJumpIfZero>(&node));
            return;
        case TackyKind::JumpIfNotZero:
            visit(*cast<TackyJumpIfNotZero>(&node));
            return;
        case TackyKind::Label:
            visit(*cast<TackyLabel>(&node));
            return;
        case TackyKind::GetAddress:
            visit(*cast<TackyGetAddress>(&node));
            return;
        case TackyKind::Load:
            visit(*cast<TackyLoad>(&node));
            return;
        case TackyKind::Store:
            visit(*cast<TackyStore>(&node));
            return;
        case TackyKind::CopyToOffset:
            visit(*cast<TackyCopyToOffset>(&node));
            return;
        }
        throw std::runtime_error("TackyDebugPrinter: unknown TackyInstruction kind");
    }

    void visit(const TackyFunction &node) const
    {
        out << "function " << node.name << ":\n";
        for (const auto &instr : node.instructions)
        {
            // Labels print flush-left as block markers; other instructions indent.
            if (!isa<TackyLabel>(instr.get()))
                out << "    ";
            dispatch(*instr);
            out << "\n";
        }
    }

    void visit(const TackyStaticVariable &node) const
    {
        out << (node.global ? "global " : "static ") << node.identifier << " (align " << node.align
            << ") = [";
        for (size_t i = 0; i < node.inits.size(); ++i)
        {
            if (i != 0)
                out << ", ";
            visit(node.inits[i]);
        }
        out << "]\n";
    }

    void visit(const TackyProgram &node) const
    {
        for (const auto &child : node.nodes)
        {
            dispatch(*child);
        }
    }

    void dispatch(const TackyASTNode &node) const
    {
        switch (node.getKind())
        {
        case TackyNodeKind::Program:
            visit(*cast<TackyProgram>(&node));
            return;
        case TackyNodeKind::Function:
            visit(*cast<TackyFunction>(&node));
            return;
        case TackyNodeKind::StaticVariable:
            visit(*cast<TackyStaticVariable>(&node));
            return;
        }
        throw std::runtime_error("TackyDebugPrinter: unknown TackyASTNode kind");
    }

  public:
    explicit TackyDebugPrinter(std::ostream &out_) : out(out_) {}

    void print(const TackyProgram &node) const { dispatch(node); }
};

} // namespace cc::tacky
