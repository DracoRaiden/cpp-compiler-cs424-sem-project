// =============================================================================
// Phase 3: Two-Pass Semantic Analyzer & Memory Layout Engine Implementation
//
// Validates types, scoping, access control, lvalue/const rules, and control
// flow, while populating TypeRegistry, SymbolTable, and semantic AST fields
// (inferred types, unique IR names, byte offsets/sizes, mangled callees, and
// implicit widening flags) consumed by downstream IR generation.
// =============================================================================

#include "semantic/semantic_analyzer.hpp"
#include "common/json_writer.hpp"

#include <sstream>

namespace prismcc {

SemanticAnalyzer::SemanticAnalyzer(DiagnosticEngine& diag) : diag_(diag) {}

bool SemanticAnalyzer::analyze(Program& prog) {
    symtab_.clear();
    funcs_.clear();
    types_ = TypeRegistry();
    current_class_.clear();
    loop_depth_ = 0;

    pass3A_RegisterTypesAndPrototypes(prog);
    pass3B_VerifyBodies(prog);
    return !diag_.hasErrors();
}

/// Resolves a syntactic TypeRef into a SemType, enforcing `void` and array-bound rules.
/// Array parameters may omit `dim1` (pointer decay), whereas 2D arrays always require `dim2`.
SemType SemanticAnalyzer::resolveTypeRef(const TypeRef& tr, bool allow_void) {
    SemType st;
    if (tr.base_name == "int") st.kind = BaseTypeKind::Int;
    else if (tr.base_name == "float") st.kind = BaseTypeKind::Float;
    else if (tr.base_name == "bool") st.kind = BaseTypeKind::Bool;
    else if (tr.base_name == "char") st.kind = BaseTypeKind::Char;
    else if (tr.base_name == "void") st.kind = BaseTypeKind::Void;
    else if (types_.hasType(tr.base_name)) {
        st.kind = BaseTypeKind::UserType;
        st.user_type_name = tr.base_name;
    } else {
        diag_.reportError(DiagPhase::Semantic, tr.line, tr.col,
                          "Unknown type '" + tr.base_name + "'");
        return SemType::makeError();
    }

    st.array_dims = tr.array_dims;
    st.dim1 = tr.dim1;
    st.dim2 = tr.dim2;
    st.is_array_param = tr.is_array_param;

    if (st.kind == BaseTypeKind::Void && (!allow_void || st.array_dims > 0)) {
        diag_.reportError(DiagPhase::Semantic, tr.line, tr.col,
                          "Invalid use of 'void' type");
        return SemType::makeError();
    }
    // 1D/2D array parameters may omit their first bound, which decays to a pointer.
    if (st.array_dims >= 1 && !st.is_array_param && st.dim1 <= 0) {
        diag_.reportError(DiagPhase::Semantic, tr.line, tr.col,
                          "Array dimension must be a positive integer");
        return SemType::makeError();
    }
    if (st.array_dims == 2 && st.dim2 <= 0) {
        diag_.reportError(DiagPhase::Semantic, tr.line, tr.col,
                          "Second array dimension must be a positive integer");
        return SemType::makeError();
    }
    return st;
}

/// Pass 3A: Registers all user-defined types, computes class layouts and member
/// signatures, registers global function prototypes, and analyzes globals.
void SemanticAnalyzer::pass3A_RegisterTypesAndPrototypes(Program& prog) {
    // 1. Register empty class/struct skeletons first so cross-references resolve
    for (auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Class && d.class_decl) {
            ClassLayout cl;
            cl.name = d.class_decl->name;
            cl.is_struct = d.class_decl->is_struct;
            cl.line = d.class_decl->line;
            cl.col = d.class_decl->col;
            if (!types_.registerType(cl)) {
                diag_.reportError(DiagPhase::Semantic, d.class_decl->line, d.class_decl->col,
                                  "Redefinition of type '" + d.class_decl->name + "'");
            }
        }
    }

    // 2. Compute fields, memory offsets, constructors, and methods
    computeClassLayouts(prog);

    // 3. Register global function prototypes
    for (auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Func && d.func_decl) {
            FuncDecl& f = *d.func_decl;
            if (funcs_.count(f.name)) {
                diag_.reportError(DiagPhase::Semantic, f.line, f.col,
                                  "Redefinition of function '" + f.name + "'");
                continue;
            }
            FuncSignature sig;
            sig.name = f.name;
            sig.line = f.line;
            sig.col = f.col;
            sig.return_type = resolveTypeRef(f.return_type, true);
            f.sem_return_type = sig.return_type;
            for (auto& p : f.params) {
                MethodParamInfo pi;
                pi.name = p->name;
                pi.type = resolveTypeRef(p->type, false);
                p->sem_type = pi.type;
                pi.byte_size = types_.totalByteSize(pi.type);
                p->byte_size = pi.byte_size;
                sig.params.push_back(pi);
            }
            funcs_[f.name] = sig;

            Symbol fsym;
            fsym.name = f.name;
            fsym.unique_ir_name = f.name;
            fsym.type = sig.return_type;
            fsym.kind = SymbolKind::Function;
            fsym.is_global = true;
            fsym.line = f.line;
            fsym.col = f.col;
            symtab_.declare(fsym);
        }
    }

    // 4. Register global variables
    for (auto& d : prog.decls) {
        if (d.kind == TopLevelKind::GlobalVar && d.var_decl) {
            analyzeVarDecl(*d.var_decl, true);
        }
    }
}

