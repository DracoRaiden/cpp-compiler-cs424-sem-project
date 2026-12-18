/* =============================================================================
 * parser.y — Bison LALR(1) grammar and AST builder for PrismCC++ (Phase 2).
 *
 * Designed for 0 shift/reduce and 0 reduce/reduce conflicts via:
 *   - Lexer feedback (`g_registered_types`) that classifies declared class/struct
 *     names as `TOK_TYPE_NAME` instead of `TOK_ID` (resolving C++'s typedef-name
 *     ambiguity and distinguishing constructors from member calls).
 *   - Explicit `LOWER_THAN_ELSE` vs `TOK_ELSE` precedence for dangling `else`.
 *   - Non-empty `arg_list` on global constructor-style `global_var_decl` so it
 *     cannot collide with zero-parameter `func_decl` at the `')'` lookahead.
 *   - Stratified (layered) expression non-terminals encoding C++ precedence.
 *
 * The completed AST root is stored in `prismcc::g_ast_root`.
 * ============================================================================= */

/* Placed into the generated parser header so `%union` can reference `MemberItem`. */
%code requires {
#include "parser/ast.hpp"
#include <string>
#include <vector>

namespace prismcc {
/// Temporary tagged wrapper held in `class_body` while parsing a class/struct,
/// allowing interleaved `public:`/`private:` labels and member declarations to
/// be resolved sequentially once the closing `}` is reduced.
struct MemberItem {
    bool is_access_spec = false;
    AccessSpec access = AccessSpec::Public;
    std::unique_ptr<FieldDecl> field;
    std::unique_ptr<MethodDecl> method;
};
}  // namespace prismcc
}

%{
#include "lexer/token.hpp"
#include "parser/ast.hpp"
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

extern int yylex();
extern char* yytext;
void yyerror(const char* msg);

namespace prismcc {
/// Owning pointer to the root AST node produced by `yyparse()`; consumed by Phase 3+.
std::unique_ptr<Program> g_ast_root;
}

using namespace prismcc;

/// Transfers a heap-allocated lexer string (from `%union.sval`) by value and frees it.
static std::string takeStr(std::string* s) {
    if (!s) return "";
    std::string out = *s;
    delete s;
    return out;
}

/// Wraps a raw AST pointer stored in Bison's POD-friendly `%union` into `unique_ptr`.
template <typename T>
static std::unique_ptr<T> wrap(T* p) {
    return std::unique_ptr<T>(p);
}

/// Stamps `n` with the lexer's current token coordinates (`g_tok_line`, `g_tok_col`).
static void attachLoc(ASTNode* n) {
    if (n) {
        n->line = prismcc::g_tok_line;
        n->col = prismcc::g_tok_col;
    }
}
%}

/* Raw pointers are used because Bison's `%union` requires trivially copyable types;
   semantic actions transfer ownership into `std::unique_ptr` via `wrap()` / `takeStr()`. */
%union {
    long long ival;
    double fval;
    char cval;
    std::string* sval;
    prismcc::TypeRef* type_ref;
    prismcc::Program* prog;
    prismcc::TopLevelDecl* top_decl;
    prismcc::ClassDecl* cls_decl;
    prismcc::FuncDecl* fn_decl;
    prismcc::VarDecl* var_decl;
    prismcc::ParamDecl* param_decl;
    prismcc::BlockStmt* block_stmt;
    prismcc::Stmt* stmt;
    prismcc::Expr* expr;
    prismcc::MemberItem* mem_item;
    prismcc::CoutItem* cout_item;
    prismcc::AssignOp assign_op;
    std::vector<prismcc::TopLevelDecl>* top_list;
    std::vector<prismcc::MemberItem*>* mem_list;
    std::vector<std::unique_ptr<prismcc::ParamDecl>>* param_list;
    std::vector<std::unique_ptr<prismcc::Stmt>>* stmt_list;
    std::vector<std::unique_ptr<prismcc::Expr>>* expr_list;
    std::vector<prismcc::CoutItem>* cout_list;
}

