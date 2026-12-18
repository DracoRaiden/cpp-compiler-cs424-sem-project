/**
 * @file ir_generator.cpp
 * @brief Implementation of Phase 4 (AST-to-TAC IR Generation) for PrismCC++.
 *
 * Translates semantically analyzed AST nodes into flat TAC quadruples, handling
 * global runtime initialization, OOP method lowering with an implicit `this`
 * parameter, short-circuit booleans, loop control stacks, row-major array
 * addressing, explicit int-to-float widening, and aggregate object copies.
 */
#include "ir/ir_generator.hpp"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace prismcc {

IRGenerator::IRGenerator(const TypeRegistry& types) : types_(types) {}

std::string IRGenerator::newTemp(bool is_float) {
    std::string name = "_t" + std::to_string(temp_counter_++);
    if (cur_func_) {
        cur_func_->ensureLocal(name, is_float, 8);
    }
    return name;
}

std::string IRGenerator::newLabel(const std::string& prefix) {
    return prefix + std::to_string(label_counter_++);
}

std::string IRGenerator::internString(const std::string& s) {
    for (size_t i = 0; i < tac_.string_literals.size(); ++i) {
        if (tac_.string_literals[i] == s) {
            return "@str" + std::to_string(i);
        }
    }
    size_t idx = tac_.string_literals.size();
    tac_.string_literals.push_back(s);
    return "@str" + std::to_string(idx);
}

std::string IRGenerator::formatFloatLit(double v) const {
    // Clamp non-finite values to 0.0 to avoid emitting invalid assembly constants.
    if (std::isnan(v) || std::isinf(v)) return "0.0";
    std::ostringstream oss;
    oss << std::setprecision(15) << v;
    std::string s = oss.str();
    // Ensure whole-number doubles keep ".0" so codegen treats them as float literals.
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

void IRGenerator::emit(TACInstr ins) {
    if (cur_func_) {
        cur_func_->instrs.push_back(std::move(ins));
    }
}

TACProgram IRGenerator::generate(const Program& prog) {
    tac_ = TACProgram();
    temp_counter_ = 0;
    label_counter_ = 0;
    global_names_.clear();

    // 1. Collect globals and build __global_init if any global needs runtime init
    std::vector<const VarDecl*> global_inits;
    for (const auto& d : prog.decls) {
        if (d.kind == TopLevelKind::GlobalVar && d.var_decl) {
            const VarDecl& vd = *d.var_decl;
            TACGlobalInfo gi;
            gi.name = vd.ir_name;
            gi.is_float = (vd.sem_type.isScalar() && vd.sem_type.kind == BaseTypeKind::Float);
            gi.byte_size = vd.byte_size;
            tac_.globals.push_back(gi);
            global_names_.insert(gi.name);
            if (vd.init_expr || (vd.is_ctor_call && !vd.ctor_mangled_name.empty())) {
                global_inits.push_back(&vd);
            }
        }
    }

    bool has_global_init = !global_inits.empty();
    if (has_global_init) {
        TACFunction init_fn;
        init_fn.name = "__global_init";
        tac_.functions.push_back(std::move(init_fn));
        cur_func_ = &tac_.functions.back();
        for (const VarDecl* vd : global_inits) {
            emitVarDecl(*vd);
        }
        TACInstr ret;
        ret.op = TACOp::RETURN;
        emit(ret);
        cur_func_ = nullptr;
    }

    // 2. Lower class constructors & methods (parameter 0 is always the hidden `this` pointer)
    for (const auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Class && d.class_decl) {
            const ClassDecl& cls = *d.class_decl;
            for (const auto& m : cls.methods) {
                TACFunction fn;
                fn.name = m->mangled_name;
                fn.return_is_float = (m->sem_return_type.kind == BaseTypeKind::Float);

                TACVarInfo this_p;
                this_p.name = "this";
                this_p.is_float = false;
                this_p.byte_size = 8;
                fn.params.push_back(this_p);

                for (const auto& p : m->params) {
                    TACVarInfo pv;
                    pv.name = p->ir_name;
                    pv.is_float = (p->sem_type.isScalar() && p->sem_type.kind == BaseTypeKind::Float);
                    pv.byte_size = p->byte_size;
                    pv.is_aggregate_param = p->sem_type.isUserObjectScalar();
                    fn.params.push_back(pv);
                }

                tac_.functions.push_back(std::move(fn));
                cur_func_ = &tac_.functions.back();
                if (m->body) emitBlock(*m->body);

                // Guarantee every method/constructor ends with a RETURN for fall-through void paths.
                if (cur_func_->instrs.empty() || cur_func_->instrs.back().op != TACOp::RETURN) {
                    TACInstr ret;
                    ret.op = TACOp::RETURN;
                    emit(ret);
                }
                cur_func_ = nullptr;
            }
        }
    }

    // 3. Lower global functions
    for (const auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Func && d.func_decl) {
            const FuncDecl& f = *d.func_decl;
            TACFunction fn;
            fn.name = f.name;
            fn.return_is_float = (f.sem_return_type.kind == BaseTypeKind::Float);

            for (const auto& p : f.params) {
                TACVarInfo pv;
                pv.name = p->ir_name;
                pv.is_float = (p->sem_type.isScalar() && p->sem_type.kind == BaseTypeKind::Float);
                pv.byte_size = p->byte_size;
                pv.is_aggregate_param = p->sem_type.isUserObjectScalar();
                fn.params.push_back(pv);
            }

            tac_.functions.push_back(std::move(fn));
            cur_func_ = &tac_.functions.back();

            // Invoke synthesized __global_init before any user code in main runs.
            if (f.name == "main" && has_global_init) {
                TACInstr init_call;
                init_call.op = TACOp::CALL;
                init_call.src1 = "__global_init";
                init_call.arg_count = 0;
                init_call.comment = "initialize globals";
                emit(init_call);
            }

            if (f.body) emitBlock(*f.body);

            // Guarantee a trailing RETURN; C++ implicitly returns 0 from main().
            if (cur_func_->instrs.empty() || cur_func_->instrs.back().op != TACOp::RETURN) {
                TACInstr ret;
                ret.op = TACOp::RETURN;
                if (f.name == "main") {
                    ret.src1 = "0";
                }
                emit(ret);
            }
            cur_func_ = nullptr;
        }
    }

    return tac_;
}

