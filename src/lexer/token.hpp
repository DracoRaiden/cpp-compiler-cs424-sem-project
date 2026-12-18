#pragma once

// Phase 1 (Lexical Analysis) token representation and shared Flex/Bison state.
// Defines the Token struct recorded during scanning, global state bridging the
// generated Flex lexer and Bison parser, and token text/JSON formatters.

#include "common/diagnostics.hpp"

#include <ostream>
#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

// Recorded lexical token with its kind name, raw lexeme, optional decoded
// literal value (e.g., unescaped string or boolean "0"/"1"), and 1-based start.
struct Token {
    std::string type;
    std::string lexeme;
    std::string literal_val;
    int line = 1;
    int col = 1;
};

// Shared lexer/parser state reset before each compilation unit.
extern std::vector<Token> g_tokens;                      // Full token log for dumps/JSON
extern std::unordered_set<std::string> g_registered_types;  // Parser-populated struct/class names (lexer hack)
extern DiagnosticEngine* g_diag;                         // Non-owning active diagnostic sink
extern int g_line;                                       // Current 1-based scanner line
extern int g_col;                                        // Current 1-based scanner column
extern int g_tok_line;                                   // 1-based start line of current token
extern int g_tok_col;                                    // 1-based start column of current token

// Clears tokens and registered types, binds diag, and resets cursor to (1, 1).
void resetLexerState(DiagnosticEngine* diag);
// Writes tokens as an aligned human-readable table to os.
void printTokensText(std::ostream& os, const std::vector<Token>& tokens);
// Serializes tokens as a JSON array of objects.
std::string tokensToJson(const std::vector<Token>& tokens);

}  // namespace prismcc
