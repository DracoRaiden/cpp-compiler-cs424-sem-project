#pragma once

#include <ostream>
#include <string>
#include <vector>

namespace prismcc {

enum class DiagSeverity {
    Error,
    Warning
};

enum class DiagPhase {
    Lexer,
    Parser,
    Semantic,
    IR,
    Optimizer,
    Codegen,
    Driver
};

struct Diagnostic {
    DiagSeverity severity;
    DiagPhase phase;
    int line;
    int col;
    std::string message;
    std::string snippet;
};

std::string severityToString(DiagSeverity sev);
std::string phaseToString(DiagPhase phase);

class DiagnosticEngine {
public:
    void setSource(const std::string& filename, const std::string& source);
    void report(DiagSeverity sev, DiagPhase phase, int line, int col, const std::string& msg);
    void reportError(DiagPhase phase, int line, int col, const std::string& msg);
    void reportWarning(DiagPhase phase, int line, int col, const std::string& msg);

    bool hasErrors() const;
    size_t errorCount() const;
    size_t warningCount() const;
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }
    const std::string& filename() const { return filename_; }

    std::string getLineText(int line) const;
    std::string formatCaretSnippet(int line, int col) const;

    void printText(std::ostream& os) const;
    std::string toJson() const;
    void clear();

private:
    std::string filename_ = "<input>";
    std::vector<std::string> lines_;
    std::vector<Diagnostic> diags_;
};

}  // namespace prismcc
