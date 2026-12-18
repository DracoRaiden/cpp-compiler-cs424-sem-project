// =============================================================================
// ast_printer.cpp — AST serialization implementation for PrismCC++ (Phase 2).
//
// Lowers the heterogeneous AST (`Program`, `Stmt`, `Expr`, declarations) into a
// uniform intermediate `TreeNode` representation first, so both `toAsciiTree`
// and `toJson` stay structurally consistent without duplicating traversal logic.
// =============================================================================
#include "parser/ast_printer.hpp"
#include "common/json_writer.hpp"

#include <sstream>

namespace prismcc {

namespace {

/// Format-agnostic tree node shared by the ASCII and JSON emitters.
struct TreeNode {
    std::string kind;
    std::string label;
    int line = 0;
    int col = 0;
    std::string type_info; // Non-empty only when Phase 3 populated a valid SemType
    std::vector<TreeNode> children;
};

TreeNode makeExprTree(const Expr* e);
TreeNode makeStmtTree(const Stmt* s);

/// Converts a variable declaration (local, global, or `for`-init) into a `TreeNode`,
/// attaching synthetic `Init` / `CtorArgs` wrapper nodes when present.
TreeNode makeVarDeclTree(const VarDecl* v) {
    TreeNode n;
    n.kind = "VarDecl";
    n.line = v->line;
    n.col = v->col;
    std::ostringstream oss;
    if (v->is_const) oss << "const ";
    oss << v->type.toString() << " " << v->name;
    if (v->is_ctor_call) oss << "(...)";
    n.label = oss.str();
    if (!v->sem_type.isError()) n.type_info = v->sem_type.toString();
    if (v->init_expr) {
        TreeNode init;
        init.kind = "Init";
        init.label = "initializer";
        init.children.push_back(makeExprTree(v->init_expr.get()));
        n.children.push_back(std::move(init));
    }
    if (v->is_ctor_call && !v->ctor_args.empty()) {
        TreeNode args;
        args.kind = "CtorArgs";
        args.label = "ctor_args";
        for (const auto& a : v->ctor_args) {
            args.children.push_back(makeExprTree(a.get()));
        }
        n.children.push_back(std::move(args));
    }
    return n;
}

/// Converts an expression subtree via RTTI dispatch (`dynamic_cast`),
/// preserving `inferred_type` when Phase 3 has resolved it (i.e., not `Error`).
TreeNode makeExprTree(const Expr* e) {
    TreeNode n;
    if (!e) {
        n.kind = "NullExpr";
        n.label = "<null>";
        return n;
    }
    n.line = e->line;
    n.col = e->col;
    if (!e->inferred_type.isError()) {
        n.type_info = e->inferred_type.toString();
    }

    if (auto* x = dynamic_cast<const IntLitExpr*>(e)) {
        n.kind = "IntLit";
        n.label = std::to_string(x->value);
    } else if (auto* x = dynamic_cast<const FloatLitExpr*>(e)) {
        n.kind = "FloatLit";
        std::ostringstream oss;
        oss << x->value;
        n.label = oss.str();
    } else if (auto* x = dynamic_cast<const CharLitExpr*>(e)) {
        n.kind = "CharLit";
        if (x->value == '\n') n.label = "'\\n'";
        else if (x->value == '\t') n.label = "'\\t'";
        else n.label = std::string("'") + x->value + "'";
    } else if (auto* x = dynamic_cast<const StrLitExpr*>(e)) {
        n.kind = "StrLit";
        n.label = "\"" + jsonEscape(x->value) + "\"";
    } else if (auto* x = dynamic_cast<const BoolLitExpr*>(e)) {
        n.kind = "BoolLit";
        n.label = x->value ? "true" : "false";
    } else if (auto* x = dynamic_cast<const IdExpr*>(e)) {
        n.kind = "Id";
        n.label = x->name;
    } else if (auto* x = dynamic_cast<const UnaryExpr*>(e)) {
        n.kind = "UnaryExpr";
        n.label = unaryOpStr(x->op);
        n.children.push_back(makeExprTree(x->operand.get()));
    } else if (auto* x = dynamic_cast<const BinaryExpr*>(e)) {
        n.kind = "BinaryExpr";
        n.label = binaryOpStr(x->op);
        n.children.push_back(makeExprTree(x->lhs.get()));
        n.children.push_back(makeExprTree(x->rhs.get()));
    } else if (auto* x = dynamic_cast<const AssignExpr*>(e)) {
        n.kind = "AssignExpr";
        n.label = assignOpStr(x->op);
        n.children.push_back(makeExprTree(x->lhs.get()));
        n.children.push_back(makeExprTree(x->rhs.get()));
    } else if (auto* x = dynamic_cast<const IndexExpr*>(e)) {
        n.kind = "IndexExpr";
        n.label = "[]";
        n.children.push_back(makeExprTree(x->base.get()));
        n.children.push_back(makeExprTree(x->index.get()));
    } else if (auto* x = dynamic_cast<const MemberExpr*>(e)) {
        n.kind = "MemberExpr";
        n.label = "." + x->member_name;
        n.children.push_back(makeExprTree(x->base.get()));
    } else if (auto* x = dynamic_cast<const CallExpr*>(e)) {
        n.kind = "CallExpr";
        n.label = x->callee + "()";
        for (const auto& a : x->args) {
            n.children.push_back(makeExprTree(a.get()));
        }
    } else if (auto* x = dynamic_cast<const MethodCallExpr*>(e)) {
        n.kind = "MethodCallExpr";
        n.label = "." + x->method_name + "()";
        n.children.push_back(makeExprTree(x->base.get()));
        for (const auto& a : x->args) {
            n.children.push_back(makeExprTree(a.get()));
        }
    }
    return n;
}

/// Converts a statement subtree into a `TreeNode`, using explicit wrapper nodes
/// (`Cond`, `Then`, `Else`, `Update`) where optional clauses would otherwise be ambiguous.
TreeNode makeStmtTree(const Stmt* s) {
    TreeNode n;
    if (!s) {
        n.kind = "NullStmt";
        n.label = "<null>";
        return n;
    }
    n.line = s->line;
    n.col = s->col;

    if (auto* x = dynamic_cast<const BlockStmt*>(s)) {
        n.kind = "Block";
        n.label = "{...}";
        for (const auto& st : x->stmts) {
            n.children.push_back(makeStmtTree(st.get()));
        }
    } else if (auto* x = dynamic_cast<const VarDeclStmt*>(s)) {
        return makeVarDeclTree(x->decl.get());
    } else if (auto* x = dynamic_cast<const ExprStmt*>(s)) {
        n.kind = "ExprStmt";
        n.label = x->expr ? "expr;" : ";";
        if (x->expr) n.children.push_back(makeExprTree(x->expr.get()));
    } else if (auto* x = dynamic_cast<const IfStmt*>(s)) {
        n.kind = "IfStmt";
        n.label = x->else_branch ? "if-else" : "if";
        TreeNode cond;
        cond.kind = "Cond";
        cond.label = "cond";
        cond.children.push_back(makeExprTree(x->cond.get()));
        n.children.push_back(std::move(cond));
        TreeNode th;
        th.kind = "Then";
        th.label = "then";
        th.children.push_back(makeStmtTree(x->then_branch.get()));
        n.children.push_back(std::move(th));
        if (x->else_branch) {
            TreeNode el;
            el.kind = "Else";
            el.label = "else";
            el.children.push_back(makeStmtTree(x->else_branch.get()));
            n.children.push_back(std::move(el));
        }
    } else if (auto* x = dynamic_cast<const WhileStmt*>(s)) {
        n.kind = "WhileStmt";
        n.label = "while";
        n.children.push_back(makeExprTree(x->cond.get()));
        n.children.push_back(makeStmtTree(x->body.get()));
    } else if (auto* x = dynamic_cast<const DoWhileStmt*>(s)) {
        n.kind = "DoWhileStmt";
        n.label = "do-while";
        n.children.push_back(makeStmtTree(x->body.get()));
        n.children.push_back(makeExprTree(x->cond.get()));
    } else if (auto* x = dynamic_cast<const ForStmt*>(s)) {
        n.kind = "ForStmt";
        n.label = "for";
        if (x->init_decl) n.children.push_back(makeVarDeclTree(x->init_decl.get()));
        else if (x->init_expr) n.children.push_back(makeExprTree(x->init_expr.get()));
        if (x->cond) {
            TreeNode c;
            c.kind = "Cond";
            c.label = "cond";
            c.children.push_back(makeExprTree(x->cond.get()));
            n.children.push_back(std::move(c));
        }
        if (x->update) {
            TreeNode u;
            u.kind = "Update";
            u.label = "update";
            u.children.push_back(makeExprTree(x->update.get()));
            n.children.push_back(std::move(u));
        }
        n.children.push_back(makeStmtTree(x->body.get()));
    } else if (auto* x = dynamic_cast<const ReturnStmt*>(s)) {
        n.kind = "ReturnStmt";
        n.label = "return";
        if (x->expr) n.children.push_back(makeExprTree(x->expr.get()));
    } else if (dynamic_cast<const BreakStmt*>(s)) {
        n.kind = "BreakStmt";
        n.label = "break";
    } else if (dynamic_cast<const ContinueStmt*>(s)) {
        n.kind = "ContinueStmt";
        n.label = "continue";
    } else if (auto* x = dynamic_cast<const CoutStmt*>(s)) {
        n.kind = "CoutStmt";
        n.label = "cout << ...";
        for (const auto& it : x->items) {
            if (it.is_endl) {
                TreeNode en;
                en.kind = "Endl";
                en.label = "endl";
                n.children.push_back(std::move(en));
            } else {
                n.children.push_back(makeExprTree(it.expr.get()));
            }
        }
    } else if (auto* x = dynamic_cast<const CinStmt*>(s)) {
        n.kind = "CinStmt";
        n.label = "cin >> ...";
        for (const auto& t : x->targets) {
            n.children.push_back(makeExprTree(t.get()));
        }
    }
    return n;
}

/// Converts the root `Program` and its top-level classes, functions, and globals.
TreeNode makeProgramTree(const Program& prog) {
    TreeNode root;
    root.kind = "Program";
    root.label = "TranslationUnit";
    root.line = 1;
    root.col = 1;

    for (const auto& d : prog.decls) {
        if (d.kind == TopLevelKind::Class && d.class_decl) {
            const ClassDecl* c = d.class_decl.get();
            TreeNode cn;
            cn.kind = c->is_struct ? "StructDecl" : "ClassDecl";
            cn.label = (c->is_struct ? "struct " : "class ") + c->name;
            cn.line = c->line;
            cn.col = c->col;
            for (const auto& f : c->fields) {
                TreeNode fn;
                fn.kind = "FieldDecl";
                fn.label = std::string(f->access == AccessSpec::Public ? "public: " : "private: ") +
                           f->type.toString() + " " + f->name;
                fn.line = f->line;
                fn.col = f->col;
                cn.children.push_back(std::move(fn));
            }
            for (const auto& m : c->methods) {
                TreeNode mn;
                mn.kind = m->is_constructor ? "ConstructorDecl" : "MethodDecl";
                std::ostringstream oss;
                oss << (m->access == AccessSpec::Public ? "public: " : "private: ");
                if (!m->is_constructor) oss << m->return_type.toString() << " ";
                oss << m->name << "(";
                for (size_t i = 0; i < m->params.size(); ++i) {
                    if (i > 0) oss << ", ";
                    oss << m->params[i]->type.toString() << " " << m->params[i]->name;
                }
                oss << ")";
                mn.label = oss.str();
                mn.line = m->line;
                mn.col = m->col;
                if (m->body) mn.children.push_back(makeStmtTree(m->body.get()));
                cn.children.push_back(std::move(mn));
            }
            root.children.push_back(std::move(cn));
        } else if (d.kind == TopLevelKind::Func && d.func_decl) {
            const FuncDecl* f = d.func_decl.get();
            TreeNode fn;
            fn.kind = "FuncDecl";
            std::ostringstream oss;
            oss << f->return_type.toString() << " " << f->name << "(";
            for (size_t i = 0; i < f->params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << f->params[i]->type.toString() << " " << f->params[i]->name;
            }
            oss << ")";
            fn.label = oss.str();
            fn.line = f->line;
            fn.col = f->col;
            if (f->body) fn.children.push_back(makeStmtTree(f->body.get()));
            root.children.push_back(std::move(fn));
        } else if (d.kind == TopLevelKind::GlobalVar && d.var_decl) {
            TreeNode vn = makeVarDeclTree(d.var_decl.get());
            vn.kind = "GlobalVarDecl";
            root.children.push_back(std::move(vn));
        }
    }
    return root;
}

/// Recursively formats `n` using box-drawing branches (`├──`, `└──`, `│`).
/// The root prints without a branch prefix; `type_info` is appended as `: <type>`.
void writeAsciiNode(std::ostringstream& oss, const TreeNode& n, const std::string& prefix,
                    bool is_last, bool is_root) {
    if (!is_root) {
        oss << prefix << (is_last ? "└── " : "├── ");
    }
    oss << n.kind;
    if (!n.label.empty()) {
        oss << " [" << n.label << "]";
    }
    if (!n.type_info.empty()) {
        oss << " : " << n.type_info;
    }
    if (n.line > 0) {
        oss << " (" << n.line << ":" << n.col << ")";
    }
    oss << "\n";

    std::string child_prefix = is_root ? "" : (prefix + (is_last ? "    " : "│   "));
    for (size_t i = 0; i < n.children.size(); ++i) {
        writeAsciiNode(oss, n.children[i], child_prefix, i + 1 == n.children.size(), false);
    }
}

/// Recursively serializes `n` into a JSON object; omits `"type"` when unannotated.
void writeJsonNode(JsonWriter& jw, const TreeNode& n) {
    jw.beginObject();
    jw.kv("kind", n.kind);
    jw.kv("label", n.label);
    jw.kv("line", n.line);
    jw.kv("col", n.col);
    if (!n.type_info.empty()) {
        jw.kv("type", n.type_info);
    }
    jw.key("children");
    jw.beginArray();
    for (const auto& c : n.children) {
        writeJsonNode(jw, c);
    }
    jw.endArray();
    jw.endObject();
}

}  // namespace

std::string ASTPrinter::toAsciiTree(const Program& prog) {
    TreeNode root = makeProgramTree(prog);
    std::ostringstream oss;
    writeAsciiNode(oss, root, "", true, true);
    return oss.str();
}

std::string ASTPrinter::toJson(const Program& prog) {
    TreeNode root = makeProgramTree(prog);
    JsonWriter jw;
    writeJsonNode(jw, root);
    return jw.str();
}

}  // namespace prismcc
