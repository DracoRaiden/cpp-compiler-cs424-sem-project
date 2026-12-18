#pragma once

// =============================================================================
// Phase 3: Semantic Analyzer — Symbol Table & Memory Layout Data Structures
//
// Defines the type-registry structures (FieldInfo, MethodInfo, ClassLayout,
// TypeRegistry) that compute struct/class layouts under PrismCC++'s uniform
// 8-byte (qword) slot model, and the cactus-stack SymbolTable used to track
// lexical scopes and unique IR names across analysis and post-pass inspection.
// =============================================================================

#include "parser/ast.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace prismcc {

/// Metadata and computed byte layout for a single struct/class data field.
struct FieldInfo {
    std::string name;
    SemType type;
    AccessSpec access = AccessSpec::Public;  // Resolved by parser (struct: public, class: private by default).
    int offset = 0;                          // Byte offset from the start of the enclosing object.
    int byte_size = 8;                       // Total size in bytes (uniform 8-byte qword minimum).
};

/// Resolved signature metadata for a single function, method, or constructor parameter.
struct MethodParamInfo {
    std::string name;
    SemType type;
    int byte_size = 8;  // 8 bytes for scalars, pointers, and decayed array parameters.
};

/// Resolved signature and access metadata for a class/struct method or constructor.
struct MethodInfo {
    std::string name;
    std::string mangled_name;                // E.g. "Foo__bar" or "Foo__Foo" / "Foo__Foo_<arity>".
    SemType return_type;
    std::vector<MethodParamInfo> params;
    AccessSpec access = AccessSpec::Public;  // Resolved by parser (struct: public, class: private by default).
    bool is_constructor = false;
    int line = 1;
    int col = 1;
};

/// Complete layout and member table for a user-defined struct or class.
struct ClassLayout {
    std::string name;
    bool is_struct = false;  // Preserves declaration kind (struct vs class) for layout dumps.
    int byte_size = 8;       // Sum of field sizes; empty types occupy a minimum of 8 bytes.
    int line = 1;
    int col = 1;
    std::vector<FieldInfo> fields;
    std::vector<MethodInfo> constructors;
    std::vector<MethodInfo> methods;

    /// Returns the field with the given name, or nullptr if not found.
    const FieldInfo* findField(const std::string& fname) const;
    /// Returns the non-constructor method with the given name, or nullptr if not found.
    const MethodInfo* findMethod(const std::string& mname) const;
    /// Returns the constructor matching the given parameter count, or nullptr if none matches.
    const MethodInfo* findConstructor(size_t arg_count) const;
};

/// Resolved signature of a top-level (non-member) function.
struct FuncSignature {
    std::string name;
    SemType return_type;
    std::vector<MethodParamInfo> params;
    int line = 1;
    int col = 1;
};

/// Registry of all user-defined structs/classes and central type-sizing helper.
/// Maintains declaration order separately from the hash map for deterministic output.
class TypeRegistry {
public:
    /// Inserts a new type layout; returns false if a type with the same name is already registered.
    bool registerType(const ClassLayout& layout);
    bool hasType(const std::string& name) const;
    ClassLayout* getTypeMutable(const std::string& name);
    const ClassLayout* getType(const std::string& name) const;
    /// Type names in registration (source declaration) order.
    const std::vector<std::string>& orderedNames() const { return ordered_names_; }

    /// Size in bytes of a single non-array element (8-byte qword for primitives/pointers,
    /// or the registered layout size for a user-defined struct/class).
    int scalarByteSize(const SemType& t) const;
    /// Total storage size in bytes, accounting for 1D/2D array extents.
    /// Array parameters decay to pointers and always return 8 bytes.
    int totalByteSize(const SemType& t) const;

    /// Formats the memory layout table for human-readable CLI/UI display.
    std::string memoryLayoutToText() const;
    /// Serializes the memory layout table as a JSON array.
    std::string memoryLayoutToJson() const;

private:
    std::unordered_map<std::string, ClassLayout> types_;
    std::vector<std::string> ordered_names_;  // Preserves source order for dumps and iteration.
};

/// Discriminates entries stored inside a lexical Scope.
enum class SymbolKind {
    Variable,
    Parameter,
    Constant,
    Function
};

/// Semantic entry for a declared variable, parameter, constant, or top-level function.
struct Symbol {
    std::string name;
    std::string unique_ir_name;  // Disambiguates shadowed names in IR: func name, "g_<name>", or "<name>_s<scope_id>".
    SemType type;
    SymbolKind kind = SymbolKind::Variable;
    bool is_const = false;
    int scope_id = 0;
    int line = 1;
    int col = 1;
    bool is_global = false;
    int byte_size = 8;
};

/// A single node in the SymbolTable's parent-pointer scope tree (scope 0 is global).
struct Scope {
    int id = 0;
    std::string name;
    int parent_id = -1;  // -1 for the root global scope.
    std::vector<Symbol> symbols;
};

/// Cactus-stack (parent-pointer tree) lexical symbol table.
/// Exited scopes are kept in `scopes_` rather than popped so the complete scope
/// hierarchy can be dumped and inspected after semantic analysis finishes.
class SymbolTable {
public:
    SymbolTable();
    /// Resets the table to a single empty global scope (id 0).
    void clear();

    /// Creates a new child scope under `current_scope_id_`, activates it, and returns its id.
    int enterScope(const std::string& name);
    /// Moves `current_scope_id_` to its parent without deleting the exited scope.
    void exitScope();
    int currentScopeId() const { return current_scope_id_; }

    /// Declares `sym` in the current scope, rejecting duplicate names in that scope.
    /// Populates `unique_ir_name` if left empty ("g_<name>" for globals, "<name>_s<id>" for locals).
    bool declare(const Symbol& sym);
    /// Searches from the current scope up through the global scope (inclusive).
    /// If non-null, `found_scope_id` receives the owning scope's id.
    const Symbol* lookup(const std::string& name, int* found_scope_id = nullptr) const;
    /// Searches only the innermost (current) scope; used for duplicate-declaration checks.
    const Symbol* lookupLocal(const std::string& name) const;
    /// Searches enclosing non-global scopes (`id > 0`) only, stopping before scope 0.
    /// Enables C++ lookup order inside methods: local/param -> `this` field -> global.
    const Symbol* lookupLocalScopesOnly(const std::string& name) const;

    const std::vector<Scope>& scopes() const { return scopes_; }
    /// Formats all recorded scopes and symbols for human-readable output.
    std::string toText() const;
    /// Serializes all recorded scopes and symbols as a JSON array.
    std::string toJson() const;

private:
    std::vector<Scope> scopes_;  // Append-only arena indexed by Scope::id.
    int current_scope_id_ = 0;
};

}  // namespace prismcc
