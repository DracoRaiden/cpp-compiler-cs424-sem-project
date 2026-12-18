// =============================================================================
// ast.hpp — Abstract Syntax Tree definitions for PrismCC++ (Phase 2).
//
// Defines the node hierarchy built by the Bison parser (`parser.y`) and shared
// across downstream phases:
//   - Syntactic fields are populated during Phase 2 (Syntax Analysis).
//   - Semantic annotation fields (resolved `SemType`, IR names, layout offsets,
//     mangled callees, widening flags) are populated in place by Phase 3
//     (Semantic Analysis) and consumed by Phase 4/5 (IR & Codegen).
// =============================================================================
#pragma once

#include <memory>
#include <string>
#include <vector>

namespace prismcc {

/// Member visibility inside a `class` (default Private) or `struct` (default Public).
enum class AccessSpec {
    Public,
    Private
};

/// Underlying scalar/special category of a resolved semantic type (`SemType`).
enum class BaseTypeKind {
    Int,
    Float,
    Bool,
    Char,
    Void,
    UserType,
    Pointer,
    StringLit,
    Error      ///< Sentinel used to suppress cascading diagnostics after a type error.
};

/// Resolved semantic type computed in Phase 3 (Semantic Analysis).
///
/// Unlike `TypeRef` (which holds raw parsed syntax such as the textual base name
/// and source location), `SemType` classifies the base kind, normalizes array
/// dimensions and pointer flags, and provides equality/predicate helpers for
/// type checking and IR lowering. Defaults to `Error` until Phase 3 resolves it.
struct SemType {
    BaseTypeKind kind = BaseTypeKind::Error;
    std::string user_type_name;
    int array_dims = 0;      // 0 = scalar, 1 = 1D, 2 = 2D
    int dim1 = 0;            // 0 if unsized array param
    int dim2 = 0;            // second dimension for 2D array or 2D array param
    bool is_array_param = false;
    bool is_pointer = false; // e.g. implicit 'this' pointer

    bool isError() const { return kind == BaseTypeKind::Error; }
    bool isVoid() const { return kind == BaseTypeKind::Void && array_dims == 0 && !is_pointer; }
    bool isArray() const { return array_dims > 0; }
    bool isScalar() const { return array_dims == 0 && !is_pointer; }
    bool isNumericScalar() const {
        return isScalar() && (kind == BaseTypeKind::Int || kind == BaseTypeKind::Float ||
                              kind == BaseTypeKind::Bool || kind == BaseTypeKind::Char);
    }
    bool isIntegralScalar() const {
        return isScalar() && (kind == BaseTypeKind::Int || kind == BaseTypeKind::Bool ||
                              kind == BaseTypeKind::Char);
    }
    bool isFloatScalar() const { return isScalar() && kind == BaseTypeKind::Float; }
    bool isUserObjectScalar() const { return isScalar() && kind == BaseTypeKind::UserType; }

    /// Exact structural comparison (including `is_array_param` and dimensions).
    bool equals(const SemType& o) const {
        return kind == o.kind && user_type_name == o.user_type_name &&
               array_dims == o.array_dims && dim1 == o.dim1 && dim2 == o.dim2 &&
               is_array_param == o.is_array_param && is_pointer == o.is_pointer;
    }

    /// Formats the resolved type in C++-like notation for diagnostics and AST dumps.
    std::string toString() const {
        std::string base;
        switch (kind) {
            case BaseTypeKind::Int:       base = "int"; break;
            case BaseTypeKind::Float:     base = "float"; break;
            case BaseTypeKind::Bool:      base = "bool"; break;
            case BaseTypeKind::Char:      base = "char"; break;
            case BaseTypeKind::Void:      base = "void"; break;
            case BaseTypeKind::UserType:  base = user_type_name; break;
            case BaseTypeKind::Pointer:   base = user_type_name + "*"; break;
            case BaseTypeKind::StringLit: base = "string_lit"; break;
            case BaseTypeKind::Error:     base = "<error>"; break;
        }
        // Avoid duplicating '*' when `kind` already appended it above.
        if (is_pointer && kind != BaseTypeKind::Pointer) base += "*";
        if (array_dims >= 1) {
            if (is_array_param) base += "[]";
            else base += "[" + std::to_string(dim1) + "]";
        }
        if (array_dims == 2) {
            base += "[" + std::to_string(dim2) + "]";
        }
        return base;
    }