void IRGenerator::emitVarDecl(const VarDecl& vd) {
    bool is_float = (vd.sem_type.isScalar() && vd.sem_type.kind == BaseTypeKind::Float);
    if (!vd.is_global) {
        cur_func_->ensureLocal(vd.ir_name, is_float, vd.byte_size);
    }

    if (vd.init_expr) {
        if (vd.sem_type.isUserObjectScalar()) {
            std::string dst_addr = newTemp(false);
            TACInstr ao;
            ao.op = TACOp::ADDR_OF;
            ao.dst = dst_addr;
            ao.src1 = vd.ir_name;
            emit(ao);
            std::string src_addr = emitLValueAddr(*vd.init_expr);
            emitObjectCopy(dst_addr, src_addr, vd.byte_size);
        } else {
            std::string val = emitExprWithWiden(*vd.init_expr);
            TACInstr ins;
            ins.op = TACOp::ASSIGN;
            ins.dst = vd.ir_name;
            ins.src1 = val;
            ins.is_float = is_float;
            emit(ins);
        }
    } else if (vd.is_ctor_call && !vd.ctor_mangled_name.empty()) {
        std::string obj_addr = newTemp(false);
        TACInstr ao;
        ao.op = TACOp::ADDR_OF;
        ao.dst = obj_addr;
        ao.src1 = vd.ir_name;
        ao.comment = "constructor &(" + vd.name + ")";
        emit(ao);

        emitCallCommon(vd.ctor_mangled_name, obj_addr, vd.ctor_args,
                       vd.ctor_arg_widen_to_float, vd.ctor_arg_is_aggregate,
                       true, false);
    }
}

void IRGenerator::emitBlock(const BlockStmt& blk) {
    for (const auto& s : blk.stmts) {
        if (s) emitStmt(*s);
    }
}