%token TOK_INT TOK_FLOAT TOK_BOOL TOK_CHAR TOK_VOID TOK_CONST
%token TOK_STRUCT TOK_CLASS TOK_PUBLIC TOK_PRIVATE
%token TOK_IF TOK_ELSE TOK_WHILE TOK_DO TOK_FOR
%token TOK_RETURN TOK_BREAK TOK_CONTINUE
%token TOK_COUT TOK_CIN TOK_ENDL
%token TOK_SHL TOK_SHR
%token TOK_EQ TOK_NEQ TOK_LE TOK_GE TOK_AND TOK_OR
%token TOK_INC TOK_DEC
%token TOK_ADD_ASSIGN TOK_SUB_ASSIGN TOK_MUL_ASSIGN TOK_DIV_ASSIGN

%token <ival> TOK_INT_LIT TOK_TRUE TOK_FALSE
%token <fval> TOK_FLOAT_LIT
%token <cval> TOK_CHAR_LIT
%token <sval> TOK_STR_LIT TOK_ID TOK_TYPE_NAME

/* Dangling-else resolution: `TOK_ELSE` has higher precedence than the dummy
   `LOWER_THAN_ELSE` tag on `if (e) s`, forcing Bison to shift `else` and bind
   it to the innermost unmatched `if` without reporting a shift/reduce conflict. */
%nonassoc LOWER_THAN_ELSE
%nonassoc TOK_ELSE

/* Operator precedence & associativity (lowest to highest).
   Main expression precedence is also encoded structurally via layered rules in
   Section 5; these declarations disambiguate unary prefixes and `%prec` tags. */
%right '=' TOK_ADD_ASSIGN TOK_SUB_ASSIGN TOK_MUL_ASSIGN TOK_DIV_ASSIGN
%left TOK_OR
%left TOK_AND
%left TOK_EQ TOK_NEQ
%left '<' '>' TOK_LE TOK_GE
%left '+' '-'
%left '*' '/' '%'
%right UNARY_MINUS '!' PREFIX_INC PREFIX_DEC
%left '.' '[' ']' '(' ')' TOK_INC TOK_DEC

%type <prog> program
%type <top_list> top_level_list
%type <top_decl> top_level_decl
%type <cls_decl> class_decl struct_decl
%type <mem_list> class_body
%type <mem_item> class_item member_decl field_decl
%type <type_ref> type_spec
%type <fn_decl> func_decl
%type <param_list> param_list_opt param_list
%type <param_decl> param
%type <var_decl> global_var_decl local_var_decl var_decl_core
%type <block_stmt> block
%type <stmt_list> stmt_list_opt stmt_list
%type <stmt> stmt expr_stmt if_stmt while_stmt do_while_stmt for_stmt return_stmt break_stmt continue_stmt cout_stmt cin_stmt
%type <expr> for_cond for_update expr assign_expr logical_or_expr logical_and_expr equality_expr relational_expr additive_expr multiplicative_expr unary_expr postfix_expr primary_expr
%type <assign_op> assign_op
%type <expr_list> arg_list_opt arg_list cin_chain
%type <cout_list> cout_chain
%type <cout_item> cout_item

%%

/* ==================== 1. PROGRAM & TOP-LEVEL ==================== */
program
    : top_level_list
        {
            auto p = new Program();
            p->decls = std::move(*$1);
            delete $1;
            prismcc::g_ast_root = wrap(p);
            $$ = p;
        }
    | /* empty */
        {
            auto p = new Program();
            prismcc::g_ast_root = wrap(p);
            $$ = p;
        }
    ;

top_level_list
    : top_level_list top_level_decl
        {
            $1->push_back(std::move(*$2));
            delete $2;
            $$ = $1;
        }
    | top_level_decl
        {
            auto vec = new std::vector<TopLevelDecl>();
            vec->push_back(std::move(*$1));
            delete $1;
            $$ = vec;
        }
    ;

