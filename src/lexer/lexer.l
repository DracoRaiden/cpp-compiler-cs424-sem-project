/*
 * PrismCC++ Flex lexer specification (Phase 1 — Lexical Analysis).
 * Scans a C++ subset into Bison tokens, tracks 1-based line/column positions
 * via YY_USER_ACTION, logs tokens in g_tokens, disambiguates user-defined type
 * names via g_registered_types, and performs non-fatal lexical error recovery.
 */

%option noyywrap nounput noinput

%{
#include "lexer/token.hpp"
#include "parser.tab.hpp"

#include <cstdlib>
#include <string>

// Snapshots the current cursor as the token's start position (g_tok_line,
// g_tok_col), then advances (g_line, g_col) across every matched character.
static void updateLoc(const char* text, int len) {
    prismcc::g_tok_line = prismcc::g_line;
    prismcc::g_tok_col = prismcc::g_col;
    for (int i = 0; i < len; ++i) {
        if (text[i] == '\n') {
            prismcc::g_line++;
            prismcc::g_col = 1;
        } else {
            prismcc::g_col++;
        }
    }
}

// Appends a matched token to g_tokens at its recorded start position.
static void recordTok(const std::string& type, const std::string& lexeme, const std::string& lit = "") {
    prismcc::Token t;
    t.type = type;
    t.lexeme = lexeme;
    t.literal_val = lit;
    t.line = prismcc::g_tok_line;
    t.col = prismcc::g_tok_col;
    prismcc::g_tokens.push_back(t);
}

// Translates a single backslash-escape specifier into its character value.
static char decodeEscape(char c) {
    switch (c) {
        case 'n':  return '\n';
        case 't':  return '\t';
        case 'r':  return '\r';
        case '\\': return '\\';
        case '"':  return '"';
        case '\'': return '\'';
        case '0':  return '\0';
        default:   return c;
    }
}

// Strips enclosing double quotes and decodes escape sequences.
static std::string parseStringLiteral(const char* raw, int len) {
    std::string out;
    for (int i = 1; i < len - 1; ++i) {
        if (raw[i] == '\\' && i + 1 < len - 1) {
            out.push_back(decodeEscape(raw[++i]));
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

// Strips enclosing single quotes and returns the decoded character value.
static char parseCharLiteral(const char* raw, int len) {
    if (len >= 4 && raw[1] == '\\') {
        return decodeEscape(raw[2]);
    }
    if (len >= 3) {
        return raw[1];
    }
    return '\0';
}

// Invoked automatically by Flex before every matched rule's action so cursor
// positions stay accurate even for skipped whitespace, comments, and errors.
#define YY_USER_ACTION updateLoc(yytext, yyleng);
%}

/* Exclusive start condition suppressing normal rules inside block comments. */
%x BLOCK_COMMENT

DIGIT       [0-9]
ID_START    [a-zA-Z_]
ID_CHAR     [a-zA-Z0-9_]
EXP         ([eE][+-]?{DIGIT}+)

%%

    /* Whitespace and single-line comments */
[ \t\r\n]+              { /* whitespace tracked by YY_USER_ACTION */ }

"//".*                  { /* single-line comment */ }

    /* Block comments: exclusive state ignores all INITIAL rules until close or EOF */
"/*"                    { BEGIN(BLOCK_COMMENT); }
<BLOCK_COMMENT>"*/"     { BEGIN(INITIAL); }
<BLOCK_COMMENT>\n       { /* line tracked by YY_USER_ACTION */ }
<BLOCK_COMMENT>.        { /* consume comment char */ }
<BLOCK_COMMENT><<EOF>>  {
                            if (prismcc::g_diag) {
                                prismcc::g_diag->reportError(
                                    prismcc::DiagPhase::Lexer,
                                    prismcc::g_tok_line, prismcc::g_tok_col,
                                    "Unterminated block comment '/*'");
                            }
                            /* Reset to INITIAL so any subsequent scan starts cleanly */
                            BEGIN(INITIAL);
                            return 0;
                        }

    /* Keywords and built-in I/O tokens (must precede the identifier rule) */
"int"                   { recordTok("TOK_INT", yytext); return TOK_INT; }
"float"                 { recordTok("TOK_FLOAT", yytext); return TOK_FLOAT; }
"bool"                  { recordTok("TOK_BOOL", yytext); return TOK_BOOL; }
"char"                  { recordTok("TOK_CHAR", yytext); return TOK_CHAR; }
"void"                  { recordTok("TOK_VOID", yytext); return TOK_VOID; }
"const"                 { recordTok("TOK_CONST", yytext); return TOK_CONST; }
"struct"                { recordTok("TOK_STRUCT", yytext); return TOK_STRUCT; }
"class"                 { recordTok("TOK_CLASS", yytext); return TOK_CLASS; }
"public"                { recordTok("TOK_PUBLIC", yytext); return TOK_PUBLIC; }
"private"               { recordTok("TOK_PRIVATE", yytext); return TOK_PRIVATE; }
"if"                    { recordTok("TOK_IF", yytext); return TOK_IF; }
"else"                  { recordTok("TOK_ELSE", yytext); return TOK_ELSE; }
"while"                 { recordTok("TOK_WHILE", yytext); return TOK_WHILE; }
"do"                    { recordTok("TOK_DO", yytext); return TOK_DO; }
"for"                   { recordTok("TOK_FOR", yytext); return TOK_FOR; }
"return"                { recordTok("TOK_RETURN", yytext); return TOK_RETURN; }
"break"                 { recordTok("TOK_BREAK", yytext); return TOK_BREAK; }
"continue"              { recordTok("TOK_CONTINUE", yytext); return TOK_CONTINUE; }
"true"                  { yylval.ival = 1; recordTok("TOK_TRUE", yytext, "1"); return TOK_TRUE; }
"false"                 { yylval.ival = 0; recordTok("TOK_FALSE", yytext, "0"); return TOK_FALSE; }
"cout"                  { recordTok("TOK_COUT", yytext); return TOK_COUT; }
"cin"                   { recordTok("TOK_CIN", yytext); return TOK_CIN; }
"endl"                  { recordTok("TOK_ENDL", yytext); return TOK_ENDL; }

    /* Numeric, character, and string literals */
({DIGIT}+"."{DIGIT}*{EXP}?|"."{DIGIT}+{EXP}?|{DIGIT}+{EXP}) {
                            yylval.fval = std::strtod(yytext, nullptr);
                            recordTok("TOK_FLOAT_LIT", yytext, yytext);
                            return TOK_FLOAT_LIT;
                        }

{DIGIT}+                {
                            yylval.ival = std::strtoll(yytext, nullptr, 10);
                            recordTok("TOK_INT_LIT", yytext, yytext);
                            return TOK_INT_LIT;
                        }

'([^'\\\n]|\\.)'       {
                            yylval.cval = parseCharLiteral(yytext, yyleng);
                            recordTok("TOK_CHAR_LIT", yytext, std::string(1, yylval.cval));
                            return TOK_CHAR_LIT;
                        }