/// Resolves struct/class fields, iterative byte offsets/sizes, and mangled
/// constructors/methods across three sub-passes (A: fields, B: layout, C: methods).
void SemanticAnalyzer::computeClassLayouts(Program& prog) {
    // Iterative resolution to handle nested structs declared in any order
    std::vector<ClassDecl*> classes;
    for (auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Class && d.class_decl) {
            classes.push_back(d.class_decl.get());
        }
    }

    // Pass A: validate field types & duplicate names
    for (ClassDecl* cd : classes) {
        ClassLayout* cl = types_.getTypeMutable(cd->name);
        if (!cl) continue;
        for (auto& f : cd->fields) {
            if (cl->findField(f->name)) {
                diag_.reportError(DiagPhase::Semantic, f->line, f->col,
                                  "Duplicate field '" + f->name + "' in '" + cd->name + "'");
                continue;
            }
            SemType ft = resolveTypeRef(f->type, false);
            // Reject direct self-containment (infinite size); indirect references are not supported.
            if (ft.kind == BaseTypeKind::UserType && ft.user_type_name == cd->name) {
                diag_.reportError(DiagPhase::Semantic, f->line, f->col,
                                  "Field '" + f->name + "' cannot have incomplete self-type '" + cd->name + "'");
                ft = SemType::makeError();
            }
            f->sem_type = ft;
            FieldInfo fi;
            fi.name = f->name;
            fi.type = ft;
            fi.access = f->access;
            fi.offset = 0;
            fi.byte_size = 8;
            cl->fields.push_back(fi);
        }
    }

    // Pass B: compute offsets & sizes iteratively so nested structs get exact sizes.
    // Running classes.size() + 1 passes guarantees propagation along any acyclic
    // containment chain regardless of declaration order.
    for (size_t pass = 0; pass <= classes.size(); ++pass) {
        for (ClassDecl* cd : classes) {
            ClassLayout* cl = types_.getTypeMutable(cd->name);
            if (!cl) continue;
            int offset = 0;
            for (size_t i = 0; i < cl->fields.size(); ++i) {
                FieldInfo& fi = cl->fields[i];
                int sz = types_.totalByteSize(fi.type);
                fi.offset = offset;
                fi.byte_size = sz;
                if (i < cd->fields.size()) {
                    cd->fields[i]->offset = offset;
                    cd->fields[i]->byte_size = sz;
                }
                offset += sz;
            }
            // Empty structs/classes still occupy one 8-byte slot for distinct addressability.
            cl->byte_size = (offset > 0) ? offset : 8;
        }
    }

    // Pass C: register constructors and methods
    for (ClassDecl* cd : classes) {
        ClassLayout* cl = types_.getTypeMutable(cd->name);
        if (!cl) continue;
        for (auto& m : cd->methods) {
            MethodInfo mi;
            mi.name = m->name;
            mi.access = m->access;
            mi.is_constructor = m->is_constructor;
            mi.line = m->line;
            mi.col = m->col;

            if (m->is_constructor) {
                if (m->name != cd->name) {
                    diag_.reportError(DiagPhase::Semantic, m->line, m->col,
                                      "Constructor name '" + m->name + "' does not match class '" + cd->name + "'");
                }
                mi.return_type = SemType::makeVoid();
                m->sem_return_type = mi.return_type;
                if (cl->findConstructor(m->params.size())) {
                    diag_.reportError(DiagPhase::Semantic, m->line, m->col,
                                      "Duplicate constructor with " + std::to_string(m->params.size()) +
                                      " parameter(s) in '" + cd->name + "'");
                }
                // Constructors are overloaded by arity only: the first gets "Class__Class",
                // and additional overloads append "_<param_count>" for unique IR symbols.
                std::string suffix = cl->constructors.empty()
                                         ? ""
                                         : ("_" + std::to_string(m->params.size()));
                mi.mangled_name = cd->name + "__" + cd->name + suffix;
                m->mangled_name = mi.mangled_name;
            } else {
                if (cl->findMethod(m->name)) {
                    diag_.reportError(DiagPhase::Semantic, m->line, m->col,
                                      "Redefinition of method '" + m->name + "' in '" + cd->name + "'");
                }
                mi.return_type = resolveTypeRef(m->return_type, true);
                m->sem_return_type = mi.return_type;
                mi.mangled_name = cd->name + "__" + m->name;
                m->mangled_name = mi.mangled_name;
            }

            for (auto& p : m->params) {
                MethodParamInfo pi;
                pi.name = p->name;
                pi.type = resolveTypeRef(p->type, false);
                p->sem_type = pi.type;
                pi.byte_size = types_.totalByteSize(pi.type);
                p->byte_size = pi.byte_size;
                mi.params.push_back(pi);
            }

            if (m->is_constructor) {
                cl->constructors.push_back(mi);
            } else {
                cl->methods.push_back(mi);
            }
        }
    }
}

/// Pass 3B: Analyzes all class method/constructor bodies and top-level function
/// bodies, and verifies that a `main` entry point exists.
void SemanticAnalyzer::pass3B_VerifyBodies(Program& prog) {
    bool has_main = false;
    for (auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Class && d.class_decl) {
            const ClassLayout* cl = types_.getType(d.class_decl->name);
            if (!cl) continue;
            for (auto& m : d.class_decl->methods) {
                analyzeMethod(*cl, *m);
            }
        } else if (d.kind == TopLevelKind::Func && d.func_decl) {
            if (d.func_decl->name == "main") has_main = true;
            analyzeFunc(*d.func_decl);
        }
    }
    if (!has_main) {
        diag_.reportError(DiagPhase::Semantic, 1, 1,
                          "Program must define an entry point 'int main()'");
    }
}

