#pragma once

#include "common/diagnostics.hpp"

#include <ostream>
#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

struct Token {
    std::string type;
    std::string lexeme;
    std::string literal_val;
    int line = 1;
    int col = 1;
};

// Shared lexer/parser state reset before each compilation unit
extern std::vector<Token> g_tokens;
extern std::unordered_set<std::string> g_registered_types;
extern DiagnosticEngine* g_diag;
extern int g_line;
extern int g_col;
extern int g_tok_line;
extern int g_tok_col;

void resetLexerState(DiagnosticEngine* diag);
void printTokensText(std::ostream& os, const std::vector<Token>& tokens);
std::string tokensToJson(const std::vector<Token>& tokens);

}  // namespace prismcc
