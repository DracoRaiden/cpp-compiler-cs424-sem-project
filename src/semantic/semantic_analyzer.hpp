#pragma once

// =============================================================================
// Phase 3: Two-Pass Semantic Analyzer & Memory Layout Engine
//
// Declares SemanticAnalyzer, which executes over the parsed AST in two passes:
//   - Pass 3A: Registers struct/class skeletons, resolves field layouts and
//     mangled method/constructor signatures, registers global function
//     prototypes, and declares global variables.
//   - Pass 3B: Type-checks all method, constructor, and function bodies,
//     annotating AST nodes with resolved types, IR names, offsets, and
//     implicit float-widening flags, and verifies an entry-point `main`.
// =============================================================================

#include "common/diagnostics.hpp"
#include "parser/ast.hpp"
#include "semantic/symbol_table.hpp"

#include <string>
#include <unordered_map>

namespace prismcc {

/// Performs two-pass semantic validation, AST annotation, and memory layout
/// calculation for a PrismCC++ translation unit.
class SemanticAnalyzer {
public:
    SemanticAnalyzer(DiagnosticEngine& diag);

    /// Resets internal state and runs Pass 3A followed by Pass 3B on `prog`.
    /// Returns true if no semantic errors were recorded in `diag_`.
    bool analyze(Program& prog);

    const TypeRegistry& typeRegistry() const { return types_; }
    const SymbolTable& symbolTable() const { return symtab_; }
    const std::unordered_map<std::string, FuncSignature>& functions() const { return funcs_; }

    /// Returns a combined text report of the symbol table and class memory layouts.
    std::string dumpText() const;
    /// Returns a combined JSON object containing `scopes` and `layouts`.
    std::string dumpJson() const;

private:
    DiagnosticEngine& diag_;
    TypeRegistry types_;
    SymbolTable symtab_;
    std::unordered_map<std::string, FuncSignature> funcs_;

    std::string current_class_;    // Non-empty while analyzing a class/struct method or constructor.
    SemType current_return_type_;  // Expected return type of the enclosing function or method.
    int loop_depth_ = 0;           // Nesting depth of enclosing loop bodies; guards `break`/`continue`.

    /// Resolves a syntactic TypeRef to a SemType, validating `void` usage and array dimensions.
    SemType resolveTypeRef(const TypeRef& tr, bool allow_void);
    /// Pass 3A: Registers type skeletons, computes layouts, and records function prototypes and globals.
    void pass3A_RegisterTypesAndPrototypes(Program& prog);
    /// Iteratively computes struct/class field offsets, sizes, and mangled member signatures.
    void computeClassLayouts(Program& prog);
    /// Pass 3B: Type-checks all method, constructor, and function bodies and checks for `main`.
    void pass3B_VerifyBodies(Program& prog);

    void analyzeVarDecl(VarDecl& vd, bool is_global);
    void analyzeMethod(const ClassLayout& cls, MethodDecl& m);
    void analyzeFunc(FuncDecl& f);
    /// Analyzes a block; `create_scope` is false for function/method top-level bodies
    /// so parameters and top-level locals share the same scope.
    void analyzeBlock(BlockStmt& blk, bool create_scope = true);
    void analyzeStmt(Stmt& stmt);
    SemType analyzeExpr(Expr& expr);

    /// Checks whether `e` is an assignable lvalue; optionally reports `const`-ness via `out_is_const`.
    bool isLValue(const Expr* e, bool* out_is_const = nullptr) const;
    /// Validates assignment/init/return compatibility (allows integral -> float widening, rejects narrowing).
    bool checkAssignable(const SemType& target, const SemType& rhs, bool* out_widen,
                         int line, int col, const std::string& ctx);
    /// Validates call-argument compatibility, including array rank/type/`dim2` matching and float widening.
    bool checkArgCompatible(const SemType& param, const SemType& arg, bool* out_widen);
    /// Returns true if `t` is valid in boolean contexts (conditions and logical operators).
    bool isBoolCompatible(const SemType& t) const;
};

}  // namespace prismcc
