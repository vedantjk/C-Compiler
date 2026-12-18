#pragma once

// Umbrella header for all C AST nodes (expressions, statements, top-level
// declarations, and Program). Passes that walk the full AST (parser, semantic
// analyzer, TACKY lowering, debug printer) include this so they are completely
// self-contained regardless of include order.

#include "ASTNodes/ASTNode.h"
#include "ASTNodes/Program.h"
#include "StorageClass.h"

// Expressions
#include "Expressions/AssignExpr.h"
#include "Expressions/BinaryExpr.h"
#include "Expressions/CastExpr.h"
#include "Expressions/Expressions.h"
#include "Expressions/FloatingLiterals.h"
#include "Expressions/FunctionCallExpr.h"
#include "Expressions/InitExpr.h"
#include "Expressions/IntLiterals.h"
#include "Expressions/MemberExpr.h"
#include "Expressions/SizeOfExpr.h"
#include "Expressions/StringLiterals.h"
#include "Expressions/SubscriptExpr.h"
#include "Expressions/TernaryExpr.h"
#include "Expressions/UnaryExpr.h"
#include "Expressions/VariableExpr.h"

// Statements
#include "Statements/BlockStmt.h"
#include "Statements/BreakStmt.h"
#include "Statements/ContinueStmt.h"
#include "Statements/DeclareStmt.h"
#include "Statements/DoWhileStmt.h"
#include "Statements/ExprStmt.h"
#include "Statements/ForStmt.h"
#include "Statements/FunctionDeclStmt.h"
#include "Statements/IfStmt.h"
#include "Statements/ReturnStmt.h"
#include "Statements/Statement.h"
#include "Statements/WhileStmt.h"

// Top-level nodes
#include "TopLevelNodes/Function.h"
#include "TopLevelNodes/StructDecl.h"
#include "TopLevelNodes/TopLevelNode.h"
#include "TopLevelNodes/TypeDecl.h"
#include "TopLevelNodes/VarDecl.h"