    // Convenience factories for common canonical `SemType` instances.
    static SemType makeInt() { SemType t; t.kind = BaseTypeKind::Int; return t; }
    static SemType makeFloat() { SemType t; t.kind = BaseTypeKind::Float; return t; }
    static SemType makeBool() { SemType t; t.kind = BaseTypeKind::Bool; return t; }
    static SemType makeChar() { SemType t; t.kind = BaseTypeKind::Char; return t; }
    static SemType makeVoid() { SemType t; t.kind = BaseTypeKind::Void; return t; }
    static SemType makeStringLit() { SemType t; t.kind = BaseTypeKind::StringLit; return t; }
    static SemType makeError() { SemType t; t.kind = BaseTypeKind::Error; return t; }
    static SemType makeUser(const std::string& name) {
        SemType t;
        t.kind = BaseTypeKind::UserType;
        t.user_type_name = name;
        return t;
    }
    static SemType makeThisPtr(const std::string& cls) {
        SemType t;
        t.kind = BaseTypeKind::Pointer;
        t.user_type_name = cls;
        t.is_pointer = true;
        return t;
    }
};

/// Raw syntactic type reference captured directly by Phase 2 (before lookup).
///
/// Stores the unvalidated `base_name` (built-in keyword or `TOK_TYPE_NAME`) and
/// parsed array extents (up to 2D). Phase 3 resolves each `TypeRef` into a
/// `SemType` and checks whether the referenced type and bounds are valid.
struct TypeRef {
    std::string base_name;
    int array_dims = 0;
    int dim1 = 0;
    int dim2 = 0;
    bool is_array_param = false;
    int line = 1;
    int col = 1;

