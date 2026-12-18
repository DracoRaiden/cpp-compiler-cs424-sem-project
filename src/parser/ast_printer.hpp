// =============================================================================
// ast_printer.hpp — AST serialization interface for PrismCC++ (Phase 2).
//
// Exposes human-readable ASCII tree output (for CLI inspection/debugging) and
// structured JSON output (for the web frontend / tooling) over a parsed or
// semantically annotated `Program` AST.
// =============================================================================
#pragma once

#include "parser/ast.hpp"
#include <string>

namespace prismcc {

/// Stateless serializer converting a `Program` AST into ASCII or JSON.
/// When invoked after Phase 3, resolved `SemType` annotations are included
/// automatically; before Phase 3, only syntactic structure is emitted.
class ASTPrinter {
public:
    /// Renders the AST as an indented Unicode box-drawing tree.
    static std::string toAsciiTree(const Program& prog);
    /// Renders the AST as a JSON object tree (`kind`, `label`, `line`, `col`, optional `type`, `children`).
    static std::string toJson(const Program& prog);
};

}  // namespace prismcc
