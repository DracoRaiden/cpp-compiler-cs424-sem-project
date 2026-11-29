#pragma once

#include <memory>
#include <string>
#include <vector>

namespace prismcc {

enum class AccessSpec {
    Public,
    Private
};

enum class BaseTypeKind {
    Int,
    Float,
    Bool,
    Char,
    Void,
    UserType,
    Pointer,
    StringLit,
    Error
};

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

    bool equals(const SemType& o) const {
        return kind == o.kind && user_type_name == o.user_type_name &&
               array_dims == o.array_dims && dim1 == o.dim1 && dim2 == o.dim2 &&
               is_array_param == o.is_array_param && is_pointer == o.is_pointer;
    }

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

struct TypeRef {
    std::string base_name;
    int array_dims = 0;
    int dim1 = 0;
    int dim2 = 0;
    bool is_array_param = false;
    int line = 1;
    int col = 1;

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

struct ASTNode {
    int line = 1;
    int col = 1;
    virtual ~ASTNode() = default;
};

struct Expr : public ASTNode {
    SemType inferred_type;
    bool widen_to_float = false; // Set by semantic pass when int should widen to float
};

struct Stmt : public ASTNode {};

// ==================== EXPRESSIONS ====================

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

struct IdExpr : public Expr {
    std::string name;
    // Semantic annotations:
    std::string ir_name;
    bool is_global = false;
    bool is_this_member = false;
    int member_offset = 0;
    bool is_array_param = false;
};

enum class UnaryOp {
    Neg,
    Not,
    PreInc,
    PreDec,
    PostInc,
    PostDec
};

struct UnaryExpr : public Expr {
    UnaryOp op = UnaryOp::Neg;
    std::unique_ptr<Expr> operand;
};

enum class BinaryOp {
    Add, Sub, Mul, Div, Mod,
    Eq, Neq, Lt, Le, Gt, Ge,
    And, Or
};

struct BinaryExpr : public Expr {
    BinaryOp op = BinaryOp::Add;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
};

enum class AssignOp {
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign
};

struct AssignExpr : public Expr {
    AssignOp op = AssignOp::Assign;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
    int copy_byte_size = 8; // For struct/class value assignment
};

struct IndexExpr : public Expr {
    std::unique_ptr<Expr> base;
    std::unique_ptr<Expr> index;
    // Semantic annotations:
    int element_stride = 8; // bytes per element at this indexing level
    bool result_is_array_view = false; // true when indexing 1st dim of 2D array
};

struct MemberExpr : public Expr {
    std::unique_ptr<Expr> base;
    std::string member_name;
    // Semantic annotations:
    std::string owner_class;
    int member_offset = 0;
};

struct CallExpr : public Expr {
    std::string callee;
    std::vector<std::unique_ptr<Expr>> args;
    // Semantic annotations:
    std::string mangled_callee;
    bool is_this_method = false;
    std::vector<bool> arg_widen_to_float;
    std::vector<bool> arg_is_aggregate_param;
};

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

struct BlockStmt : public Stmt {
    std::vector<std::unique_ptr<Stmt>> stmts;
};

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

struct VarDeclStmt : public Stmt {
    std::unique_ptr<VarDecl> decl;
};

struct ExprStmt : public Stmt {
    std::unique_ptr<Expr> expr; // nullptr for empty ';'
};

struct IfStmt : public Stmt {
    std::unique_ptr<Expr> cond;
    std::unique_ptr<Stmt> then_branch;
    std::unique_ptr<Stmt> else_branch;
};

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

struct ReturnStmt : public Stmt {
    std::unique_ptr<Expr> expr;
    bool widen_to_float = false;
};

struct BreakStmt : public Stmt {};
struct ContinueStmt : public Stmt {};

struct CoutItem {
    bool is_endl = false;
    std::unique_ptr<Expr> expr;
};

struct CoutStmt : public Stmt {
    std::vector<CoutItem> items;
};

struct CinStmt : public Stmt {
    std::vector<std::unique_ptr<Expr>> targets;
};

// ==================== DECLARATIONS ====================

struct ParamDecl : public ASTNode {
    TypeRef type;
    std::string name;
    SemType sem_type;
    std::string ir_name;
    int byte_size = 8;
};

struct FuncDecl : public ASTNode {
    TypeRef return_type;
    std::string name;
    std::vector<std::unique_ptr<ParamDecl>> params;
    std::unique_ptr<BlockStmt> body;
    SemType sem_return_type;
};

struct FieldDecl : public ASTNode {
    AccessSpec access = AccessSpec::Public;
    TypeRef type;
    std::string name;
    SemType sem_type;
    int offset = 0;
    int byte_size = 8;
};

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

struct ClassDecl : public ASTNode {
    bool is_struct = false;
    std::string name;
    std::vector<std::unique_ptr<FieldDecl>> fields;
    std::vector<std::unique_ptr<MethodDecl>> methods;
};

enum class TopLevelKind {
    Class,
    Func,
    GlobalVar
};

struct TopLevelDecl {
    TopLevelKind kind = TopLevelKind::Func;
    std::unique_ptr<ClassDecl> class_decl;
    std::unique_ptr<FuncDecl> func_decl;
    std::unique_ptr<VarDecl> var_decl;
};

struct Program : public ASTNode {
    std::vector<TopLevelDecl> decls;
};

// Helpers for readable names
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