void IRGenerator::emitStmt(const Stmt& stmt) {
    if (auto* s = dynamic_cast<const BlockStmt*>(&stmt)) {
        emitBlock(*s);
    } else if (auto* s = dynamic_cast<const VarDeclStmt*>(&stmt)) {
        if (s->decl) emitVarDecl(*s->decl);
    } else if (auto* s = dynamic_cast<const ExprStmt*>(&stmt)) {
        if (s->expr) emitExpr(*s->expr);
    } else if (auto* s = dynamic_cast<const IfStmt*>(&stmt)) {
        std::string cond = emitExpr(*s->cond);
        std::string l_else = newLabel("L_else_");
        std::string l_end = newLabel("L_endif_");
        TACInstr jf;
        jf.op = TACOp::IF_FALSE;
        jf.src1 = cond;
        jf.dst = s->else_branch ? l_else : l_end;
        jf.is_float = (s->cond->inferred_type.kind == BaseTypeKind::Float);
        emit(jf);

        emitStmt(*s->then_branch);
        if (s->else_branch) {
            TACInstr gt;
            gt.op = TACOp::GOTO;
            gt.dst = l_end;
            emit(gt);

            TACInstr le;
            le.op = TACOp::LABEL;
            le.dst = l_else;
            emit(le);

            emitStmt(*s->else_branch);
        }
        TACInstr lend;
        lend.op = TACOp::LABEL;
        lend.dst = l_end;
        emit(lend);
    } else if (auto* s = dynamic_cast<const WhileStmt*>(&stmt)) {
        std::string l_cond = newLabel("L_while_cond_");
        std::string l_end = newLabel("L_while_end_");

        TACInstr lc;
        lc.op = TACOp::LABEL;
        lc.dst = l_cond;
        emit(lc);

        std::string cond = emitExpr(*s->cond);
        TACInstr jf;
        jf.op = TACOp::IF_FALSE;
        jf.src1 = cond;
        jf.dst = l_end;
        jf.is_float = (s->cond->inferred_type.kind == BaseTypeKind::Float);
        emit(jf);

        break_labels_.push_back(l_end);
        continue_labels_.push_back(l_cond);
        emitStmt(*s->body);
        continue_labels_.pop_back();
        break_labels_.pop_back();

        TACInstr gt;
        gt.op = TACOp::GOTO;
        gt.dst = l_cond;
        emit(gt);

        TACInstr le;
        le.op = TACOp::LABEL;
        le.dst = l_end;
        emit(le);
    } else if (auto* s = dynamic_cast<const DoWhileStmt*>(&stmt)) {
        std::string l_body = newLabel("L_do_body_");
        std::string l_cond = newLabel("L_do_cond_");
        std::string l_end = newLabel("L_do_end_");

        TACInstr lb;
        lb.op = TACOp::LABEL;
        lb.dst = l_body;
        emit(lb);

        // `continue` jumps to the condition check (not the body) so the loop test still executes.
        break_labels_.push_back(l_end);
        continue_labels_.push_back(l_cond);
        emitStmt(*s->body);
        continue_labels_.pop_back();
        break_labels_.pop_back();

        TACInstr lc;
        lc.op = TACOp::LABEL;
        lc.dst = l_cond;
        emit(lc);

        std::string cond = emitExpr(*s->cond);
        TACInstr jt;
        jt.op = TACOp::IF_TRUE;
        jt.src1 = cond;
        jt.dst = l_body;
        jt.is_float = (s->cond->inferred_type.kind == BaseTypeKind::Float);
        emit(jt);

        TACInstr le;
        le.op = TACOp::LABEL;
        le.dst = l_end;
        emit(le);
    } else if (auto* s = dynamic_cast<const ForStmt*>(&stmt)) {
        if (s->init_decl) emitVarDecl(*s->init_decl);
        else if (s->init_expr) emitExpr(*s->init_expr);

        std::string l_cond = newLabel("L_for_cond_");
        std::string l_upd = newLabel("L_for_upd_");
        std::string l_end = newLabel("L_for_end_");

        TACInstr lc;
        lc.op = TACOp::LABEL;
        lc.dst = l_cond;
        emit(lc);

        if (s->cond) {
            std::string cond = emitExpr(*s->cond);
            TACInstr jf;
            jf.op = TACOp::IF_FALSE;
            jf.src1 = cond;
            jf.dst = l_end;
            jf.is_float = (s->cond->inferred_type.kind == BaseTypeKind::Float);
            emit(jf);
        }

        // `continue` jumps to the update step before re-checking the loop condition.
        break_labels_.push_back(l_end);
        continue_labels_.push_back(l_upd);
        emitStmt(*s->body);
        continue_labels_.pop_back();
        break_labels_.pop_back();

        TACInstr lu;
        lu.op = TACOp::LABEL;
        lu.dst = l_upd;
        emit(lu);

        if (s->update) emitExpr(*s->update);

        TACInstr gt;
        gt.op = TACOp::GOTO;
        gt.dst = l_cond;
        emit(gt);

        TACInstr le;
        le.op = TACOp::LABEL;
        le.dst = l_end;
        emit(le);
    } else if (auto* s = dynamic_cast<const ReturnStmt*>(&stmt)) {
        TACInstr ret;
        ret.op = TACOp::RETURN;
        if (s->expr) {
            std::string v = emitExpr(*s->expr);
            if (s->widen_to_float) {
                // Convert integer return expression to f64 to match the function's return type.
                std::string fv = newTemp(true);
                TACInstr cv;
                cv.op = TACOp::I2F;
                cv.dst = fv;
                cv.src1 = v;
                cv.is_float = true;
                emit(cv);
                v = fv;
            }
            ret.src1 = v;
            ret.is_float = cur_func_->return_is_float;
        }
        emit(ret);
    } else if (dynamic_cast<const BreakStmt*>(&stmt)) {
        if (!break_labels_.empty()) {
            TACInstr gt;
            gt.op = TACOp::GOTO;
            gt.dst = break_labels_.back();
            emit(gt);
        }
    } else if (dynamic_cast<const ContinueStmt*>(&stmt)) {
        if (!continue_labels_.empty()) {
            TACInstr gt;
            gt.op = TACOp::GOTO;
            gt.dst = continue_labels_.back();
            emit(gt);
        }
    } else if (auto* s = dynamic_cast<const CoutStmt*>(&stmt)) {
        for (const auto& item : s->items) {
            if (item.is_endl) {
                TACInstr ins;
                ins.op = TACOp::PRINT_NL;
                emit(ins);
            } else if (auto* sl = dynamic_cast<const StrLitExpr*>(item.expr.get())) {
                TACInstr ins;
                ins.op = TACOp::PRINT_STR;
                ins.src1 = internString(sl->value);
                emit(ins);
            } else if (item.expr) {
                std::string v = emitExpr(*item.expr);
                TACInstr ins;
                if (item.expr->inferred_type.kind == BaseTypeKind::Float) {
                    ins.op = TACOp::PRINT_FLOAT;
                    ins.is_float = true;
                } else if (item.expr->inferred_type.kind == BaseTypeKind::Char) {
                    ins.op = TACOp::PRINT_CHAR;
                } else {
                    ins.op = TACOp::PRINT_INT;
                }
                ins.src1 = v;
                emit(ins);
            }
        }
    } else if (auto* s = dynamic_cast<const CinStmt*>(&stmt)) {
        for (const auto& tgt : s->targets) {
            std::string addr = emitLValueAddr(*tgt);
            TACInstr ins;
            if (tgt->inferred_type.kind == BaseTypeKind::Float) {
                ins.op = TACOp::READ_FLOAT;
            } else if (tgt->inferred_type.kind == BaseTypeKind::Char) {
                ins.op = TACOp::READ_CHAR;
            } else {
                ins.op = TACOp::READ_INT;
            }
            ins.src1 = addr;
            emit(ins);
        }
    }
}

