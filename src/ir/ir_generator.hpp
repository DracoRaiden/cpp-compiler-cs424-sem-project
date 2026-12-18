/**
 * @file ir_generator.hpp
 * @brief AST-to-TAC lowering driver for Phase 4 of PrismCC++.
 *
 * Declares IRGenerator, which walks a semantically annotated AST (with resolved
 * types, mangled names, member offsets, array strides, and widening flags) and
 * emits a flat, linear TACProgram ready for optimization and code generation.
 */
#pragma once

#include "ir/tac.hpp"
#include "parser/ast.hpp"
#include "semantic/symbol_table.hpp"

#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

/**
 * @brief Lowers a semantically checked AST Program into Three-Address Code (TAC).
 */
class IRGenerator {
public:
    /// Constructs a generator referencing the semantic pass's type registry.
    IRGenerator(const TypeRegistry& types);

    /// Lowers globals, class methods/constructors, and free functions into a TACProgram.
    TACProgram generate(const Program& prog);

private:
    const TypeRegistry& types_;
    TACProgram tac_;
    TACFunction* cur_func_ = nullptr;  ///< Non-owning pointer to the function currently being emitted.
    int temp_counter_ = 0;
    int label_counter_ = 0;

    std::unordered_set<std::string> global_names_;  ///< Tracks emitted global IR names for quick lookup.
    std::vector<std::string> break_labels_;         ///< Stack of enclosing loop exit labels for `break`.
    std::vector<std::string> continue_labels_;      ///< Stack of enclosing loop step/cond labels for `continue`.

    /// Allocates a unique 8-byte temporary ("_tN") and registers it in cur_func_.
    std::string newTemp(bool is_float = false);
    /// Generates a unique control-flow label with the given prefix.
    std::string newLabel(const std::string& prefix = "L");
    /// Deduplicates @p s in tac_.string_literals and returns its "@strN" symbol.
    std::string internString(const std::string& s);
    /// Formats a finite double with a decimal point/exponent so downstream passes distinguish it from ints.
    std::string formatFloatLit(double v) const;

    /// Appends an instruction to cur_func_ (no-op if no function is active).
    void emit(TACInstr ins);
    /// Registers a local slot (if non-global) and emits its initializer assignment, copy, or ctor call.
    void emitVarDecl(const VarDecl& vd);
    /// Emits all non-null statements in a block sequentially.
    void emitBlock(const BlockStmt& blk);
    /// Lowers a statement (control flow, returns, loops, I/O, declarations, or expressions) to TAC.
    void emitStmt(const Stmt& stmt);

    /// Emits an expression and returns the operand name/literal holding its value (or address for arrays).
    std::string emitExpr(const Expr& expr);
    /// Emits an expression and inserts an explicit I2F conversion when expr.widen_to_float is set.
    std::string emitExprWithWiden(const Expr& expr);
    /// Computes and returns an operand holding the runtime memory address of an lvalue expression.
    std::string emitLValueAddr(const Expr& expr);
    /// Returns the base address of an array expression (distinguishing decayed array params from local/global arrays).
    std::string emitArrayBaseAddr(const Expr& expr);
    /// Emits an unrolled sequence of 8-byte LOAD_MEM/STORE_MEM pairs to copy a struct/class value.
    void emitObjectCopy(const std::string& dst_addr, const std::string& src_addr, int byte_size);

    /// Shared lowering for free calls, method calls, and constructors; evaluates all args before emitting PARAMs.
    std::string emitCallCommon(const std::string& callee,
                               const std::string& this_ptr,
                               const std::vector<std::unique_ptr<Expr>>& args,
                               const std::vector<bool>& arg_widen,
                               const std::vector<bool>& arg_agg,
                               bool returns_void,
                               bool returns_float);
};

}  // namespace prismcc
