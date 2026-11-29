#include "lexer/token.hpp"
#include "common/json_writer.hpp"

#include <iomanip>

namespace prismcc {

std::vector<Token> g_tokens;
std::unordered_set<std::string> g_registered_types;
DiagnosticEngine* g_diag = nullptr;
int g_line = 1;
int g_col = 1;
int g_tok_line = 1;
int g_tok_col = 1;

void resetLexerState(DiagnosticEngine* diag) {
    g_tokens.clear();
    g_registered_types.clear();
    g_diag = diag;
    g_line = 1;
    g_col = 1;
    g_tok_line = 1;
    g_tok_col = 1;
}

void printTokensText(std::ostream& os, const std::vector<Token>& tokens) {
    os << "=== LEXICAL TOKENS (" << tokens.size() << " total) ===\n";
    for (const auto& t : tokens) {
        os << "[" << std::setw(3) << t.line << ":" << std::setw(3) << t.col << "] "
           << std::left << std::setw(16) << t.type << " \"" << t.lexeme << "\"";
        if (!t.literal_val.empty() && t.literal_val != t.lexeme) {
            os << "  (val=" << t.literal_val << ")";
        }
        os << "\n";
    }
}

std::string tokensToJson(const std::vector<Token>& tokens) {
    JsonWriter jw;
    jw.beginArray();
    for (const auto& t : tokens) {
        jw.beginObject();
        jw.kv("line", t.line);
        jw.kv("col", t.col);
        jw.kv("type", t.type);
        jw.kv("lexeme", t.lexeme);
        jw.kv("literal", t.literal_val);
        jw.endObject();
    }
    jw.endArray();
    return jw.str();
}

}  // namespace prismcc