/// Type-checks a class method or constructor inside a new scope containing an
/// implicit `this` pointer followed by its explicit parameters.
void SemanticAnalyzer::analyzeMethod(const ClassLayout& cls, MethodDecl& m) {
    current_class_ = cls.name;
    current_return_type_ = m.sem_return_type;
    symtab_.enterScope(cls.name + "::" + m.name);

    // Implicit 'this' parameter
    Symbol this_sym;
    this_sym.name = "this";
    this_sym.unique_ir_name = "this";
    this_sym.type = SemType::makeThisPtr(cls.name);
    this_sym.kind = SymbolKind::Parameter;
    this_sym.byte_size = 8;
    this_sym.line = m.line;
    this_sym.col = m.col;
    symtab_.declare(this_sym);

    for (auto& p : m.params) {
        Symbol psym;
        psym.name = p->name;
        psym.type = p->sem_type;
        psym.kind = SymbolKind::Parameter;
        psym.byte_size = p->byte_size;
        psym.line = p->line;
        psym.col = p->col;
        if (!symtab_.declare(psym)) {
            diag_.reportError(DiagPhase::Semantic, p->line, p->col,
                              "Duplicate parameter name '" + p->name + "'");
        } else {
            const Symbol* stored = symtab_.lookupLocal(p->name);
            if (stored) p->ir_name = stored->unique_ir_name;
        }
    }

    if (m.body) {
        // Reuse the method scope so parameters and top-level body locals share one scope
        // (matching C++, where a local cannot redeclare a parameter name).
        analyzeBlock(*m.body, false);
    }
    symtab_.exitScope();
    current_class_.clear();
}

/// Type-checks a top-level function inside a new scope containing its parameters.
void SemanticAnalyzer::analyzeFunc(FuncDecl& f) {
    current_class_.clear();
    current_return_type_ = f.sem_return_type;
    symtab_.enterScope("func::" + f.name);

    for (auto& p : f.params) {
        Symbol psym;
        psym.name = p->name;
        psym.type = p->sem_type;
        psym.kind = SymbolKind::Parameter;
        psym.byte_size = p->byte_size;
        psym.line = p->line;
        psym.col = p->col;
        if (!symtab_.declare(psym)) {
            diag_.reportError(DiagPhase::Semantic, p->line, p->col,
                              "Duplicate parameter name '" + p->name + "'");
        } else {
            const Symbol* stored = symtab_.lookupLocal(p->name);
            if (stored) p->ir_name = stored->unique_ir_name;
        }
    }

    if (f.body) {
        // Share the function scope with parameters to forbid redeclaring parameter names.
        analyzeBlock(*f.body, false);
    }
    symtab_.exitScope();
}

/// Analyzes a compound statement block, optionally opening a nested lexical scope.
void SemanticAnalyzer::analyzeBlock(BlockStmt& blk, bool create_scope) {
    if (create_scope) {
        symtab_.enterScope("block");
    }
    for (auto& s : blk.stmts) {
        if (s) analyzeStmt(*s);
    }
    if (create_scope) {
        symtab_.exitScope();
    }
}

/// Resolves and checks a global or local variable/constant declaration, including
/// `const` initialization, scalar initializers, constructor calls, and unique IR naming.
void SemanticAnalyzer::analyzeVarDecl(VarDecl& vd, bool is_global) {
    SemType vt = resolveTypeRef(vd.type, false);
    vd.sem_type = vt;
    vd.is_global = is_global;
    vd.byte_size = types_.totalByteSize(vt);

    if (vd.is_const && !vd.init_expr) {
        diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                          "Constant '" + vd.name + "' must be initialized");
    }

    if (vd.init_expr) {
        if (vt.isArray()) {
            diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                              "Array variable '" + vd.name + "' cannot have a scalar initializer");
        } else {
            SemType rt = analyzeExpr(*vd.init_expr);
            bool widen = false;
            checkAssignable(vt, rt, &widen, vd.line, vd.col,
                            "initialization of '" + vd.name + "'");
            vd.init_expr->widen_to_float = widen;
        }
    }

    if (vd.is_ctor_call) {
        if (!vt.isUserObjectScalar()) {
            diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                              "Constructor syntax only valid for class/struct objects, not '" +
                              vt.toString() + "'");
        } else {
            const ClassLayout* cl = types_.getType(vt.user_type_name);
            if (cl) {
                const MethodInfo* ctor = cl->findConstructor(vd.ctor_args.size());
                if (!ctor) {
                    if (vd.ctor_args.empty() && cl->constructors.empty()) {
                        // Trivial default initialization
                    } else {
                        diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                                          "No matching constructor for '" + cl->name + "' taking " +
                                          std::to_string(vd.ctor_args.size()) + " argument(s)");
                    }
                } else {
                    // Enforce private constructor access (struct members default to public, class to private).
                    if (ctor->access == AccessSpec::Private && current_class_ != cl->name) {
                        diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                                          "Cannot invoke private constructor of class '" + cl->name + "'");
                    }
                    vd.ctor_mangled_name = ctor->mangled_name;
                    vd.ctor_arg_widen_to_float.assign(vd.ctor_args.size(), false);
                    vd.ctor_arg_is_aggregate.assign(vd.ctor_args.size(), false);
                    for (size_t i = 0; i < vd.ctor_args.size(); ++i) {
                        SemType at = analyzeExpr(*vd.ctor_args[i]);
                        bool w = false;
                        if (!checkArgCompatible(ctor->params[i].type, at, &w)) {
                            diag_.reportError(DiagPhase::Semantic, vd.ctor_args[i]->line, vd.ctor_args[i]->col,
                                              "Constructor argument " + std::to_string(i + 1) +
                                              " type mismatch: expected '" + ctor->params[i].type.toString() +
                                              "', got '" + at.toString() + "'");
                        }
                        vd.ctor_arg_widen_to_float[i] = w;
                        vd.ctor_arg_is_aggregate[i] = ctor->params[i].type.isUserObjectScalar();
                    }
                }
            }
        }
    }

    Symbol sym;
    sym.name = vd.name;
    sym.type = vt;
    sym.kind = vd.is_const ? SymbolKind::Constant : SymbolKind::Variable;
    sym.is_const = vd.is_const;
    sym.is_global = is_global;
    sym.byte_size = vd.byte_size;
    sym.line = vd.line;
    sym.col = vd.col;
    if (!symtab_.declare(sym)) {
        diag_.reportError(DiagPhase::Semantic, vd.line, vd.col,
                          "Redeclaration of '" + vd.name + "' in the same scope");
    } else {
        const Symbol* stored = symtab_.lookupLocal(vd.name);
        if (stored) vd.ir_name = stored->unique_ir_name;
    }
}

