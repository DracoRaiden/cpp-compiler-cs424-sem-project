#pragma once

// Shared diagnostic types and DiagnosticEngine for PrismCC++.
// Collects errors and warnings from every compiler phase with 1-based source
// locations and formatted caret snippets, supporting both text and JSON output.

#include <ostream>
#include <string>
#include <vector>

namespace prismcc {

// Severity level distinguishing fatal compilation errors from warnings.
enum class DiagSeverity {
    Error,
    Warning
};

// Compiler phase that emitted a diagnostic, used to tag text and JSON output.
enum class DiagPhase {
    Lexer,
    Parser,
    Semantic,
    IR,
    Optimizer,
    Codegen,
    Driver
};

// Single reported diagnostic with 1-based line/col and a pre-rendered caret snippet.
struct Diagnostic {
    DiagSeverity severity;
    DiagPhase phase;
    int line;
    int col;
    std::string message;
    std::string snippet;
};

// Converts diagnostic severity/phase enums to display strings for output.
std::string severityToString(DiagSeverity sev);
std::string phaseToString(DiagPhase phase);

// Central collector for compiler diagnostics across a single compilation unit.
// Caches the source split into lines so phases can report issues with aligned
// caret snippets, query error/warning counts, and serialize to text or JSON.
class DiagnosticEngine {
public:
    // Stores filename and splits source into lines for caret snippet rendering.
    void setSource(const std::string& filename, const std::string& source);
    // Records a diagnostic at 1-based (line, col) and eagerly captures its snippet.
    void report(DiagSeverity sev, DiagPhase phase, int line, int col, const std::string& msg);
    void reportError(DiagPhase phase, int line, int col, const std::string& msg);
    void reportWarning(DiagPhase phase, int line, int col, const std::string& msg);

    bool hasErrors() const;
    size_t errorCount() const;
    size_t warningCount() const;
    const std::vector<Diagnostic>& diagnostics() const { return diags_; }
    const std::string& filename() const { return filename_; }

    // Returns the 1-based source line, or an empty string if out of range.
    std::string getLineText(int line) const;
    // Formats a source line with a line-number gutter and a '^' aligned to 1-based col.
    std::string formatCaretSnippet(int line, int col) const;

    // Writes formatted diagnostics to os, serializes them as a JSON array, or resets state.
    void printText(std::ostream& os) const;
    std::string toJson() const;
    void clear();

private:
    std::string filename_ = "<input>";
    std::vector<std::string> lines_;  // 0-indexed lines (line N is at index N - 1)
    std::vector<Diagnostic> diags_;
};

}  // namespace prismcc
