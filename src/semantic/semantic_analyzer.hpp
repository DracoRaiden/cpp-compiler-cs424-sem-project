#pragma once

#include "common/diagnostics.hpp"
#include "parser/ast.hpp"
#include "semantic/symbol_table.hpp"

#include <string>
#include <unordered_map>

namespace prismcc {

class SemanticAnalyzer {
public:
    SemanticAnalyzer(DiagnosticEngine& diag);

    bool analyze(Program& prog);

    const TypeRegistry& typeRegistry() const { return types_; }
    const SymbolTable& symbolTable() const { return symtab_; }
    const std::unordered_map<std::string, FuncSignature>& functions() const { return funcs_; }

    std::string dumpText() const;
    std::string dumpJson() const;

private:
    DiagnosticEngine& diag_;
    TypeRegistry types_;
    SymbolTable symtab_;
    std::unordered_map<std::string, FuncSignature> funcs_;

    std::string current_class_;
    SemType current_return_type_;
    int loop_depth_ = 0;

    SemType resolveTypeRef(const TypeRef& tr, bool allow_void);
    void pass3A_RegisterTypesAndPrototypes(Program& prog);
    void computeClassLayouts(Program& prog);
    void pass3B_VerifyBodies(Program& prog);

    void analyzeVarDecl(VarDecl& vd, bool is_global);
    void analyzeMethod(const ClassLayout& cls, MethodDecl& m);
    void analyzeFunc(FuncDecl& f);
    void analyzeBlock(BlockStmt& blk, bool create_scope = true);
    void analyzeStmt(Stmt& stmt);
    SemType analyzeExpr(Expr& expr);

    bool isLValue(const Expr* e, bool* out_is_const = nullptr) const;
    bool checkAssignable(const SemType& target, const SemType& rhs, bool* out_widen,
                         int line, int col, const std::string& ctx);
    bool checkArgCompatible(const SemType& param, const SemType& arg, bool* out_widen);
    bool isBoolCompatible(const SemType& t) const;
};

}  // namespace prismcc
