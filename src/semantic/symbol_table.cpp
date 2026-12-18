// =============================================================================
// Phase 3: Semantic Analyzer — Symbol Table & Type Registry Implementation
//
// Implements ClassLayout member lookups, TypeRegistry sizing (uniform 8-byte
// qword slots and array-parameter pointer decay), cactus-stack scope management
// with unique IR naming, and text/JSON serialization for both tables.
// =============================================================================

#include "semantic/symbol_table.hpp"
#include "common/json_writer.hpp"

#include <iomanip>
#include <sstream>

namespace prismcc {

const FieldInfo* ClassLayout::findField(const std::string& fname) const {
    for (const auto& f : fields) {
        if (f.name == fname) return &f;
    }
    return nullptr;
}

const MethodInfo* ClassLayout::findMethod(const std::string& mname) const {
    for (const auto& m : methods) {
        if (m.name == mname) return &m;
    }
    return nullptr;
}

// Constructors are differentiated strictly by arity (no type-based overloading).
const MethodInfo* ClassLayout::findConstructor(size_t arg_count) const {
    for (const auto& c : constructors) {
        if (c.params.size() == arg_count) return &c;
    }
    return nullptr;
}

bool TypeRegistry::registerType(const ClassLayout& layout) {
    if (types_.count(layout.name)) return false;
    types_[layout.name] = layout;
    ordered_names_.push_back(layout.name);
    return true;
}

bool TypeRegistry::hasType(const std::string& name) const {
    return types_.count(name) > 0;
}

ClassLayout* TypeRegistry::getTypeMutable(const std::string& name) {
    auto it = types_.find(name);
    return it == types_.end() ? nullptr : &it->second;
}

const ClassLayout* TypeRegistry::getType(const std::string& name) const {
    auto it = types_.find(name);
    return it == types_.end() ? nullptr : &it->second;
}

int TypeRegistry::scalarByteSize(const SemType& t) const {
    if (t.is_pointer) return 8;
    if (t.kind == BaseTypeKind::UserType) {
        const ClassLayout* cls = getType(t.user_type_name);
        // Fall back to 8 bytes if layout is unresolved (e.g. during error recovery).
        return cls ? cls->byte_size : 8;
    }
    return 8;  // Uniform 8-byte (qword) slots for all primitives
}

int TypeRegistry::totalByteSize(const SemType& t) const {
    if (t.is_array_param) return 8;  // Array parameters decay to pointer
    int elem_sz = scalarByteSize(t);
    if (t.array_dims == 0) return elem_sz;
    // Clamp non-positive dimensions to 1 to keep size computations safe on invalid ASTs.
    if (t.array_dims == 1) return elem_sz * (t.dim1 > 0 ? t.dim1 : 1);
    return elem_sz * (t.dim1 > 0 ? t.dim1 : 1) * (t.dim2 > 0 ? t.dim2 : 1);
}

std::string TypeRegistry::memoryLayoutToText() const {
    std::ostringstream oss;
    oss << "=== STRUCT / CLASS MEMORY LAYOUT TABLE ===\n";
    if (ordered_names_.empty()) {
        oss << "(no user-defined structs or classes)\n";
        return oss.str();
    }
    for (const auto& name : ordered_names_) {
        const ClassLayout& c = types_.at(name);
        oss << (c.is_struct ? "struct " : "class ") << c.name
            << "  [total size: " << c.byte_size << " bytes]\n";
        if (c.fields.empty()) {
            oss << "  (no fields; minimum object size = 8 bytes)\n";
        } else {
            for (const auto& f : c.fields) {
                oss << "  +" << std::setw(4) << std::left << f.offset
                    << " | " << std::setw(10) << (f.access == AccessSpec::Public ? "public" : "private")
                    << " | " << std::setw(16) << f.type.toString()
                    << " | " << std::setw(16) << f.name
                    << " (" << f.byte_size << " B)\n";
            }
        }
        for (const auto& ctor : c.constructors) {
            oss << "  ctor   | " << (ctor.access == AccessSpec::Public ? "public    " : "private   ")
                << " | " << ctor.mangled_name << "(";
            for (size_t i = 0; i < ctor.params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << ctor.params[i].type.toString();
            }
            oss << ")\n";
        }
        for (const auto& m : c.methods) {
            oss << "  method | " << (m.access == AccessSpec::Public ? "public    " : "private   ")
                << " | " << m.return_type.toString() << " " << m.mangled_name << "(";
            for (size_t i = 0; i < m.params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << m.params[i].type.toString();
            }
            oss << ")\n";
        }
        oss << "\n";
    }
    return oss.str();
}

std::string TypeRegistry::memoryLayoutToJson() const {
    JsonWriter jw;
    jw.beginArray();
    for (const auto& name : ordered_names_) {
        const ClassLayout& c = types_.at(name);
        jw.beginObject();
        jw.kv("name", c.name);
        jw.kv("kind", c.is_struct ? "struct" : "class");
        jw.kv("byte_size", c.byte_size);
        jw.key("fields");
        jw.beginArray();
        for (const auto& f : c.fields) {
            jw.beginObject();
            jw.kv("name", f.name);
            jw.kv("type", f.type.toString());
            jw.kv("access", f.access == AccessSpec::Public ? "public" : "private");
            jw.kv("offset", f.offset);
            jw.kv("byte_size", f.byte_size);
            jw.endObject();
        }
        jw.endArray();
        jw.key("methods");
        jw.beginArray();
        for (const auto& ctor : c.constructors) {
            jw.beginObject();
            jw.kv("name", ctor.name);
            jw.kv("mangled_name", ctor.mangled_name);
            jw.kv("return_type", "void");
            jw.kv("access", ctor.access == AccessSpec::Public ? "public" : "private");
            jw.kv("is_constructor", true);
            jw.key("params");
            jw.beginArray();
            for (const auto& p : ctor.params) jw.value(p.type.toString() + " " + p.name);
            jw.endArray();
            jw.endObject();
        }
        for (const auto& m : c.methods) {
            jw.beginObject();
            jw.kv("name", m.name);
            jw.kv("mangled_name", m.mangled_name);
            jw.kv("return_type", m.return_type.toString());
            jw.kv("access", m.access == AccessSpec::Public ? "public" : "private");
            jw.kv("is_constructor", false);
            jw.key("params");
            jw.beginArray();
            for (const auto& p : m.params) jw.value(p.type.toString() + " " + p.name);
            jw.endArray();
            jw.endObject();
        }
        jw.endArray();
        jw.endObject();
    }
    jw.endArray();
    return jw.str();
}

SymbolTable::SymbolTable() {
    clear();
}

void SymbolTable::clear() {
    scopes_.clear();
    Scope global;
    global.id = 0;
    global.name = "global";
    global.parent_id = -1;
    scopes_.push_back(global);
    current_scope_id_ = 0;
}

int SymbolTable::enterScope(const std::string& name) {
    Scope s;
    s.id = static_cast<int>(scopes_.size());
    s.name = name;
    s.parent_id = current_scope_id_;
    scopes_.push_back(s);
    current_scope_id_ = s.id;
    return s.id;
}

// Step back to the parent scope without erasing the exited scope so the full
// scope tree remains intact for post-analysis inspection and dumps.
void SymbolTable::exitScope() {
    if (current_scope_id_ > 0) {
        current_scope_id_ = scopes_[static_cast<size_t>(current_scope_id_)].parent_id;
    }
}

bool SymbolTable::declare(const Symbol& sym) {
    Scope& cur = scopes_[static_cast<size_t>(current_scope_id_)];
    // Reject same-scope redeclarations; shadowing outer scopes is permitted.
    for (const auto& existing : cur.symbols) {
        if (existing.name == sym.name) return false;
    }
    Symbol copy = sym;
    copy.scope_id = current_scope_id_;
    // Assign a collision-free IR identifier unless the caller pre-populated one (e.g. "this").
    if (copy.unique_ir_name.empty()) {
        if (copy.kind == SymbolKind::Function) {
            copy.unique_ir_name = copy.name;
        } else if (copy.is_global) {
            copy.unique_ir_name = "g_" + copy.name;
        } else {
            copy.unique_ir_name = copy.name + "_s" + std::to_string(current_scope_id_);
        }
    }
    cur.symbols.push_back(copy);
    return true;
}

const Symbol* SymbolTable::lookup(const std::string& name, int* found_scope_id) const {
    int id = current_scope_id_;
    while (id >= 0) {
        const Scope& s = scopes_[static_cast<size_t>(id)];
        for (const auto& sym : s.symbols) {
            if (sym.name == name) {
                if (found_scope_id) *found_scope_id = id;
                return &sym;
            }
        }
        id = s.parent_id;
    }
    return nullptr;
}

// Stops before scope 0 (global) so method bodies can check `this` fields
// between local variables/parameters and global declarations.
const Symbol* SymbolTable::lookupLocalScopesOnly(const std::string& name) const {
    int id = current_scope_id_;
    while (id > 0) {
        const Scope& s = scopes_[static_cast<size_t>(id)];
        for (const auto& sym : s.symbols) {
            if (sym.name == name) return &sym;
        }
        id = s.parent_id;
    }
    return nullptr;
}

const Symbol* SymbolTable::lookupLocal(const std::string& name) const {
    const Scope& cur = scopes_[static_cast<size_t>(current_scope_id_)];
    for (const auto& sym : cur.symbols) {
        if (sym.name == name) return &sym;
    }
    return nullptr;
}

static std::string symKindStr(SymbolKind k) {
    switch (k) {
        case SymbolKind::Variable:  return "var";
        case SymbolKind::Parameter: return "param";
        case SymbolKind::Constant:  return "const";
        case SymbolKind::Function:  return "func";
    }
    return "var";
}

std::string SymbolTable::toText() const {
    std::ostringstream oss;
    oss << "=== HIERARCHICAL SYMBOL TABLE (" << scopes_.size() << " scopes) ===\n";
    for (const auto& s : scopes_) {
        oss << "Scope #" << s.id << " (" << s.name << ", parent=" << s.parent_id << "):\n";
        if (s.symbols.empty()) {
            oss << "  <empty>\n";
            continue;
        }
        for (const auto& sym : s.symbols) {
            oss << "  " << std::left << std::setw(18) << sym.name
                << " | kind=" << std::setw(6) << symKindStr(sym.kind)
                << " | type=" << std::setw(16) << sym.type.toString()
                << " | ir=" << std::setw(18) << sym.unique_ir_name
                << " | size=" << sym.byte_size << "B"
                << " | line " << sym.line << "\n";
        }
    }
    return oss.str();
}

std::string SymbolTable::toJson() const {
    JsonWriter jw;
    jw.beginArray();
    for (const auto& s : scopes_) {
        jw.beginObject();
        jw.kv("id", s.id);
        jw.kv("name", s.name);
        jw.kv("parent_id", s.parent_id);
        jw.key("symbols");
        jw.beginArray();
        for (const auto& sym : s.symbols) {
            jw.beginObject();
            jw.kv("name", sym.name);
            jw.kv("ir_name", sym.unique_ir_name);
            jw.kv("kind", symKindStr(sym.kind));
            jw.kv("type", sym.type.toString());
            jw.kv("is_const", sym.is_const);
            jw.kv("is_global", sym.is_global);
            jw.kv("byte_size", sym.byte_size);
            jw.kv("line", sym.line);
            jw.kv("col", sym.col);
            jw.endObject();
        }
        jw.endArray();
        jw.endObject();
    }
    jw.endArray();
    return jw.str();
}

}  // namespace prismcc