/// Dispatches semantic checking for statements, managing `for` scopes, `loop_depth_`
/// for `break`/`continue`, return-type checks, and `cout`/`cin` operand rules.
void SemanticAnalyzer::analyzeStmt(Stmt& stmt) {
    if (auto* s = dynamic_cast<BlockStmt*>(&stmt)) {
        analyzeBlock(*s, true);
    } else if (auto* s = dynamic_cast<VarDeclStmt*>(&stmt)) {
        if (s->decl) analyzeVarDecl(*s->decl, false);
    } else if (auto* s = dynamic_cast<ExprStmt*>(&stmt)) {
        if (s->expr) analyzeExpr(*s->expr);
    } else if (auto* s = dynamic_cast<IfStmt*>(&stmt)) {
        SemType ct = analyzeExpr(*s->cond);
        if (!isBoolCompatible(ct)) {
            diag_.reportError(DiagPhase::Semantic, s->cond->line, s->cond->col,
                              "Condition in 'if' must be scalar/boolean, got '" + ct.toString() + "'");
        }
        analyzeStmt(*s->then_branch);
        if (s->else_branch) analyzeStmt(*s->else_branch);
    } else if (auto* s = dynamic_cast<WhileStmt*>(&stmt)) {
        SemType ct = analyzeExpr(*s->cond);
        if (!isBoolCompatible(ct)) {
            diag_.reportError(DiagPhase::Semantic, s->cond->line, s->cond->col,
                              "Condition in 'while' must be scalar/boolean, got '" + ct.toString() + "'");
        }
        // `loop_depth_` only wraps the body so `break`/`continue` in header/condition are invalid.
        loop_depth_++;
        analyzeStmt(*s->body);
        loop_depth_--;
    } else if (auto* s = dynamic_cast<DoWhileStmt*>(&stmt)) {
        loop_depth_++;
        analyzeStmt(*s->body);
        loop_depth_--;
        SemType ct = analyzeExpr(*s->cond);
        if (!isBoolCompatible(ct)) {
            diag_.reportError(DiagPhase::Semantic, s->cond->line, s->cond->col,
                              "Condition in 'do-while' must be scalar/boolean, got '" + ct.toString() + "'");
        }
    } else if (auto* s = dynamic_cast<ForStmt*>(&stmt)) {
        symtab_.enterScope("for");
        if (s->init_decl) analyzeVarDecl(*s->init_decl, false);
        else if (s->init_expr) analyzeExpr(*s->init_expr);
        if (s->cond) {
            SemType ct = analyzeExpr(*s->cond);
            if (!isBoolCompatible(ct)) {
                diag_.reportError(DiagPhase::Semantic, s->cond->line, s->cond->col,
                                  "Condition in 'for' must be scalar/boolean, got '" + ct.toString() + "'");
            }
        }
        if (s->update) analyzeExpr(*s->update);
        loop_depth_++;
        analyzeStmt(*s->body);
        loop_depth_--;
        symtab_.exitScope();
    } else if (auto* s = dynamic_cast<ReturnStmt*>(&stmt)) {
        if (current_return_type_.isVoid()) {
            if (s->expr) {
                diag_.reportError(DiagPhase::Semantic, s->line, s->col,
                                  "Void function/constructor cannot return a value");
            }
        } else {
            if (!s->expr) {
                diag_.reportError(DiagPhase::Semantic, s->line, s->col,
                                  "Non-void function must return a value of type '" +
                                  current_return_type_.toString() + "'");
            } else {
                SemType rt = analyzeExpr(*s->expr);
                bool w = false;
                checkAssignable(current_return_type_, rt, &w, s->line, s->col, "return statement");
                s->widen_to_float = w;
            }
        }
    } else if (dynamic_cast<BreakStmt*>(&stmt)) {
        if (loop_depth_ <= 0) {
            diag_.reportError(DiagPhase::Semantic, stmt.line, stmt.col,
                              "'break' statement not within a loop");
        }
    } else if (dynamic_cast<ContinueStmt*>(&stmt)) {
        if (loop_depth_ <= 0) {
            diag_.reportError(DiagPhase::Semantic, stmt.line, stmt.col,
                              "'continue' statement not within a loop");
        }
    } else if (auto* s = dynamic_cast<CoutStmt*>(&stmt)) {
        for (auto& item : s->items) {
            if (!item.is_endl && item.expr) {
                SemType it = analyzeExpr(*item.expr);
                if (!it.isError() && !it.isNumericScalar() && it.kind != BaseTypeKind::StringLit) {
                    diag_.reportError(DiagPhase::Semantic, item.expr->line, item.expr->col,
                                      "Cannot stream value of type '" + it.toString() + "' to cout");
                }
            }
        }
    } else if (auto* s = dynamic_cast<CinStmt*>(&stmt)) {
        for (auto& tgt : s->targets) {
            SemType tt = analyzeExpr(*tgt);
            bool is_const = false;
            if (!isLValue(tgt.get(), &is_const)) {
                diag_.reportError(DiagPhase::Semantic, tgt->line, tgt->col,
                                  "'cin >>' target must be an assignable lvalue");
            } else if (is_const) {
                diag_.reportError(DiagPhase::Semantic, tgt->line, tgt->col,
                                  "Cannot read into const variable");
            } else if (!tt.isError() && !tt.isNumericScalar()) {
                diag_.reportError(DiagPhase::Semantic, tgt->line, tgt->col,
                                  "'cin >>' only supports primitive scalar variables, got '" + tt.toString() + "'");
            }
        }
    }
}