\"([^\"\\\n]|\\.)*\"    {
                            std::string val = parseStringLiteral(yytext, yyleng);
                            yylval.sval = new std::string(val);
                            recordTok("TOK_STR_LIT", yytext, val);
                            return TOK_STR_LIT;
                        }

    /* Non-fatal recovery: report unterminated string and resume at newline/EOF */
\"([^\"\\\n]|\\.)*      {
                            if (prismcc::g_diag) {
                                prismcc::g_diag->reportError(
                                    prismcc::DiagPhase::Lexer,
                                    prismcc::g_tok_line, prismcc::g_tok_col,
                                    "Unterminated string literal");
                            }
                        }

    /* Identifiers & lexer hack: emit TOK_TYPE_NAME for parser-registered types */
{ID_START}{ID_CHAR}*    {
                            yylval.sval = new std::string(yytext);
                            if (prismcc::g_registered_types.count(yytext) > 0) {
                                recordTok("TOK_TYPE_NAME", yytext);
                                return TOK_TYPE_NAME;
                            }
                            recordTok("TOK_ID", yytext);
                            return TOK_ID;
                        }

    /* Multi-character operators (Flex resolves overlaps via longest match) */
"=="                    { recordTok("TOK_EQ", yytext); return TOK_EQ; }
"!="                    { recordTok("TOK_NEQ", yytext); return TOK_NEQ; }
"<="                    { recordTok("TOK_LE", yytext); return TOK_LE; }
">="                    { recordTok("TOK_GE", yytext); return TOK_GE; }
"&&"                    { recordTok("TOK_AND", yytext); return TOK_AND; }
"||"                    { recordTok("TOK_OR", yytext); return TOK_OR; }
"++"                    { recordTok("TOK_INC", yytext); return TOK_INC; }
"--"                    { recordTok("TOK_DEC", yytext); return TOK_DEC; }
"+="                    { recordTok("TOK_ADD_ASSIGN", yytext); return TOK_ADD_ASSIGN; }
"-="                    { recordTok("TOK_SUB_ASSIGN", yytext); return TOK_SUB_ASSIGN; }
"*="                    { recordTok("TOK_MUL_ASSIGN", yytext); return TOK_MUL_ASSIGN; }
"/="                    { recordTok("TOK_DIV_ASSIGN", yytext); return TOK_DIV_ASSIGN; }
"<<"                    { recordTok("TOK_SHL", yytext); return TOK_SHL; }
">>"                    { recordTok("TOK_SHR", yytext); return TOK_SHR; }

    /* Single-character operators and punctuation */
"+"                     { recordTok("OP_PLUS", yytext); return '+'; }
"-"                     { recordTok("OP_MINUS", yytext); return '-'; }
"*"                     { recordTok("OP_MUL", yytext); return '*'; }
"/"                     { recordTok("OP_DIV", yytext); return '/'; }
"%"                     { recordTok("OP_MOD", yytext); return '%'; }
"="                     { recordTok("OP_ASSIGN", yytext); return '='; }
"<"                     { recordTok("OP_LT", yytext); return '<'; }
">"                     { recordTok("OP_GT", yytext); return '>'; }
"!"                     { recordTok("OP_NOT", yytext); return '!'; }
"."                     { recordTok("PUNCT_DOT", yytext); return '.'; }
","                     { recordTok("PUNCT_COMMA", yytext); return ','; }
";"                     { recordTok("PUNCT_SEMI", yytext); return ';'; }
":"                     { recordTok("PUNCT_COLON", yytext); return ':'; }
"("                     { recordTok("PUNCT_LPAREN", yytext); return '('; }
")"                     { recordTok("PUNCT_RPAREN", yytext); return ')'; }
"{"                     { recordTok("PUNCT_LBRACE", yytext); return '{'; }
"}"                     { recordTok("PUNCT_RBRACE", yytext); return '}'; }
"["                     { recordTok("PUNCT_LBRACK", yytext); return '['; }
"]"                     { recordTok("PUNCT_RBRACK", yytext); return ']'; }

    /* Non-fatal recovery: report unrecognized character and continue scanning */
.                       {
                            if (prismcc::g_diag) {
                                prismcc::g_diag->reportError(
                                    prismcc::DiagPhase::Lexer,
                                    prismcc::g_tok_line, prismcc::g_tok_col,
                                    std::string("Unexpected character '") + yytext + "'");
                            }
                        }

%%