std::string IRGenerator::emitExprWithWiden(const Expr& expr) {
    std::string v = emitExpr(expr);
    if (expr.widen_to_float) {
        std::string fv = newTemp(true);
        TACInstr cv;
        cv.op = TACOp::I2F;
        cv.dst = fv;
        cv.src1 = v;
        cv.is_float = true;
        emit(cv);
        return fv;
    }
    return v;
}

std::string IRGenerator::emitArrayBaseAddr(const Expr& expr) {
    if (auto* id = dynamic_cast<const IdExpr*>(&expr)) {
        // Array parameters already hold the decayed pointer value rather than the storage itself.
        if (id->is_array_param) {
            return id->ir_name;
        }
        return emitLValueAddr(expr);
    }
    if (auto* idx = dynamic_cast<const IndexExpr*>(&expr)) {
        // First index of a 2D array already evaluates to an interior pointer
        return emitLValueAddr(*idx);
    }
    return emitLValueAddr(expr);
}

std::string IRGenerator::emitLValueAddr(const Expr& expr) {
    if (auto* id = dynamic_cast<const IdExpr*>(&expr)) {
        if (id->is_this_member) {
            if (id->member_offset == 0) {
                return "this";
            }
            std::string t = newTemp(false);
            TACInstr add;
            add.op = TACOp::ADD;
            add.dst = t;
            add.src1 = "this";
            add.src2 = std::to_string(id->member_offset);
            add.comment = "this->" + id->name;
            emit(add);
            return t;
        }
        if (id->is_array_param) {
            return id->ir_name;
        }
        std::string t = newTemp(false);
        TACInstr ao;
        ao.op = TACOp::ADDR_OF;
        ao.dst = t;
        ao.src1 = id->ir_name;
        emit(ao);
        return t;
    }

    if (auto* idx = dynamic_cast<const IndexExpr*>(&expr)) {
        // Row-major addressing: addr = base + index * element_stride (for 2D rows, stride is row width in bytes).
        std::string base = emitArrayBaseAddr(*idx->base);
        std::string index_val = emitExpr(*idx->index);
        std::string off = newTemp(false);
        TACInstr mul;
        mul.op = TACOp::MUL;
        mul.dst = off;
        mul.src1 = index_val;
        mul.src2 = std::to_string(idx->element_stride);
        emit(mul);

        std::string addr = newTemp(false);
        TACInstr add;
        add.op = TACOp::ADD;
        add.dst = addr;
        add.src1 = base;
        add.src2 = off;
        emit(add);
        return addr;
    }

    if (auto* mem = dynamic_cast<const MemberExpr*>(&expr)) {
        std::string base = emitLValueAddr(*mem->base);
        if (mem->member_offset == 0) return base;
        std::string addr = newTemp(false);
        TACInstr add;
        add.op = TACOp::ADD;
        add.dst = addr;
        add.src1 = base;
        add.src2 = std::to_string(mem->member_offset);
        add.comment = "." + mem->member_name;
        emit(add);
        return addr;
    }

    // Fallback (should not happen for valid lvalues)
    return emitExpr(expr);
}