/// Recursively infers and validates the type of an expression, annotating the AST
/// node with resolved bindings, widening flags, strides, and member offsets.
SemType SemanticAnalyzer::analyzeExpr(Expr& expr) {
    if (dynamic_cast<IntLitExpr*>(&expr)) {
        expr.inferred_type = SemType::makeInt();
        return expr.inferred_type;
    }
    if (dynamic_cast<FloatLitExpr*>(&expr)) {
        expr.inferred_type = SemType::makeFloat();
        return expr.inferred_type;
    }
    if (dynamic_cast<CharLitExpr*>(&expr)) {
        expr.inferred_type = SemType::makeChar();
        return expr.inferred_type;
    }
    if (dynamic_cast<StrLitExpr*>(&expr)) {
        expr.inferred_type = SemType::makeStringLit();
        return expr.inferred_type;
    }
    if (dynamic_cast<BoolLitExpr*>(&expr)) {
        expr.inferred_type = SemType::makeBool();
        return expr.inferred_type;
    }

    if (auto* id = dynamic_cast<IdExpr*>(&expr)) {
        // 1. Check local/param scopes first (supports shadowing class fields)
        const Symbol* sym = symtab_.lookupLocalScopesOnly(id->name);
        if (sym) {
            id->inferred_type = sym->type;
            id->ir_name = sym->unique_ir_name;
            id->is_global = sym->is_global;
            id->is_array_param = sym->type.is_array_param;
            return sym->type;
        }
        // 2. If inside a class method/constructor, check own class fields
        if (!current_class_.empty()) {
            const ClassLayout* cl = types_.getType(current_class_);
            if (cl) {
                const FieldInfo* fi = cl->findField(id->name);
                if (fi) {
                    id->inferred_type = fi->type;
                    id->is_this_member = true;
                    id->member_offset = fi->offset;
                    id->ir_name = fi->name;
                    return fi->type;
                }
            }
        }
        // 3. Check global scope (reject bare function names used as value expressions)
        sym = symtab_.lookup(id->name);
        if (sym && sym->kind != SymbolKind::Function) {
            id->inferred_type = sym->type;
            id->ir_name = sym->unique_ir_name;
            id->is_global = sym->is_global;
            id->is_array_param = sym->type.is_array_param;
            return sym->type;
        }
        diag_.reportError(DiagPhase::Semantic, id->line, id->col,
                          "Undeclared identifier '" + id->name + "'");
        id->inferred_type = SemType::makeError();
        return id->inferred_type;
    }

    if (auto* un = dynamic_cast<UnaryExpr*>(&expr)) {
        SemType ot = analyzeExpr(*un->operand);
        if (ot.isError()) {
            un->inferred_type = ot;
            return ot;
        }
        if (un->op == UnaryOp::Neg) {
            if (!ot.isNumericScalar()) {
                diag_.reportError(DiagPhase::Semantic, un->line, un->col,
                                  "Unary '-' requires numeric scalar, got '" + ot.toString() + "'");
                un->inferred_type = SemType::makeError();
            } else {
                un->inferred_type = (ot.kind == BaseTypeKind::Float) ? SemType::makeFloat() : SemType::makeInt();
            }
        } else if (un->op == UnaryOp::Not) {
            if (!isBoolCompatible(ot)) {
                diag_.reportError(DiagPhase::Semantic, un->line, un->col,
                                  "Logical '!' requires scalar operand, got '" + ot.toString() + "'");
                un->inferred_type = SemType::makeError();
            } else {
                un->inferred_type = SemType::makeBool();
            }
        } else {
            // ++ / --
            bool is_const = false;
            if (!isLValue(un->operand.get(), &is_const)) {
                diag_.reportError(DiagPhase::Semantic, un->line, un->col,
                                  "Increment/decrement operand must be a modifiable lvalue");
                un->inferred_type = SemType::makeError();
            } else if (is_const) {
                diag_.reportError(DiagPhase::Semantic, un->line, un->col,
                                  "Cannot modify 'const' variable");
                un->inferred_type = SemType::makeError();
            } else if (!ot.isNumericScalar()) {
                diag_.reportError(DiagPhase::Semantic, un->line, un->col,
                                  "Increment/decrement requires numeric scalar, got '" + ot.toString() + "'");
                un->inferred_type = SemType::makeError();
            } else {
                un->inferred_type = ot;
            }
        }
        return un->inferred_type;
    }

    if (auto* bin = dynamic_cast<BinaryExpr*>(&expr)) {
        SemType lt = analyzeExpr(*bin->lhs);
        SemType rt = analyzeExpr(*bin->rhs);
        if (lt.isError() || rt.isError()) {
            bin->inferred_type = SemType::makeError();
            return bin->inferred_type;
        }
        if (bin->op == BinaryOp::And || bin->op == BinaryOp::Or) {
            if (!isBoolCompatible(lt) || !isBoolCompatible(rt)) {
                diag_.reportError(DiagPhase::Semantic, bin->line, bin->col,
                                  "Logical operator '" + binaryOpStr(bin->op) + "' requires scalar operands");
                bin->inferred_type = SemType::makeError();
            } else {
                bin->inferred_type = SemType::makeBool();
            }
            return bin->inferred_type;
        }
        if (bin->op == BinaryOp::Mod) {
            if (!lt.isIntegralScalar() || !rt.isIntegralScalar()) {
                diag_.reportError(DiagPhase::Semantic, bin->line, bin->col,
                                  "Operator '%' requires integral operands, got '" +
                                  lt.toString() + "' and '" + rt.toString() + "'");
                bin->inferred_type = SemType::makeError();
            } else {
                bin->inferred_type = SemType::makeInt();
            }
            return bin->inferred_type;
        }
        if (!lt.isNumericScalar() || !rt.isNumericScalar()) {
            diag_.reportError(DiagPhase::Semantic, bin->line, bin->col,
                              "Invalid operands of type '" + lt.toString() + "' and '" +
                              rt.toString() + "' to binary operator '" + binaryOpStr(bin->op) + "'");
            bin->inferred_type = SemType::makeError();
            return bin->inferred_type;
        }
        // Usual arithmetic promotion: if either operand is float, widen the other to float.
        bool is_float = (lt.kind == BaseTypeKind::Float || rt.kind == BaseTypeKind::Float);
        if (is_float) {
            if (lt.kind != BaseTypeKind::Float) bin->lhs->widen_to_float = true;
            if (rt.kind != BaseTypeKind::Float) bin->rhs->widen_to_float = true;
        }
        if (bin->op == BinaryOp::Eq || bin->op == BinaryOp::Neq ||
            bin->op == BinaryOp::Lt || bin->op == BinaryOp::Le ||
            bin->op == BinaryOp::Gt || bin->op == BinaryOp::Ge) {
            bin->inferred_type = SemType::makeBool();
        } else {
            bin->inferred_type = is_float ? SemType::makeFloat() : SemType::makeInt();
        }
        return bin->inferred_type;
    }

    if (auto* asg = dynamic_cast<AssignExpr*>(&expr)) {
        SemType lt = analyzeExpr(*asg->lhs);
        SemType rt = analyzeExpr(*asg->rhs);
        bool is_const = false;
        if (!lt.isError() && !isLValue(asg->lhs.get(), &is_const)) {
            diag_.reportError(DiagPhase::Semantic, asg->line, asg->col,
                              "Left-hand side of assignment must be a modifiable lvalue");
            asg->inferred_type = SemType::makeError();
            return asg->inferred_type;
        }
        if (is_const) {
            diag_.reportError(DiagPhase::Semantic, asg->line, asg->col,
                              "Cannot assign to 'const' variable");
            asg->inferred_type = SemType::makeError();
            return asg->inferred_type;
        }
        if (asg->op != AssignOp::Assign) {
            if (!lt.isNumericScalar() || !rt.isNumericScalar()) {
                diag_.reportError(DiagPhase::Semantic, asg->line, asg->col,
                                  "Compound assignment requires numeric scalars");
                asg->inferred_type = SemType::makeError();
                return asg->inferred_type;
            }
            bool w = false;
            checkAssignable(lt, rt, &w, asg->line, asg->col, "compound assignment");
            asg->rhs->widen_to_float = w;
            asg->inferred_type = lt;
            return lt;
        }
        bool w = false;
        checkAssignable(lt, rt, &w, asg->line, asg->col, "assignment");
        asg->rhs->widen_to_float = w;
        if (lt.isUserObjectScalar()) {
            asg->copy_byte_size = types_.scalarByteSize(lt);
        }
        asg->inferred_type = lt;
        return lt;
    }

    if (auto* idx = dynamic_cast<IndexExpr*>(&expr)) {
        SemType bt = analyzeExpr(*idx->base);
        SemType it = analyzeExpr(*idx->index);
        if (bt.isError() || it.isError()) {
            idx->inferred_type = SemType::makeError();
            return idx->inferred_type;
        }
        if (!it.isIntegralScalar()) {
            diag_.reportError(DiagPhase::Semantic, idx->index->line, idx->index->col,
                              "Array subscript must have integer type, got '" + it.toString() + "'");
        }
        if (!bt.isArray()) {
            diag_.reportError(DiagPhase::Semantic, idx->line, idx->col,
                              "Subscripted value is not an array ('" + bt.toString() + "')");
            idx->inferred_type = SemType::makeError();
            return idx->inferred_type;
        }
        SemType elem_scalar = bt;
        elem_scalar.array_dims = 0;
        elem_scalar.dim1 = 0;
        elem_scalar.dim2 = 0;
        elem_scalar.is_array_param = false;
        int elem_bytes = types_.scalarByteSize(elem_scalar);

        if (bt.array_dims == 2) {
            // Subscripting a 2D array once yields a 1D row view (pointer-like, not an lvalue)
            // whose stride spans an entire row of `dim2` elements.
            SemType view = elem_scalar;
            view.array_dims = 1;
            view.dim1 = bt.dim2;
            view.is_array_param = true;
            idx->inferred_type = view;
            idx->element_stride = bt.dim2 * elem_bytes;
            idx->result_is_array_view = true;
        } else {
            idx->inferred_type = elem_scalar;
            idx->element_stride = elem_bytes;
            idx->result_is_array_view = false;
        }
        return idx->inferred_type;
    }

    if (auto* mem = dynamic_cast<MemberExpr*>(&expr)) {
        SemType bt = analyzeExpr(*mem->base);
        if (bt.isError()) {
            mem->inferred_type = SemType::makeError();
            return mem->inferred_type;
        }
        if (!bt.isUserObjectScalar()) {
            diag_.reportError(DiagPhase::Semantic, mem->line, mem->col,
                              "Member access '." + mem->member_name +
                              "' requires struct or class object, got '" + bt.toString() + "'");
            mem->inferred_type = SemType::makeError();
            return mem->inferred_type;
        }
        const ClassLayout* cl = types_.getType(bt.user_type_name);
        if (!cl) {
            mem->inferred_type = SemType::makeError();
            return mem->inferred_type;
        }
        const FieldInfo* fi = cl->findField(mem->member_name);
        if (!fi) {
            diag_.reportError(DiagPhase::Semantic, mem->line, mem->col,
                              "'" + cl->name + "' has no member field named '" + mem->member_name + "'");
            mem->inferred_type = SemType::makeError();
            return mem->inferred_type;
        }
        // Enforce access control (defaults set by parser: struct = public, class = private).
        if (fi->access == AccessSpec::Private && current_class_ != cl->name) {
            diag_.reportError(DiagPhase::Semantic, mem->line, mem->col,
                              "Cannot access private member '" + mem->member_name +
                              "' of class '" + cl->name + "'");
        }
        mem->owner_class = cl->name;
        mem->member_offset = fi->offset;
        mem->inferred_type = fi->type;
        return fi->type;
    }

    if (auto* call = dynamic_cast<CallExpr*>(&expr)) {
        // Check enclosing class methods first when inside a class
        if (!current_class_.empty()) {
            const ClassLayout* cl = types_.getType(current_class_);
            const MethodInfo* mi = cl ? cl->findMethod(call->callee) : nullptr;
            if (mi) {
                call->is_this_method = true;
                call->mangled_callee = mi->mangled_name;
                if (call->args.size() != mi->params.size()) {
                    diag_.reportError(DiagPhase::Semantic, call->line, call->col,
                                      "Method '" + call->callee + "' expects " +
                                      std::to_string(mi->params.size()) + " argument(s), got " +
                                      std::to_string(call->args.size()));
                }
                call->arg_widen_to_float.assign(call->args.size(), false);
                call->arg_is_aggregate_param.assign(call->args.size(), false);
                for (size_t i = 0; i < call->args.size(); ++i) {
                    SemType at = analyzeExpr(*call->args[i]);
                    if (i < mi->params.size()) {
                        bool w = false;
                        if (!checkArgCompatible(mi->params[i].type, at, &w)) {
                            diag_.reportError(DiagPhase::Semantic, call->args[i]->line, call->args[i]->col,
                                              "Argument " + std::to_string(i + 1) + " of '" + call->callee +
                                              "' expects '" + mi->params[i].type.toString() +
                                              "', got '" + at.toString() + "'");
                        }
                        call->arg_widen_to_float[i] = w;
                        call->arg_is_aggregate_param[i] = mi->params[i].type.isUserObjectScalar();
                    }
                }
                call->inferred_type = mi->return_type;
                return mi->return_type;
            }
        }

        auto fit = funcs_.find(call->callee);
        if (fit == funcs_.end()) {
            for (auto& a : call->args) analyzeExpr(*a);
            diag_.reportError(DiagPhase::Semantic, call->line, call->col,
                              "Call to undeclared function '" + call->callee + "'");
            call->inferred_type = SemType::makeError();
            return call->inferred_type;
        }
        const FuncSignature& sig = fit->second;
        call->mangled_callee = sig.name;
        if (call->args.size() != sig.params.size()) {
            diag_.reportError(DiagPhase::Semantic, call->line, call->col,
                              "Function '" + call->callee + "' expects " +
                              std::to_string(sig.params.size()) + " argument(s), got " +
                              std::to_string(call->args.size()));
        }
        call->arg_widen_to_float.assign(call->args.size(), false);
        call->arg_is_aggregate_param.assign(call->args.size(), false);
        for (size_t i = 0; i < call->args.size(); ++i) {
            SemType at = analyzeExpr(*call->args[i]);
            if (i < sig.params.size()) {
                bool w = false;
                if (!checkArgCompatible(sig.params[i].type, at, &w)) {
                    diag_.reportError(DiagPhase::Semantic, call->args[i]->line, call->args[i]->col,
                                      "Argument " + std::to_string(i + 1) + " of '" + call->callee +
                                      "' expects '" + sig.params[i].type.toString() +
                                      "', got '" + at.toString() + "'");
                }
                call->arg_widen_to_float[i] = w;
                call->arg_is_aggregate_param[i] = sig.params[i].type.isUserObjectScalar();
            }
        }
        call->inferred_type = sig.return_type;
        return sig.return_type;
    }

    if (auto* mc = dynamic_cast<MethodCallExpr*>(&expr)) {
        SemType bt = analyzeExpr(*mc->base);
        // Pre-analyze arguments so errors inside arguments are still reported on bad receivers.
        for (auto& a : mc->args) analyzeExpr(*a);
        if (bt.isError()) {
            mc->inferred_type = SemType::makeError();
            return mc->inferred_type;
        }
        if (!bt.isUserObjectScalar()) {
            diag_.reportError(DiagPhase::Semantic, mc->line, mc->col,
                              "Method call '." + mc->method_name +
                              "()' requires class/struct object, got '" + bt.toString() + "'");
            mc->inferred_type = SemType::makeError();
            return mc->inferred_type;
        }
        const ClassLayout* cl = types_.getType(bt.user_type_name);
        const MethodInfo* mi = cl ? cl->findMethod(mc->method_name) : nullptr;
        if (!mi) {
            diag_.reportError(DiagPhase::Semantic, mc->line, mc->col,
                              "'" + bt.user_type_name + "' has no method named '" + mc->method_name + "'");
            mc->inferred_type = SemType::makeError();
            return mc->inferred_type;
        }
        if (mi->access == AccessSpec::Private && current_class_ != cl->name) {
            diag_.reportError(DiagPhase::Semantic, mc->line, mc->col,
                              "Cannot call private method '" + mc->method_name +
                              "' of class '" + cl->name + "'");
        }
        if (mc->args.size() != mi->params.size()) {
            diag_.reportError(DiagPhase::Semantic, mc->line, mc->col,
                              "Method '" + cl->name + "::" + mc->method_name + "' expects " +
                              std::to_string(mi->params.size()) + " argument(s), got " +
                              std::to_string(mc->args.size()));
        }
        mc->owner_class = cl->name;
        mc->mangled_callee = mi->mangled_name;
        mc->arg_widen_to_float.assign(mc->args.size(), false);
        mc->arg_is_aggregate_param.assign(mc->args.size(), false);
        for (size_t i = 0; i < mc->args.size() && i < mi->params.size(); ++i) {
            SemType at = mc->args[i]->inferred_type;
            bool w = false;
            if (!checkArgCompatible(mi->params[i].type, at, &w)) {
                diag_.reportError(DiagPhase::Semantic, mc->args[i]->line, mc->args[i]->col,
                                  "Argument " + std::to_string(i + 1) + " of '" + mc->method_name +
                                  "' expects '" + mi->params[i].type.toString() +
                                  "', got '" + at.toString() + "'");
            }
            mc->arg_widen_to_float[i] = w;
            mc->arg_is_aggregate_param[i] = mi->params[i].type.isUserObjectScalar();
        }
        mc->inferred_type = mi->return_type;
        return mi->return_type;
    }

    expr.inferred_type = SemType::makeError();
    return expr.inferred_type;
}