top_level_decl
    : class_decl
        {
            auto d = new TopLevelDecl();
            d->kind = TopLevelKind::Class;
            d->class_decl = wrap($1);
            $$ = d;
        }
    | struct_decl
        {
            auto d = new TopLevelDecl();
            d->kind = TopLevelKind::Class;
            d->class_decl = wrap($1);
            $$ = d;
        }
    | func_decl
        {
            auto d = new TopLevelDecl();
            d->kind = TopLevelKind::Func;
            d->func_decl = wrap($1);
            $$ = d;
        }
    | global_var_decl
        {
            auto d = new TopLevelDecl();
            d->kind = TopLevelKind::GlobalVar;
            d->var_decl = wrap($1);
            $$ = d;
        }
    ;

/* ==================== 2. CLASSES & STRUCTS ==================== */
/* The mid-rule action registers the class/struct name in `g_registered_types`
   *before* shifting `'{'` so the lexer's 1-token lookahead inside `class_body`
   immediately emits `TOK_TYPE_NAME` for constructors and self-references.
   Because Bison counts a mid-rule action as symbol $3, `'{'` is $4 and
   `class_body` shifts to $5. */
class_decl
    : TOK_CLASS TOK_ID { prismcc::g_registered_types.insert(*$2); } '{' class_body '}' ';'
        {
            auto c = new ClassDecl();
            c->is_struct = false;
            c->name = takeStr($2);
            attachLoc(c);
            /* `class` members default to private until an explicit access specifier appears. */
            AccessSpec cur = AccessSpec::Private;
            for (MemberItem* item : *$5) {
                if (item->is_access_spec) {
                    cur = item->access;
                } else if (item->field) {
                    item->field->access = cur;
                    c->fields.push_back(std::move(item->field));
                } else if (item->method) {
                    item->method->access = cur;
                    c->methods.push_back(std::move(item->method));
                }
                delete item;
            }
            delete $5;
            $$ = c;
        }
    ;

/* Same pre-'{' registration as `class_decl` (mid-rule is $3, `class_body` is $5),
   except `struct` members default to public. */
struct_decl
    : TOK_STRUCT TOK_ID { prismcc::g_registered_types.insert(*$2); } '{' class_body '}' ';'
        {
            auto c = new ClassDecl();
            c->is_struct = true;
            c->name = takeStr($2);
            attachLoc(c);
            AccessSpec cur = AccessSpec::Public;
            for (MemberItem* item : *$5) {
                if (item->is_access_spec) {
                    cur = item->access;
                } else if (item->field) {
                    item->field->access = cur;
                    c->fields.push_back(std::move(item->field));
                } else if (item->method) {
                    item->method->access = cur;
                    c->methods.push_back(std::move(item->method));
                }
                delete item;
            }
            delete $5;
            $$ = c;
        }
    ;

class_body
    : class_body class_item
        {
            $1->push_back($2);
            $$ = $1;
        }
    | /* empty */
        {
            $$ = new std::vector<MemberItem*>();
        }
    ;

class_item
    : TOK_PUBLIC ':'
        {
            auto m = new MemberItem();
            m->is_access_spec = true;
            m->access = AccessSpec::Public;
            $$ = m;
        }
    | TOK_PRIVATE ':'
        {
            auto m = new MemberItem();
            m->is_access_spec = true;
            m->access = AccessSpec::Private;
            $$ = m;
        }
    | member_decl
        {
            $$ = $1;
        }
    ;

/* Constructors are recognized by `TOK_TYPE_NAME` (registered via the mid-rule action
   on the enclosing class/struct), avoiding conflict with `type_spec TOK_ID (...)`. */
member_decl
    : TOK_TYPE_NAME '(' param_list_opt ')' block
        {
            auto m = new MemberItem();
            auto md = new MethodDecl();
            md->is_constructor = true;
            md->name = takeStr($1);
            md->return_type.base_name = "void";
            md->params = std::move(*$3);
            delete $3;
            md->body = wrap($5);
            md->line = $5->line;
            md->col = $5->col;
            m->method = wrap(md);
            $$ = m;
        }
    | type_spec TOK_ID '(' param_list_opt ')' block
        {
            auto m = new MemberItem();
            auto md = new MethodDecl();
            md->is_constructor = false;
            md->return_type = *$1;
            md->line = $1->line;
            md->col = $1->col;
            delete $1;
            md->name = takeStr($2);
            md->params = std::move(*$4);
            delete $4;
            md->body = wrap($6);
            m->method = wrap(md);
            $$ = m;
        }
    | field_decl
        {
            $$ = $1;
        }
    ;