void IRGenerator::emitObjectCopy(const std::string& dst_addr, const std::string& src_addr, int byte_size) {
    // All struct/class fields are 8-byte aligned slots, so copy as unrolled 8-byte qwords.
    for (int off = 0; off < byte_size; off += 8) {
        std::string s_ptr = src_addr;
        std::string d_ptr = dst_addr;
        if (off > 0) {
            s_ptr = newTemp(false);
            TACInstr sa;
            sa.op = TACOp::ADD;
            sa.dst = s_ptr;
            sa.src1 = src_addr;
            sa.src2 = std::to_string(off);
            emit(sa);

            d_ptr = newTemp(false);
            TACInstr da;
            da.op = TACOp::ADD;
            da.dst = d_ptr;
            da.src1 = dst_addr;
            da.src2 = std::to_string(off);
            emit(da);
        }
        std::string val = newTemp(false);
        TACInstr ld;
        ld.op = TACOp::LOAD_MEM;
        ld.dst = val;
        ld.src1 = s_ptr;
        emit(ld);

        TACInstr st;
        st.op = TACOp::STORE_MEM;
        st.dst = d_ptr;
        st.src1 = val;
        emit(st);
    }
}

std::string IRGenerator::emitCallCommon(const std::string& callee,
                                        const std::string& this_ptr,
                                        const std::vector<std::unique_ptr<Expr>>& args,
                                        const std::vector<bool>& arg_widen,
                                        const std::vector<bool>& arg_agg,
                                        bool returns_void,
                                        bool returns_float) {
    struct PreparedArg {
        std::string val;
        bool is_float = false;
    };
    // Evaluate every argument into a temporary *before* emitting any PARAM so that
    // nested calls (e.g., f(g(1), h(2))) cannot interleave their PARAM sequences.
    std::vector<PreparedArg> prepared;

    if (!this_ptr.empty()) {
        prepared.push_back({this_ptr, false});
    }

    for (size_t i = 0; i < args.size(); ++i) {
        bool is_agg = (i < arg_agg.size() && arg_agg[i]);
        if (is_agg) {
            // Struct/class arguments are passed by address (matching is_aggregate_param).
            prepared.push_back({emitLValueAddr(*args[i]), false});
        } else if (args[i]->inferred_type.isArray()) {
            prepared.push_back({emitArrayBaseAddr(*args[i]), false});
        } else {
            std::string av = emitExpr(*args[i]);
            bool widen = (i < arg_widen.size() && arg_widen[i]);
            bool is_f = (args[i]->inferred_type.kind == BaseTypeKind::Float);
            if (widen) {
                std::string fv = newTemp(true);
                TACInstr cv;
                cv.op = TACOp::I2F;
                cv.dst = fv;
                cv.src1 = av;
                cv.is_float = true;
                emit(cv);
                av = fv;
                is_f = true;
            }
            prepared.push_back({av, is_f});
        }
    }

    // Emit PARAMs contiguously right before CALL so codegen sees a single argument run.
    for (const auto& pa : prepared) {
        TACInstr p;
        p.op = TACOp::PARAM;
        p.src1 = pa.val;
        p.is_float = pa.is_float;
        emit(p);
    }

    TACInstr call;
    call.op = TACOp::CALL;
    call.src1 = callee;
    call.arg_count = static_cast<int>(prepared.size());
    call.is_float = returns_float;
    if (!returns_void) {
        call.dst = newTemp(returns_float);
    }
    emit(call);
    return call.dst;
}