/// Returns true if `e` denotes an assignable storage location (non-array identifier,
/// final scalar/object array subscript, or non-array member field). Sets `out_is_const`
/// when `e` refers to a `const` variable/constant (excluding implicit `this` fields).
bool SemanticAnalyzer::isLValue(const Expr* e, bool* out_is_const) const {
    if (out_is_const) *out_is_const = false;
    if (auto* id = dynamic_cast<const IdExpr*>(e)) {
        if (id->inferred_type.isArray()) return false;
        if (!id->is_this_member) {
            const Symbol* sym = symtab_.lookup(id->name);
            if (sym && sym->is_const && out_is_const) *out_is_const = true;
        }
        return true;
    }
    if (auto* idx = dynamic_cast<const IndexExpr*>(e)) {
        return !idx->result_is_array_view;
    }
    if (auto* mem = dynamic_cast<const MemberExpr*>(e)) {
        return !mem->inferred_type.isArray();
    }
    return false;
}

/// Checks whether `rhs` can be assigned/initialized/returned into `target`.
/// Allows implicit widening (integral -> float, setting `*out_widen`), same-category
/// scalar assignments, and identical user-defined types; rejects narrowing (float -> integral).
bool SemanticAnalyzer::checkAssignable(const SemType& target, const SemType& rhs, bool* out_widen,
                                       int line, int col, const std::string& ctx) {
    if (out_widen) *out_widen = false;
    // Suppress cascading diagnostics when an earlier subexpression already failed.
    if (target.isError() || rhs.isError()) return true;

    if (target.isFloatScalar() && rhs.isIntegralScalar()) {
        if (out_widen) *out_widen = true;
        return true;
    }
    if (target.isFloatScalar() && rhs.isFloatScalar()) {
        return true;
    }
    if (target.isIntegralScalar() && rhs.isIntegralScalar()) {
        return true;
    }
    if (target.isUserObjectScalar() && rhs.isUserObjectScalar() &&
        target.user_type_name == rhs.user_type_name) {
        return true;
    }
    diag_.reportError(DiagPhase::Semantic, line, col,
                      "Type mismatch in " + ctx + ": cannot assign '" +
                      rhs.toString() + "' to '" + target.toString() + "'");
    return false;
}

