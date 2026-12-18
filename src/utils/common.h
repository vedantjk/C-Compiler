#pragma once

namespace cc
{

enum class UnaryOp
{
    Complement,
    Negate,
    Not,
    Shr
};

enum class BinaryOp
{
    Add,
    Subtract,
    Multiply,
    Divide,
    Remainder,
    BitwiseAnd,
    BitwiseOr,
    BitwiseXor,
    LeftShift,
    RightShift,
    // Codegen-only: logical (shr) right shift for unsigned operands. TACKY
    // keeps BinaryOp::RightShift; codegen lowers it to UnsignedRightShift when
    // the operand type is unsigned.
    UnsignedRightShift,
    Equal,
    NotEqual,
    LessThan,
    LessOrEqual,
    GreaterThan,
    GreaterThanOrEqual,
    DivDouble,
    And,
    Or,
    Xor
};

} // namespace cc
