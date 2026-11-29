#pragma once

#include "ir/tac.hpp"
#include "parser/ast.hpp"
#include "semantic/symbol_table.hpp"

#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

class IRGenerator {
public:
    IRGenerator(const TypeRegistry& types);
    TACProgram generate(const Program& prog);

private:
    const TypeRegistry& types_;
    TACProgram tac_;
    TACFunction* cur_func_ = nullptr;
    int temp_counter_ = 0;
    int label_counter_ = 0;

    std::unordered_set<std::string> global_names_;
    std::vector<std::string> break_labels_;
    std::vector<std::string> continue_labels_;

    std::string newTemp(bool is_float = false);
    std::string newLabel(const std::string& prefix = "L");
    std::string internString(const std::string& s);
    std::string formatFloatLit(double v) const;

    void emit(TACInstr ins);
    void emitVarDecl(const VarDecl& vd);
    void emitBlock(const BlockStmt& blk);
    void emitStmt(const Stmt& stmt);

    std::string emitExpr(const Expr& expr);
    std::string emitExprWithWiden(const Expr& expr);
    std::string emitLValueAddr(const Expr& expr);
    std::string emitArrayBaseAddr(const Expr& expr);
    void emitObjectCopy(const std::string& dst_addr, const std::string& src_addr, int byte_size);

    std::string emitCallCommon(const std::string& callee,
                               const std::string& this_ptr,
                               const std::vector<std::unique_ptr<Expr>>& args,
                               const std::vector<bool>& arg_widen,
                               const std::vector<bool>& arg_agg,
                               bool returns_void,
                               bool returns_float);
};

}  // namespace prismcc