field_decl
    : type_spec TOK_ID ';'
        {
            auto m = new MemberItem();
            auto f = new FieldDecl();
            f->type = *$1;
            f->line = $1->line;
            f->col = $1->col;
            delete $1;
            f->name = takeStr($2);
            m->field = wrap(f);
            $$ = m;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']' ';'
        {
            auto m = new MemberItem();
            auto f = new FieldDecl();
            f->type = *$1;
            f->type.array_dims = 1;
            f->type.dim1 = static_cast<int>($4);
            f->line = $1->line;
            f->col = $1->col;
            delete $1;
            f->name = takeStr($2);
            m->field = wrap(f);
            $$ = m;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']' '[' TOK_INT_LIT ']' ';'
        {
            auto m = new MemberItem();
            auto f = new FieldDecl();
            f->type = *$1;
            f->type.array_dims = 2;
            f->type.dim1 = static_cast<int>($4);
            f->type.dim2 = static_cast<int>($7);
            f->line = $1->line;
            f->col = $1->col;
            delete $1;
            f->name = takeStr($2);
            m->field = wrap(f);
            $$ = m;
        }
    ;

/* ==================== 3. TYPES, FUNCTIONS & VARIABLES ==================== */
type_spec
    : TOK_INT       { auto t = new TypeRef(); t->base_name = "int";   t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    | TOK_FLOAT     { auto t = new TypeRef(); t->base_name = "float"; t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    | TOK_BOOL      { auto t = new TypeRef(); t->base_name = "bool";  t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    | TOK_CHAR      { auto t = new TypeRef(); t->base_name = "char";  t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    | TOK_VOID      { auto t = new TypeRef(); t->base_name = "void";  t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    | TOK_TYPE_NAME { auto t = new TypeRef(); t->base_name = takeStr($1); t->line = g_tok_line; t->col = g_tok_col; $$ = t; }
    ;

func_decl
    : type_spec TOK_ID '(' param_list_opt ')' block
        {
            auto f = new FuncDecl();
            f->return_type = *$1;
            f->line = $1->line;
            f->col = $1->col;
            delete $1;
            f->name = takeStr($2);
            f->params = std::move(*$4);
            delete $4;
            f->body = wrap($6);
            $$ = f;
        }
    ;

param_list_opt
    : param_list { $$ = $1; }
    | /* empty */ { $$ = new std::vector<std::unique_ptr<ParamDecl>>(); }
    ;

param_list
    : param_list ',' param
        {
            $1->push_back(wrap($3));
            $$ = $1;
        }
    | param
        {
            auto vec = new std::vector<std::unique_ptr<ParamDecl>>();
            vec->push_back(wrap($1));
            $$ = vec;
        }
    ;

param
    : type_spec TOK_ID
        {
            auto p = new ParamDecl();
            p->type = *$1;
            p->line = $1->line;
            p->col = $1->col;
            delete $1;
            p->name = takeStr($2);
            $$ = p;
        }
    | type_spec TOK_ID '[' ']'
        {
            auto p = new ParamDecl();
            p->type = *$1;
            p->type.array_dims = 1;
            p->type.is_array_param = true;
            p->line = $1->line;
            p->col = $1->col;
            delete $1;
            p->name = takeStr($2);
            $$ = p;
        }
    | type_spec TOK_ID '[' ']' '[' TOK_INT_LIT ']'
        {
            auto p = new ParamDecl();
            p->type = *$1;
            p->type.array_dims = 2;
            p->type.is_array_param = true;
            p->type.dim2 = static_cast<int>($6);
            p->line = $1->line;
            p->col = $1->col;
            delete $1;
            p->name = takeStr($2);
            $$ = p;
        }
    ;

/* Global variable declarations keep non-empty `arg_list` for the constructor form
   so `func_decl` (which allows empty `param_list_opt`) has zero LALR(1) conflicts
   when looking ahead at `')'` after `T name(`. (Use `T name;` for default-init.) */
global_var_decl
    : type_spec TOK_ID ';'
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    | type_spec TOK_ID '=' expr ';'
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            v->init_expr = wrap($4);
            $$ = v;
        }
    | type_spec TOK_ID '(' arg_list ')' ';'
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            v->is_ctor_call = true;
            v->ctor_args = std::move(*$4);
            delete $4;
            $$ = v;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']' ';'
        {
            auto v = new VarDecl();
            v->type = *$1; v->type.array_dims = 1; v->type.dim1 = static_cast<int>($4);
            v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']' '[' TOK_INT_LIT ']' ';'
        {
            auto v = new VarDecl();
            v->type = *$1; v->type.array_dims = 2; v->type.dim1 = static_cast<int>($4); v->type.dim2 = static_cast<int>($7);
            v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    | TOK_CONST type_spec TOK_ID '=' expr ';'
        {
            auto v = new VarDecl();
            v->is_const = true;
            v->type = *$2; v->line = $2->line; v->col = $2->col; delete $2;
            v->name = takeStr($3);
            v->init_expr = wrap($5);
            $$ = v;
        }
    ;

local_var_decl
    : var_decl_core ';' { $$ = $1; }
    | TOK_CONST type_spec TOK_ID '=' expr ';'
        {
            auto v = new VarDecl();
            v->is_const = true;
            v->type = *$2; v->line = $2->line; v->col = $2->col; delete $2;
            v->name = takeStr($3);
            v->init_expr = wrap($5);
            $$ = v;
        }
    ;

/* Factored without a trailing `';'` so both `local_var_decl` and `for`-loop
   initializers share the same productions. Empty `arg_list_opt` is safe here
   because nested function definitions are disallowed inside blocks. */
var_decl_core
    : type_spec TOK_ID
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    | type_spec TOK_ID '=' expr
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            v->init_expr = wrap($4);
            $$ = v;
        }
    | type_spec TOK_ID '(' arg_list_opt ')'
        {
            auto v = new VarDecl();
            v->type = *$1; v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            v->is_ctor_call = true;
            v->ctor_args = std::move(*$4);
            delete $4;
            $$ = v;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']'
        {
            auto v = new VarDecl();
            v->type = *$1; v->type.array_dims = 1; v->type.dim1 = static_cast<int>($4);
            v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    | type_spec TOK_ID '[' TOK_INT_LIT ']' '[' TOK_INT_LIT ']'
        {
            auto v = new VarDecl();
            v->type = *$1; v->type.array_dims = 2; v->type.dim1 = static_cast<int>($4); v->type.dim2 = static_cast<int>($7);
            v->line = $1->line; v->col = $1->col; delete $1;
            v->name = takeStr($2);
            $$ = v;
        }
    ;

/* ==================== 4. STATEMENTS & CONTROL FLOW ==================== */
block
    : '{' stmt_list_opt '}'
        {
            auto b = new BlockStmt();
            attachLoc(b);
            b->stmts = std::move(*$2);
            delete $2;
            $$ = b;
        }
    ;

stmt_list_opt
    : stmt_list { $$ = $1; }
    | /* empty */ { $$ = new std::vector<std::unique_ptr<Stmt>>(); }
    ;

stmt_list
    : stmt_list stmt
        {
            $1->push_back(wrap($2));
            $$ = $1;
        }
    | stmt
        {
            auto vec = new std::vector<std::unique_ptr<Stmt>>();
            vec->push_back(wrap($1));
            $$ = vec;
        }
    ;

stmt
    : local_var_decl
        {
            auto s = new VarDeclStmt();
            s->line = $1->line;
            s->col = $1->col;
            s->decl = wrap($1);
            $$ = s;
        }
    | expr_stmt     { $$ = $1; }
    | block         { $$ = $1; }
    | if_stmt       { $$ = $1; }
    | while_stmt    { $$ = $1; }
    | do_while_stmt { $$ = $1; }
    | for_stmt      { $$ = $1; }
    | return_stmt   { $$ = $1; }
    | break_stmt    { $$ = $1; }
    | continue_stmt { $$ = $1; }
    | cout_stmt     { $$ = $1; }
    | cin_stmt      { $$ = $1; }
    ;

expr_stmt
    : expr ';'
        {
            auto s = new ExprStmt();
            s->line = $1->line; s->col = $1->col;
            s->expr = wrap($1);
            $$ = s;
        }
    | ';'
        {
            auto s = new ExprStmt();
            attachLoc(s);
            $$ = s;
        }
    ;

/* `%prec LOWER_THAN_ELSE` makes Bison prefer shifting `TOK_ELSE` when present. */
if_stmt
    : TOK_IF '(' expr ')' stmt %prec LOWER_THAN_ELSE
        {
            auto s = new IfStmt();
            s->line = $3->line; s->col = $3->col;
            s->cond = wrap($3);
            s->then_branch = wrap($5);
            $$ = s;
        }
    | TOK_IF '(' expr ')' stmt TOK_ELSE stmt
        {
            auto s = new IfStmt();
            s->line = $3->line; s->col = $3->col;
            s->cond = wrap($3);
            s->then_branch = wrap($5);
            s->else_branch = wrap($7);
            $$ = s;
        }
    ;

while_stmt
    : TOK_WHILE '(' expr ')' stmt
        {
            auto s = new WhileStmt();
            s->line = $3->line; s->col = $3->col;
            s->cond = wrap($3);
            s->body = wrap($5);
            $$ = s;
        }
    ;

do_while_stmt
    : TOK_DO stmt TOK_WHILE '(' expr ')' ';'
        {
            auto s = new DoWhileStmt();
            s->line = $2->line; s->col = $2->col;
            s->body = wrap($2);
            s->cond = wrap($5);
            $$ = s;
        }
    ;

for_stmt
    : TOK_FOR '(' var_decl_core ';' for_cond ';' for_update ')' stmt
        {
            auto s = new ForStmt();
            s->line = $3->line; s->col = $3->col;
            s->init_decl = wrap($3);
            if ($5) s->cond = wrap($5);
            if ($7) s->update = wrap($7);
            s->body = wrap($9);
            $$ = s;
        }
    | TOK_FOR '(' expr ';' for_cond ';' for_update ')' stmt
        {
            auto s = new ForStmt();
            s->line = $3->line; s->col = $3->col;
            s->init_expr = wrap($3);
            if ($5) s->cond = wrap($5);
            if ($7) s->update = wrap($7);
            s->body = wrap($9);
            $$ = s;
        }
    | TOK_FOR '(' ';' for_cond ';' for_update ')' stmt
        {
            auto s = new ForStmt();
            attachLoc(s);
            if ($4) s->cond = wrap($4);
            if ($6) s->update = wrap($6);
            s->body = wrap($8);
            $$ = s;
        }
    ;

for_cond
    : expr        { $$ = $1; }
    | /* empty */ { $$ = nullptr; }
    ;

for_update
    : expr        { $$ = $1; }
    | /* empty */ { $$ = nullptr; }
    ;

return_stmt
    : TOK_RETURN expr ';'
        {
            auto s = new ReturnStmt();
            s->line = $2->line; s->col = $2->col;
            s->expr = wrap($2);
            $$ = s;
        }
    | TOK_RETURN ';'
        {
            auto s = new ReturnStmt();
            attachLoc(s);
            $$ = s;
        }
    ;

break_stmt
    : TOK_BREAK ';'
        {
            auto s = new BreakStmt();
            attachLoc(s);
            $$ = s;
        }
    ;

continue_stmt
    : TOK_CONTINUE ';'
        {
            auto s = new ContinueStmt();
            attachLoc(s);
            $$ = s;
        }
    ;

cout_stmt
    : TOK_COUT cout_chain ';'
        {
            auto s = new CoutStmt();
            attachLoc(s);
            s->items = std::move(*$2);
            delete $2;
            $$ = s;
        }
    ;

cout_chain
    : cout_chain TOK_SHL cout_item
        {
            $1->push_back(std::move(*$3));
            delete $3;
            $$ = $1;
        }
    | TOK_SHL cout_item
        {
            auto vec = new std::vector<CoutItem>();
            vec->push_back(std::move(*$2));
            delete $2;
            $$ = vec;
        }
    ;

cout_item
    : expr
        {
            auto item = new CoutItem();
            item->is_endl = false;
            item->expr = wrap($1);
            $$ = item;
        }
    | TOK_ENDL
        {
            auto item = new CoutItem();
            item->is_endl = true;
            $$ = item;
        }
    ;

cin_stmt
    : TOK_CIN cin_chain ';'
        {
            auto s = new CinStmt();
            attachLoc(s);
            s->targets = std::move(*$2);
            delete $2;
            $$ = s;
        }
    ;

cin_chain
    : cin_chain TOK_SHR unary_expr
        {
            $1->push_back(wrap($3));
            $$ = $1;
        }
    | TOK_SHR unary_expr
        {
            auto vec = new std::vector<std::unique_ptr<Expr>>();
            vec->push_back(wrap($2));
            $$ = vec;
        }
    ;

/* ==================== 5. EXPRESSIONS ==================== */
/* Layered expression hierarchy (lowest to highest precedence):
     assign (right-assoc) -> logical_or -> logical_and -> equality ->
     relational -> additive -> multiplicative -> unary (right-assoc) ->
     postfix (left-assoc) -> primary.
   Left-recursive binary rules enforce left-to-right associativity; `assign_expr`
   restricts its LHS to `unary_expr` (lvalue check is finalized in Phase 3). */
expr
    : assign_expr { $$ = $1; }
    ;

assign_expr
    : unary_expr assign_op assign_expr
        {
            auto e = new AssignExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = $2;
            e->lhs = wrap($1);
            e->rhs = wrap($3);
            $$ = e;
        }
    | logical_or_expr { $$ = $1; }
    ;

assign_op
    : '='            { $$ = AssignOp::Assign; }
    | TOK_ADD_ASSIGN { $$ = AssignOp::AddAssign; }
    | TOK_SUB_ASSIGN { $$ = AssignOp::SubAssign; }
    | TOK_MUL_ASSIGN { $$ = AssignOp::MulAssign; }
    | TOK_DIV_ASSIGN { $$ = AssignOp::DivAssign; }
    ;

logical_or_expr
    : logical_or_expr TOK_OR logical_and_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Or;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | logical_and_expr { $$ = $1; }
    ;

logical_and_expr
    : logical_and_expr TOK_AND equality_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::And;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | equality_expr { $$ = $1; }
    ;

equality_expr
    : equality_expr TOK_EQ relational_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Eq;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | equality_expr TOK_NEQ relational_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Neq;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | relational_expr { $$ = $1; }
    ;

relational_expr
    : relational_expr '<' additive_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Lt;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | relational_expr '>' additive_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Gt;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | relational_expr TOK_LE additive_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Le;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | relational_expr TOK_GE additive_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Ge;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | additive_expr { $$ = $1; }
    ;

additive_expr
    : additive_expr '+' multiplicative_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Add;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | additive_expr '-' multiplicative_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Sub;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | multiplicative_expr { $$ = $1; }
    ;

multiplicative_expr
    : multiplicative_expr '*' unary_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Mul;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | multiplicative_expr '/' unary_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Div;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | multiplicative_expr '%' unary_expr
        {
            auto e = new BinaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = BinaryOp::Mod;
            e->lhs = wrap($1); e->rhs = wrap($3);
            $$ = e;
        }
    | unary_expr { $$ = $1; }
    ;

unary_expr
    : '-' unary_expr %prec UNARY_MINUS
        {
            auto e = new UnaryExpr();
            e->line = $2->line; e->col = $2->col;
            e->op = UnaryOp::Neg;
            e->operand = wrap($2);
            $$ = e;
        }
    | '!' unary_expr
        {
            auto e = new UnaryExpr();
            e->line = $2->line; e->col = $2->col;
            e->op = UnaryOp::Not;
            e->operand = wrap($2);
            $$ = e;
        }
    | TOK_INC unary_expr %prec PREFIX_INC
        {
            auto e = new UnaryExpr();
            e->line = $2->line; e->col = $2->col;
            e->op = UnaryOp::PreInc;
            e->operand = wrap($2);
            $$ = e;
        }
    | TOK_DEC unary_expr %prec PREFIX_DEC
        {
            auto e = new UnaryExpr();
            e->line = $2->line; e->col = $2->col;
            e->op = UnaryOp::PreDec;
            e->operand = wrap($2);
            $$ = e;
        }
    | postfix_expr { $$ = $1; }
    ;

postfix_expr
    : primary_expr { $$ = $1; }
    | postfix_expr '[' expr ']'
        {
            auto e = new IndexExpr();
            e->line = $1->line; e->col = $1->col;
            e->base = wrap($1);
            e->index = wrap($3);
            $$ = e;
        }
    | postfix_expr '.' TOK_ID
        {
            auto e = new MemberExpr();
            e->line = $1->line; e->col = $1->col;
            e->base = wrap($1);
            e->member_name = takeStr($3);
            $$ = e;
        }
    | postfix_expr '.' TOK_ID '(' arg_list_opt ')'
        {
            auto e = new MethodCallExpr();
            e->line = $1->line; e->col = $1->col;
            e->base = wrap($1);
            e->method_name = takeStr($3);
            e->args = std::move(*$5);
            delete $5;
            $$ = e;
        }
    | TOK_ID '(' arg_list_opt ')'
        {
            auto e = new CallExpr();
            attachLoc(e);
            e->callee = takeStr($1);
            e->args = std::move(*$3);
            delete $3;
            $$ = e;
        }
    | postfix_expr TOK_INC
        {
            auto e = new UnaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = UnaryOp::PostInc;
            e->operand = wrap($1);
            $$ = e;
        }
    | postfix_expr TOK_DEC
        {
            auto e = new UnaryExpr();
            e->line = $1->line; e->col = $1->col;
            e->op = UnaryOp::PostDec;
            e->operand = wrap($1);
            $$ = e;
        }
    ;

primary_expr
    : TOK_ID
        {
            auto e = new IdExpr();
            attachLoc(e);
            e->name = takeStr($1);
            $$ = e;
        }
    | TOK_INT_LIT
        {
            auto e = new IntLitExpr();
            attachLoc(e);
            e->value = $1;
            $$ = e;
        }
    | TOK_FLOAT_LIT
        {
            auto e = new FloatLitExpr();
            attachLoc(e);
            e->value = $1;
            $$ = e;
        }
    | TOK_CHAR_LIT
        {
            auto e = new CharLitExpr();
            attachLoc(e);
            e->value = $1;
            $$ = e;
        }
    | TOK_STR_LIT
        {
            auto e = new StrLitExpr();
            attachLoc(e);
            e->value = takeStr($1);
            $$ = e;
        }
    | TOK_TRUE
        {
            auto e = new BoolLitExpr();
            attachLoc(e);
            e->value = true;
            $$ = e;
        }
    | TOK_FALSE
        {
            auto e = new BoolLitExpr();
            attachLoc(e);
            e->value = false;
            $$ = e;
        }
    | '(' expr ')'
        {
            $$ = $2;
        }
    ;

arg_list_opt
    : arg_list { $$ = $1; }
    | /* empty */ { $$ = new std::vector<std::unique_ptr<Expr>>(); }
    ;

arg_list
    : arg_list ',' expr
        {
            $1->push_back(wrap($3));
            $$ = $1;
        }
    | expr
        {
            auto vec = new std::vector<std::unique_ptr<Expr>>();
            vec->push_back(wrap($1));
            $$ = vec;
        }
    ;

%%

/// Bison error callback: forwards syntax errors with the offending token and
/// lexer coordinates to the shared Phase 2 diagnostic engine.
void yyerror(const char* msg) {
    if (prismcc::g_diag) {
        std::string tok = (yytext && yytext[0]) ? std::string(" near '") + yytext + "'" : " at end of input";
        prismcc::g_diag->reportError(
            prismcc::DiagPhase::Parser,
            prismcc::g_tok_line, prismcc::g_tok_col,
            std::string(msg ? msg : "syntax error") + tok);
    }
}
