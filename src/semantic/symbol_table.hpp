#pragma once

#include "parser/ast.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace prismcc {

struct FieldInfo {
    std::string name;
    SemType type;
    AccessSpec access = AccessSpec::Public;
    int offset = 0;
    int byte_size = 8;
};

struct MethodParamInfo {
    std::string name;
    SemType type;
    int byte_size = 8;
};

struct MethodInfo {
    std::string name;
    std::string mangled_name;
    SemType return_type;
    std::vector<MethodParamInfo> params;
    AccessSpec access = AccessSpec::Public;
    bool is_constructor = false;
    int line = 1;
    int col = 1;
};

struct ClassLayout {
    std::string name;
    bool is_struct = false;
    int byte_size = 8;
    int line = 1;
    int col = 1;
    std::vector<FieldInfo> fields;
    std::vector<MethodInfo> constructors;
    std::vector<MethodInfo> methods;

    const FieldInfo* findField(const std::string& fname) const;
    const MethodInfo* findMethod(const std::string& mname) const;
    const MethodInfo* findConstructor(size_t arg_count) const;
};

struct FuncSignature {
    std::string name;
    SemType return_type;
    std::vector<MethodParamInfo> params;
    int line = 1;
    int col = 1;
};

class TypeRegistry {
public:
    bool registerType(const ClassLayout& layout);
    bool hasType(const std::string& name) const;
    ClassLayout* getTypeMutable(const std::string& name);
    const ClassLayout* getType(const std::string& name) const;
    const std::vector<std::string>& orderedNames() const { return ordered_names_; }

    int scalarByteSize(const SemType& t) const;
    int totalByteSize(const SemType& t) const;

    std::string memoryLayoutToText() const;
    std::string memoryLayoutToJson() const;

private:
    std::unordered_map<std::string, ClassLayout> types_;
    std::vector<std::string> ordered_names_;
};

enum class SymbolKind {
    Variable,
    Parameter,
    Constant,
    Function
};

struct Symbol {
    std::string name;
    std::string unique_ir_name;
    SemType type;
    SymbolKind kind = SymbolKind::Variable;
    bool is_const = false;
    int scope_id = 0;
    int line = 1;
    int col = 1;
    bool is_global = false;
    int byte_size = 8;
};

struct Scope {
    int id = 0;
    std::string name;
    int parent_id = -1;
    std::vector<Symbol> symbols;
};

class SymbolTable {
public:
    SymbolTable();
    void clear();

    int enterScope(const std::string& name);
    void exitScope();
    int currentScopeId() const { return current_scope_id_; }

    bool declare(const Symbol& sym);
    const Symbol* lookup(const std::string& name, int* found_scope_id = nullptr) const;
    const Symbol* lookupLocal(const std::string& name) const;
    const Symbol* lookupLocalScopesOnly(const std::string& name) const;

    const std::vector<Scope>& scopes() const { return scopes_; }
    std::string toText() const;
    std::string toJson() const;

private:
    std::vector<Scope> scopes_;
    int current_scope_id_ = 0;
};

}  // namespace prismcc
