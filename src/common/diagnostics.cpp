// Implementation of DiagnosticEngine and diagnostic enum formatters.

#include "common/diagnostics.hpp"
#include "common/json_writer.hpp"

#include <sstream>

namespace prismcc {

std::string severityToString(DiagSeverity sev) {
    return sev == DiagSeverity::Error ? "Error" : "Warning";
}

std::string phaseToString(DiagPhase phase) {
    switch (phase) {
        case DiagPhase::Lexer:     return "Lexer";
        case DiagPhase::Parser:    return "Parser";
        case DiagPhase::Semantic:  return "Semantic";
        case DiagPhase::IR:        return "IR";
        case DiagPhase::Optimizer: return "Optimizer";
        case DiagPhase::Codegen:   return "Codegen";
        case DiagPhase::Driver:    return "Driver";
    }
    return "Unknown";
}

// Splits source into 0-indexed lines, normalizing CRLF endings and keeping a
// trailing empty line when source ends with '\n' for EOF-located diagnostics.
void DiagnosticEngine::setSource(const std::string& filename, const std::string& source) {
    filename_ = filename.empty() ? "<input>" : filename;
    lines_.clear();
    std::istringstream iss(source);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines_.push_back(line);
    }
    if (!source.empty() && source.back() == '\n') {
        lines_.push_back("");
    }
}

std::string DiagnosticEngine::getLineText(int line) const {
    if (line >= 1 && static_cast<size_t>(line) <= lines_.size()) {
        return lines_[static_cast<size_t>(line - 1)];
    }
    return "";
}

std::string DiagnosticEngine::formatCaretSnippet(int line, int col) const {
    std::string text = getLineText(line);
    if (text.empty()) {
        return "";
    }
    std::ostringstream oss;
    oss << "    " << line << " | " << text << "\n";
    std::string line_str = std::to_string(line);
    oss << "    " << std::string(line_str.size(), ' ') << " | ";
    int caret_pos = col > 1 ? col - 1 : 0;
    // Preserve leading tabs so the caret aligns with the rendered source line.
    for (int i = 0; i < caret_pos && i < static_cast<int>(text.size()); ++i) {
        oss << (text[static_cast<size_t>(i)] == '\t' ? '\t' : ' ');
    }
    oss << "^";
    return oss.str();
}

void DiagnosticEngine::report(DiagSeverity sev, DiagPhase phase, int line, int col, const std::string& msg) {
    Diagnostic d;
    d.severity = sev;
    d.phase = phase;
    d.line = line;
    d.col = col;
    d.message = msg;
    d.snippet = formatCaretSnippet(line, col);
    diags_.push_back(d);
}

void DiagnosticEngine::reportError(DiagPhase phase, int line, int col, const std::string& msg) {
    report(DiagSeverity::Error, phase, line, col, msg);
}

void DiagnosticEngine::reportWarning(DiagPhase phase, int line, int col, const std::string& msg) {
    report(DiagSeverity::Warning, phase, line, col, msg);
}

bool DiagnosticEngine::hasErrors() const {
    for (const auto& d : diags_) {
        if (d.severity == DiagSeverity::Error) return true;
    }
    return false;
}

size_t DiagnosticEngine::errorCount() const {
    size_t c = 0;
    for (const auto& d : diags_) {
        if (d.severity == DiagSeverity::Error) ++c;
    }
    return c;
}

size_t DiagnosticEngine::warningCount() const {
    size_t c = 0;
    for (const auto& d : diags_) {
        if (d.severity == DiagSeverity::Warning) ++c;
    }
    return c;
}

// Formats each diagnostic as "Phase Severity [file:line:col]: message" plus snippet.
void DiagnosticEngine::printText(std::ostream& os) const {
    for (const auto& d : diags_) {
        os << phaseToString(d.phase) << " " << severityToString(d.severity)
           << " [" << filename_ << ":" << d.line << ":" << d.col << "]: "
           << d.message << "\n";
        if (!d.snippet.empty()) {
            os << d.snippet << "\n";
        }
    }
}

// Serializes all collected diagnostics as a JSON array via JsonWriter.
std::string DiagnosticEngine::toJson() const {
    JsonWriter jw;
    jw.beginArray();
    for (const auto& d : diags_) {
        jw.beginObject();
        jw.kv("severity", severityToString(d.severity));
        jw.kv("phase", phaseToString(d.phase));
        jw.kv("line", d.line);
        jw.kv("col", d.col);
        jw.kv("message", d.message);
        jw.kv("snippet", d.snippet);
        jw.endObject();
    }
    jw.endArray();
    return jw.str();
}

void DiagnosticEngine::clear() {
    lines_.clear();
    diags_.clear();
}

}  // namespace prismcc