std::string IRGenerator::emitExpr(const Expr& expr) {
    if (auto* x = dynamic_cast<const IntLitExpr*>(&expr)) {
        return std::to_string(x->value);
    }
    if (auto* x = dynamic_cast<const FloatLitExpr*>(&expr)) {
        return formatFloatLit(x->value);
    }
    if (auto* x = dynamic_cast<const CharLitExpr*>(&expr)) {
        return std::to_string(static_cast<int>(x->value));
    }
    if (auto* x = dynamic_cast<const BoolLitExpr*>(&expr)) {
        return x->value ? "1" : "0";
    }
    if (auto* x = dynamic_cast<const StrLitExpr*>(&expr)) {
        return internString(x->value);
    }

    if (auto* id = dynamic_cast<const IdExpr*>(&expr)) {
        if (id->inferred_type.isArray()) {
            return emitArrayBaseAddr(*id);
        }
        if (id->is_this_member) {
            std::string addr = emitLValueAddr(*id);
            bool is_f = (id->inferred_type.kind == BaseTypeKind::Float);
            std::string t = newTemp(is_f);
            TACInstr ld;
            ld.op = TACOp::LOAD_MEM;
            ld.dst = t;
            ld.src1 = addr;
            ld.is_float = is_f;
            emit(ld);
            return t;
        }
        return id->ir_name;
    }

    if (auto* idx = dynamic_cast<const IndexExpr*>(&expr)) {
        std::string addr = emitLValueAddr(*idx);
        if (idx->result_is_array_view) {
            // Partial indexing of a 2D array (e.g., a[i]) yields the row's address, not a scalar load.
            return addr;
        }
        bool is_f = (idx->inferred_type.kind == BaseTypeKind::Float);
        std::string t = newTemp(is_f);
        TACInstr ld;
        ld.op = TACOp::LOAD_MEM;
        ld.dst = t;
        ld.src1 = addr;
        ld.is_float = is_f;
        emit(ld);
        return t;
    }

    if (auto* mem = dynamic_cast<const MemberExpr*>(&expr)) {
        std::string addr = emitLValueAddr(*mem);
        if (mem->inferred_type.isArray()) {
            return addr;
        }
        bool is_f = (mem->inferred_type.kind == BaseTypeKind::Float);
        std::string t = newTemp(is_f);
        TACInstr ld;
        ld.op = TACOp::LOAD_MEM;
        ld.dst = t;
        ld.src1 = addr;
        ld.is_float = is_f;
        emit(ld);
        return t;
    }

    if (auto* un = dynamic_cast<const UnaryExpr*>(&expr)) {
        if (un->op == UnaryOp::Neg) {
            std::string v = emitExpr(*un->operand);
            bool is_f = (un->inferred_type.kind == BaseTypeKind::Float);
            std::string t = newTemp(is_f);
            TACInstr ins;
            ins.op = TACOp::NEG;
            ins.dst = t;
            ins.src1 = v;
            ins.is_float = is_f;
            emit(ins);
            return t;
        }
        if (un->op == UnaryOp::Not) {
            std::string v = emitExpr(*un->operand);
            std::string t = newTemp(false);
            TACInstr ins;
            ins.op = TACOp::NOT;
            ins.dst = t;
            ins.src1 = v;
            ins.is_float = (un->operand->inferred_type.kind == BaseTypeKind::Float);
            emit(ins);
            return t;
        }

        // ++ / --
        bool is_inc = (un->op == UnaryOp::PreInc || un->op == UnaryOp::PostInc);
        bool is_pre = (un->op == UnaryOp::PreInc || un->op == UnaryOp::PreDec);
        bool is_f = (un->inferred_type.kind == BaseTypeKind::Float);
        std::string one = is_f ? "1.0" : "1";

        if (auto* id = dynamic_cast<const IdExpr*>(un->operand.get())) {
            if (!id->is_this_member) {
                std::string ret_val;
                if (!is_pre) {
                    ret_val = newTemp(is_f);
                    TACInstr cp;
                    cp.op = TACOp::ASSIGN;
                    cp.dst = ret_val;
                    cp.src1 = id->ir_name;
                    cp.is_float = is_f;
                    emit(cp);
                }
                std::string next = newTemp(is_f);
                TACInstr arith;
                arith.op = is_inc ? TACOp::ADD : TACOp::SUB;
                arith.dst = next;
                arith.src1 = id->ir_name;
                arith.src2 = one;
                arith.is_float = is_f;
                emit(arith);

                TACInstr wr;
                wr.op = TACOp::ASSIGN;
                wr.dst = id->ir_name;
                wr.src1 = next;
                wr.is_float = is_f;
                emit(wr);
                return is_pre ? next : ret_val;
            }
        }

        std::string addr = emitLValueAddr(*un->operand);
        std::string old_val = newTemp(is_f);
        TACInstr ld;
        ld.op = TACOp::LOAD_MEM;
        ld.dst = old_val;
        ld.src1 = addr;
        ld.is_float = is_f;
        emit(ld);

        std::string next = newTemp(is_f);
        TACInstr arith;
        arith.op = is_inc ? TACOp::ADD : TACOp::SUB;
        arith.dst = next;
        arith.src1 = old_val;
        arith.src2 = one;
        arith.is_float = is_f;
        emit(arith);

        TACInstr st;
        st.op = TACOp::STORE_MEM;
        st.dst = addr;
        st.src1 = next;
        st.is_float = is_f;
        emit(st);
        return is_pre ? next : old_val;
    }

    if (auto* bin = dynamic_cast<const BinaryExpr*>(&expr)) {
        // Short-circuit && and ||: skip RHS when LHS already determines the 0/1 result.
        if (bin->op == BinaryOp::And) {
            std::string res = newTemp(false);
            std::string l_false = newLabel("L_and_false_");
            std::string l_end = newLabel("L_and_end_");

            std::string lval = emitExpr(*bin->lhs);
            TACInstr jf1;
            jf1.op = TACOp::IF_FALSE;
            jf1.src1 = lval;
            jf1.dst = l_false;
            jf1.is_float = (bin->lhs->inferred_type.kind == BaseTypeKind::Float);
            emit(jf1);

            std::string rval = emitExpr(*bin->rhs);
            TACInstr jf2;
            jf2.op = TACOp::IF_FALSE;
            jf2.src1 = rval;
            jf2.dst = l_false;
            jf2.is_float = (bin->rhs->inferred_type.kind == BaseTypeKind::Float);
            emit(jf2);

            TACInstr t1; t1.op = TACOp::ASSIGN; t1.dst = res; t1.src1 = "1"; emit(t1);
            TACInstr gt; gt.op = TACOp::GOTO; gt.dst = l_end; emit(gt);
            TACInstr lf; lf.op = TACOp::LABEL; lf.dst = l_false; emit(lf);
            TACInstr t0; t0.op = TACOp::ASSIGN; t0.dst = res; t0.src1 = "0"; emit(t0);
            TACInstr le; le.op = TACOp::LABEL; le.dst = l_end; emit(le);
            return res;
        }
        if (bin->op == BinaryOp::Or) {
            std::string res = newTemp(false);
            std::string l_true = newLabel("L_or_true_");
            std::string l_end = newLabel("L_or_end_");

            std::string lval = emitExpr(*bin->lhs);
            TACInstr jt1;
            jt1.op = TACOp::IF_TRUE;
            jt1.src1 = lval;
            jt1.dst = l_true;
            jt1.is_float = (bin->lhs->inferred_type.kind == BaseTypeKind::Float);
            emit(jt1);

            std::string rval = emitExpr(*bin->rhs);
            TACInstr jt2;
            jt2.op = TACOp::IF_TRUE;
            jt2.src1 = rval;
            jt2.dst = l_true;
            jt2.is_float = (bin->rhs->inferred_type.kind == BaseTypeKind::Float);
            emit(jt2);

            TACInstr t0; t0.op = TACOp::ASSIGN; t0.dst = res; t0.src1 = "0"; emit(t0);
            TACInstr gt; gt.op = TACOp::GOTO; gt.dst = l_end; emit(gt);
            TACInstr lt; lt.op = TACOp::LABEL; lt.dst = l_true; emit(lt);
            TACInstr t1; t1.op = TACOp::ASSIGN; t1.dst = res; t1.src1 = "1"; emit(t1);
            TACInstr le; le.op = TACOp::LABEL; le.dst = l_end; emit(le);
            return res;
        }

        std::string l = emitExprWithWiden(*bin->lhs);
        std::string r = emitExprWithWiden(*bin->rhs);

        // For float comparisons (e.g., f1 < f2), the instruction uses f64 inputs (is_float = true)
        // while the destination temp stays integer/bool (result_is_float = false).
        bool operand_is_float = (bin->lhs->inferred_type.kind == BaseTypeKind::Float ||
                                 bin->rhs->inferred_type.kind == BaseTypeKind::Float);
        bool result_is_float = (bin->inferred_type.kind == BaseTypeKind::Float);
        std::string t = newTemp(result_is_float);

        TACInstr ins;
        switch (bin->op) {
            case BinaryOp::Add: ins.op = TACOp::ADD; break;
            case BinaryOp::Sub: ins.op = TACOp::SUB; break;
            case BinaryOp::Mul: ins.op = TACOp::MUL; break;
            case BinaryOp::Div: ins.op = TACOp::DIV; break;
            case BinaryOp::Mod: ins.op = TACOp::MOD; break;
            case BinaryOp::Eq:  ins.op = TACOp::EQ;  break;
            case BinaryOp::Neq: ins.op = TACOp::NEQ; break;
            case BinaryOp::Lt:  ins.op = TACOp::LT;  break;
            case BinaryOp::Le:  ins.op = TACOp::LE;  break;
            case BinaryOp::Gt:  ins.op = TACOp::GT;  break;
            case BinaryOp::Ge:  ins.op = TACOp::GE;  break;
            default: ins.op = TACOp::ADD; break;
        }
        ins.dst = t;
        ins.src1 = l;
        ins.src2 = r;
        ins.is_float = operand_is_float;
        emit(ins);
        return t;
    }

    if (auto* asg = dynamic_cast<const AssignExpr*>(&expr)) {
        // Struct/Class value assignment
        if (asg->lhs->inferred_type.isUserObjectScalar()) {
            std::string dst_addr = emitLValueAddr(*asg->lhs);
            std::string src_addr = emitLValueAddr(*asg->rhs);
            emitObjectCopy(dst_addr, src_addr, asg->copy_byte_size);
            return dst_addr;
        }

        std::string rval = emitExprWithWiden(*asg->rhs);
        bool is_f = (asg->lhs->inferred_type.kind == BaseTypeKind::Float);

        TACOp compound_op = TACOp::ASSIGN;
        switch (asg->op) {
            case AssignOp::AddAssign: compound_op = TACOp::ADD; break;
            case AssignOp::SubAssign: compound_op = TACOp::SUB; break;
            case AssignOp::MulAssign: compound_op = TACOp::MUL; break;
            case AssignOp::DivAssign: compound_op = TACOp::DIV; break;
            case AssignOp::Assign:    compound_op = TACOp::ASSIGN; break;
        }

        if (auto* id = dynamic_cast<const IdExpr*>(asg->lhs.get())) {
            if (!id->is_this_member) {
                if (compound_op == TACOp::ASSIGN) {
                    TACInstr ins;
                    ins.op = TACOp::ASSIGN;
                    ins.dst = id->ir_name;
                    ins.src1 = rval;
                    ins.is_float = is_f;
                    emit(ins);
                } else {
                    std::string t = newTemp(is_f);
                    TACInstr op_ins;
                    op_ins.op = compound_op;
                    op_ins.dst = t;
                    op_ins.src1 = id->ir_name;
                    op_ins.src2 = rval;
                    op_ins.is_float = is_f;
                    emit(op_ins);

                    TACInstr wr;
                    wr.op = TACOp::ASSIGN;
                    wr.dst = id->ir_name;
                    wr.src1 = t;
                    wr.is_float = is_f;
                    emit(wr);
                }
                return id->ir_name;
            }
        }

        std::string addr = emitLValueAddr(*asg->lhs);
        std::string final_val = rval;
        if (compound_op != TACOp::ASSIGN) {
            std::string cur = newTemp(is_f);
            TACInstr ld;
            ld.op = TACOp::LOAD_MEM;
            ld.dst = cur;
            ld.src1 = addr;
            ld.is_float = is_f;
            emit(ld);

            final_val = newTemp(is_f);
            TACInstr op_ins;
            op_ins.op = compound_op;
            op_ins.dst = final_val;
            op_ins.src1 = cur;
            op_ins.src2 = rval;
            op_ins.is_float = is_f;
            emit(op_ins);
        }
        TACInstr st;
        st.op = TACOp::STORE_MEM;
        st.dst = addr;
        st.src1 = final_val;
        st.is_float = is_f;
        emit(st);
        return final_val;
    }

    if (auto* call = dynamic_cast<const CallExpr*>(&expr)) {
        std::string this_ptr = call->is_this_method ? "this" : "";
        bool ret_void = call->inferred_type.isVoid();
        bool ret_float = (call->inferred_type.kind == BaseTypeKind::Float);
        return emitCallCommon(call->mangled_callee, this_ptr, call->args,
                              call->arg_widen_to_float, call->arg_is_aggregate_param,
                              ret_void, ret_float);
    }

    if (auto* mc = dynamic_cast<const MethodCallExpr*>(&expr)) {
        std::string this_ptr = emitLValueAddr(*mc->base);
        bool ret_void = mc->inferred_type.isVoid();
        bool ret_float = (mc->inferred_type.kind == BaseTypeKind::Float);
        return emitCallCommon(mc->mangled_callee, this_ptr, mc->args,
                              mc->arg_widen_to_float, mc->arg_is_aggregate_param,
                              ret_void, ret_float);
    }

    return "0";
}

}  // namespace prismcc