    /// Formats the syntactic type spelling for AST printer labels.
    std::string toString() const {
        std::string s = base_name;
        if (array_dims >= 1) {
            s += is_array_param ? "[]" : ("[" + std::to_string(dim1) + "]");
        }
        if (array_dims == 2) {
            s += "[" + std::to_string(dim2) + "]";
        }
        return s;
    }
};

/// Polymorphic base for all AST nodes, recording 1-based source coordinates.
struct ASTNode {
    int line = 1;
    int col = 1;
    virtual ~ASTNode() = default;
};

/// Base for all expression nodes; carries Phase 3 type and implicit-cast annotations.
struct Expr : public ASTNode {
    SemType inferred_type;       // Filled by Phase 3 (Error until checked)
    bool widen_to_float = false; // Set by semantic pass when int should widen to float
};

/// Base for all statement nodes.
struct Stmt : public ASTNode {};

// ==================== EXPRESSIONS ====================

/// Literal expressions (integer, floating-point, character, string, boolean).
struct IntLitExpr : public Expr {
    long long value = 0;
};

struct FloatLitExpr : public Expr {
    double value = 0.0;
};

struct CharLitExpr : public Expr {
    char value = 0;
};

struct StrLitExpr : public Expr {
    std::string value;
};

struct BoolLitExpr : public Expr {
    bool value = false;
};

/// Identifier reference (local, global, or implicit `this->member` resolved in Phase 3).
struct IdExpr : public Expr {
    std::string name;
    // Semantic annotations:
    std::string ir_name;
    bool is_global = false;
    bool is_this_member = false;
    int member_offset = 0;
    bool is_array_param = false;
};

/// Unary operator kinds (prefix/postfix inc/dec are distinguished explicitly).
enum class UnaryOp {
    Neg,
    Not,
    PreInc,
    PreDec,
    PostInc,
    PostDec
};

/// Unary prefix or postfix expression (e.g. `-x`, `!x`, `++x`, `x--`).
struct UnaryExpr : public Expr {
    UnaryOp op = UnaryOp::Neg;
    std::unique_ptr<Expr> operand;
};

/// Binary arithmetic, relational, equality, and short-circuit logical operators.
enum class BinaryOp {
    Add, Sub, Mul, Div, Mod,
    Eq, Neq, Lt, Le, Gt, Ge,
    And, Or
};

/// Binary infix expression.
struct BinaryExpr : public Expr {
    BinaryOp op = BinaryOp::Add;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
};

/// Simple and compound assignment operators.
enum class AssignOp {
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign
};

/// Assignment expression; Phase 3 validates that `lhs` is a modifiable lvalue.
struct AssignExpr : public Expr {
    AssignOp op = AssignOp::Assign;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
    int copy_byte_size = 8; // For struct/class value assignment
};

/// Array subscript expression `base[index]` (nested for 2D arrays).
struct IndexExpr : public Expr {
    std::unique_ptr<Expr> base;
    std::unique_ptr<Expr> index;
    // Semantic annotations:
    int element_stride = 8; // bytes per element at this indexing level
    bool result_is_array_view = false; // true when indexing 1st dim of 2D array
};

/// Field access expression `base.member_name`.
struct MemberExpr : public Expr {
    std::unique_ptr<Expr> base;
    std::string member_name;
    // Semantic annotations:
    std::string owner_class;
    int member_offset = 0;
};

/// Free-function or implicit `this->method` call `callee(args...)`.
/// Phase 3 populates `mangled_callee`, `is_this_method`, and per-argument conversion flags.
struct CallExpr : public Expr {
    std::string callee;
    std::vector<std::unique_ptr<Expr>> args;
    // Semantic annotations:
    std::string mangled_callee;
    bool is_this_method = false;
    std::vector<bool> arg_widen_to_float;
    std::vector<bool> arg_is_aggregate_param;
};

/// Explicit member-function call `base.method_name(args...)`.
struct MethodCallExpr : public Expr {
    std::unique_ptr<Expr> base;
    std::string method_name;
    std::vector<std::unique_ptr<Expr>> args;
    // Semantic annotations:
    std::string owner_class;
    std::string mangled_callee;
    std::vector<bool> arg_widen_to_float;
    std::vector<bool> arg_is_aggregate_param;
};

// ==================== STATEMENTS ====================

/// Brace-delimited compound statement `{ ... }` introducing a lexical scope.
struct BlockStmt : public Stmt {
    std::vector<std::unique_ptr<Stmt>> stmts;
};

/// Variable declaration (global, local, or `for`-init), supporting optional `= init`,
/// direct constructor-call syntax `T x(args...)`, `const`, and up to 2D arrays.
/// Phase 3 populates the semantic annotation fields below.
struct VarDecl : public ASTNode {
    TypeRef type;
    std::string name;
    bool is_const = false;
    std::unique_ptr<Expr> init_expr;
    bool is_ctor_call = false;
    std::vector<std::unique_ptr<Expr>> ctor_args;
    // Semantic annotations:
    SemType sem_type;
    std::string ir_name;
    bool is_global = false;
    std::string ctor_mangled_name;
    std::vector<bool> ctor_arg_widen_to_float;
    std::vector<bool> ctor_arg_is_aggregate;
    int byte_size = 8;
};

/// Statement wrapper owning a local `VarDecl`.
struct VarDeclStmt : public Stmt {
    std::unique_ptr<VarDecl> decl;
};

/// Expression statement `expr;` or null statement `;`.
struct ExprStmt : public Stmt {
    std::unique_ptr<Expr> expr; // nullptr for empty ';'
};

/// Conditional `if (cond) then_branch [else else_branch]`.
struct IfStmt : public Stmt {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Stmt> then_branch;
    std::unique_ptr<Stmt> else_branch;
};

/// Loop statements (`while`, `do-while`, and `for`).
struct WhileStmt : public Stmt {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Stmt> body;
};

struct DoWhileStmt : public Stmt {
    std::unique_ptr<Stmt> body;
    std::unique_ptr<Expr> cond;
};

struct ForStmt : public Stmt {
    std::unique_ptr<VarDecl> init_decl;
    std::unique_ptr<Expr> init_expr;
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Expr> update;
    std::unique_ptr<Stmt> body;
};

/// `return [expr];` — `widen_to_float` is set by Phase 3 when returning `int` from `float`.
struct ReturnStmt : public Stmt {
    std::unique_ptr<Expr> expr;
    bool widen_to_float = false;
};

struct BreakStmt : public Stmt {};
struct ContinueStmt : public Stmt {};

/// Single item in a `cout << ...` chain: either `endl` or an arbitrary expression.
struct CoutItem {
    bool is_endl = false;
    std::unique_ptr<Expr> expr;
};

/// Stream output statement `cout << item1 << item2 ...;`.
struct CoutStmt : public Stmt {
    std::vector<CoutItem> items;
};

/// Stream input statement `cin >> target1 >> target2 ...;`.
struct CinStmt : public Stmt {
    std::vector<std::unique_ptr<Expr>> targets;
};

// ==================== DECLARATIONS ====================

/// Function or method parameter declaration (supports unsized 1D/2D array params).
struct ParamDecl : public ASTNode {
    TypeRef type;
    std::string name;
    SemType sem_type;
    std::string ir_name;
    int byte_size = 8;
};

/// Top-level free-function definition.
struct FuncDecl : public ASTNode {
    TypeRef return_type;
    std::string name;
    std::vector<std::unique_ptr<ParamDecl>> params;
    std::unique_ptr<BlockStmt> body;
    SemType sem_return_type;
};

/// Data member of a `class` or `struct`; `offset` and `byte_size` are set by Phase 3.
struct FieldDecl : public ASTNode {
    AccessSpec access = AccessSpec::Public;
    TypeRef type;
    std::string name;
    SemType sem_type;
    int offset = 0;
    int byte_size = 8;
};

/// Member function or constructor of a `class` or `struct`.
struct MethodDecl : public ASTNode {
    AccessSpec access = AccessSpec::Public;
    bool is_constructor = false;
    TypeRef return_type;
    std::string name;
    std::vector<std::unique_ptr<ParamDecl>> params;
    std::unique_ptr<BlockStmt> body;
    SemType sem_return_type;
    std::string mangled_name;
};

/// User-defined `class` (default private) or `struct` (default public) definition.
struct ClassDecl : public ASTNode {
    bool is_struct = false;
    std::string name;
    std::vector<std::unique_ptr<FieldDecl>> fields;
    std::vector<std::unique_ptr<MethodDecl>> methods;
};

/// Discriminator for a `TopLevelDecl` tagged union (`struct` shares `Class`).
enum class TopLevelKind {
    Class,
    Func,
    GlobalVar
};

/// Single top-level translation-unit item (class/struct, function, or global variable).
struct TopLevelDecl {
    TopLevelKind kind = TopLevelKind::Func;
    std::unique_ptr<ClassDecl> class_decl;
    std::unique_ptr<FuncDecl> func_decl;
    std::unique_ptr<VarDecl> var_decl;
};

/// Root AST node representing an entire translation unit; stored in `g_ast_root`.
struct Program : public ASTNode {
    std::vector<TopLevelDecl> decls;
};

// Helpers for readable names
/// Returns the display spelling of a unary operator for diagnostics and AST printing.
inline std::string unaryOpStr(UnaryOp op) {
    switch (op) {
        case UnaryOp::Neg:     return "-";
        case UnaryOp::Not:     return "!";
        case UnaryOp::PreInc:  return "++(pre)";
        case UnaryOp::PreDec:  return "--(pre)";
        case UnaryOp::PostInc: return "++(post)";
        case UnaryOp::PostDec: return "--(post)";
    }
    return "?";
}

/// Returns the display spelling of a binary operator for diagnostics and AST printing.
inline std::string binaryOpStr(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Mod: return "%";
        case BinaryOp::Eq:  return "==";
        case BinaryOp::Neq: return "!=";
        case BinaryOp::Lt:  return "<";
        case BinaryOp::Le:  return "<=";
        case BinaryOp::Gt:  return ">";
        case BinaryOp::Ge:  return ">=";
        case BinaryOp::And: return "&&";
        case BinaryOp::Or:  return "||";
    }
    return "?";
}

/// Returns the display spelling of an assignment operator for diagnostics and AST printing.
inline std::string assignOpStr(AssignOp op) {
    switch (op) {
        case AssignOp::Assign:    return "=";
        case AssignOp::AddAssign: return "+=";
        case AssignOp::SubAssign: return "-=";
        case AssignOp::MulAssign: return "*=";
        case AssignOp::DivAssign: return "/=";
    }
    return "=";
}

}  // namespace prismcc