/// Checks call-argument compatibility without emitting diagnostics.
/// Array parameters require matching rank, element type, and inner dimension (`dim2`) for 2D arrays;
/// scalars allow implicit integral -> float widening and reject narrowing float -> integral.
bool SemanticAnalyzer::checkArgCompatible(const SemType& param, const SemType& arg, bool* out_widen) {
    if (out_widen) *out_widen = false;
    if (param.isError() || arg.isError()) return true;
    if (param.isArray()) {
        if (!arg.isArray()) return false;
        if (param.array_dims != arg.array_dims) return false;
        if (param.kind != arg.kind || param.user_type_name != arg.user_type_name) return false;
        if (param.array_dims == 2 && param.dim2 != arg.dim2) return false;
        return true;
    }
    if (param.isFloatScalar() && arg.isIntegralScalar()) {
        if (out_widen) *out_widen = true;
        return true;
    }
    if (param.isFloatScalar() && arg.isFloatScalar()) return true;
    if (param.isIntegralScalar() && arg.isIntegralScalar()) return true;
    if (param.isUserObjectScalar() && arg.isUserObjectScalar() &&
        param.user_type_name == arg.user_type_name) {
        return true;
    }
    return false;
}

/// Returns true if `t` can appear in a boolean context (conditions and `!`/`&&`/`||`).
bool SemanticAnalyzer::isBoolCompatible(const SemType& t) const {
    return t.isError() || t.isNumericScalar();
}

/// Returns combined human-readable dumps of the symbol table and class memory layouts.
std::string SemanticAnalyzer::dumpText() const {
    return symtab_.toText() + "\n" + types_.memoryLayoutToText();
}

/// Returns a combined JSON object containing the pre-serialized `scopes` and `layouts` arrays.
std::string SemanticAnalyzer::dumpJson() const {
    JsonWriter jw;
    jw.beginObject();
    jw.key("scopes");
    // Embed pre-serialized arrays cleanly
    std::string scopes_json = symtab_.toJson();
    std::string layouts_json = types_.memoryLayoutToJson();
    jw.endObject();
    // Build combined JSON cleanly using raw embedded arrays
    std::ostringstream oss;
    oss << "{\n  \"scopes\": " << scopes_json << ",\n  \"layouts\": " << layouts_json << "\n}";
    return oss.str();
}

}  // namespace prismcc
