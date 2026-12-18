/**
 * @file tac.hpp
 * @brief Three-Address Code (TAC) data structures for Phase 4 of PrismCC++.
 *
 * Defines the quadruple-based IR representation emitted by IRGenerator and
 * consumed by downstream optimization and x86-64 code generation passes, along
 * with human-readable text and JSON serializers.
 */
#pragma once

#include "common/json_writer.hpp"

#include <sstream>
#include <string>
#include <vector>

namespace prismcc {

/// Opcodes for PrismCC++ Three-Address Code instructions, grouped by category.
enum class TACOp {
    // Data movement
    ASSIGN,
    // Binary arithmetic & shift (integer by default; f64 when TACInstr::is_float is set)
    ADD,
    SUB,
    MUL,
    DIV,
    MOD,
    SHL,
    // Unary operations
    NEG,
    NOT,
    // Explicit numeric conversions (int64 <-> IEEE-754 double)
    I2F,
    F2I,
    // Relational & equality comparisons (yield 0 or 1 in dst)
    EQ,
    NEQ,
    LT,
    LE,
    GT,
    GE,
    // Control flow
    LABEL,
    GOTO,
    IF_FALSE,
    IF_TRUE,
    // Addressing & indirect memory access (used for arrays, members, and cin targets)
    ADDR_OF,
    LOAD_MEM,
    STORE_MEM,
    // Function call protocol
    PARAM,
    CALL,
    RETURN,
    // Built-in console I/O primitives
    PRINT_INT,
    PRINT_FLOAT,
    PRINT_CHAR,
    PRINT_STR,
    PRINT_NL,
    READ_INT,
    READ_FLOAT,
    READ_CHAR,
    // Placeholder instruction
    NOP
};

/// Returns the canonical uppercase mnemonic for a TAC opcode (used in JSON/debug output).
inline std::string tacOpName(TACOp op) {
    switch (op) {
        case TACOp::ASSIGN:      return "ASSIGN";
        case TACOp::ADD:         return "ADD";
        case TACOp::SUB:         return "SUB";
        case TACOp::MUL:         return "MUL";
        case TACOp::DIV:         return "DIV";
        case TACOp::MOD:         return "MOD";
        case TACOp::SHL:         return "SHL";
        case TACOp::NEG:         return "NEG";
        case TACOp::NOT:         return "NOT";
        case TACOp::I2F:         return "I2F";
        case TACOp::F2I:         return "F2I";
        case TACOp::EQ:          return "EQ";
        case TACOp::NEQ:         return "NEQ";
        case TACOp::LT:          return "LT";
        case TACOp::LE:          return "LE";
        case TACOp::GT:          return "GT";
        case TACOp::GE:          return "GE";
        case TACOp::LABEL:       return "LABEL";
        case TACOp::GOTO:        return "GOTO";
        case TACOp::IF_FALSE:    return "IF_FALSE";
        case TACOp::IF_TRUE:     return "IF_TRUE";
        case TACOp::ADDR_OF:     return "ADDR_OF";
        case TACOp::LOAD_MEM:    return "LOAD_MEM";
        case TACOp::STORE_MEM:   return "STORE_MEM";
        case TACOp::PARAM:       return "PARAM";
        case TACOp::CALL:        return "CALL";
        case TACOp::RETURN:      return "RETURN";
        case TACOp::PRINT_INT:   return "PRINT_INT";
        case TACOp::PRINT_FLOAT: return "PRINT_FLOAT";
        case TACOp::PRINT_CHAR:  return "PRINT_CHAR";
        case TACOp::PRINT_STR:   return "PRINT_STR";
        case TACOp::PRINT_NL:    return "PRINT_NL";
        case TACOp::READ_INT:    return "READ_INT";
        case TACOp::READ_FLOAT:  return "READ_FLOAT";
        case TACOp::READ_CHAR:   return "READ_CHAR";
        case TACOp::NOP:         return "NOP";
    }
    return "NOP";
}

/// Returns the infix operator symbol for binary TAC opcodes, or "?" if non-binary.
inline std::string tacBinSym(TACOp op) {
    switch (op) {
        case TACOp::ADD: return "+";
        case TACOp::SUB: return "-";
        case TACOp::MUL: return "*";
        case TACOp::DIV: return "/";
        case TACOp::MOD: return "%";
        case TACOp::SHL: return "<<";
        case TACOp::EQ:  return "==";
        case TACOp::NEQ: return "!=";
        case TACOp::LT:  return "<";
        case TACOp::LE:  return "<=";
        case TACOp::GT:  return ">";
        case TACOp::GE:  return ">=";
        default:         return "?";
    }
}

/**
 * @brief A single TAC instruction encoded in quadruple form: (op, dst, src1, src2).
 *
 * Operand strings hold variable/temporary names, numeric literals, label names,
 * or interned string IDs ("@strN"). Field roles vary slightly by opcode:
 * - LABEL / GOTO / IF_*: dst holds the target label; IF_* tests src1.
 * - STORE_MEM: dst holds the destination address; src1 holds the value to write.
 * - CALL: dst holds the return temp (empty for void); src1 is the callee name;
 *         arg_count records the number of preceding PARAM instructions.
 */
struct TACInstr {
    TACOp op = TACOp::NOP;
    std::string dst;
    std::string src1;
    std::string src2;
    bool is_float = false;  ///< Selects f64 (SSE/XMM) semantics for operands/result.
    int arg_count = 0;      ///< Number of arguments passed (used only by CALL).
    std::string comment;    ///< Optional annotation appended during text formatting.

    /// Formats this quadruple as a readable TAC line (without trailing comment or newline).
    std::string toString() const {
        std::ostringstream oss;
        switch (op) {
            case TACOp::ASSIGN:      oss << dst << " = " << src1; break;
            case TACOp::ADD:
            case TACOp::SUB:
            case TACOp::MUL:
            case TACOp::DIV:
            case TACOp::MOD:
            case TACOp::SHL:
            case TACOp::EQ:
            case TACOp::NEQ:
            case TACOp::LT:
            case TACOp::LE:
            case TACOp::GT:
            case TACOp::GE:
                oss << dst << " = " << src1 << " " << tacBinSym(op) << " " << src2;
                if (is_float) oss << "  [f64]";
                break;
            case TACOp::NEG:         oss << dst << " = -" << src1 << (is_float ? "  [f64]" : ""); break;
            case TACOp::NOT:         oss << dst << " = !" << src1; break;
            case TACOp::I2F:         oss << dst << " = I2F " << src1; break;
            case TACOp::F2I:         oss << dst << " = F2I " << src1; break;
            case TACOp::LABEL:       oss << dst << ":"; break;
            case TACOp::GOTO:        oss << "GOTO " << dst; break;
            case TACOp::IF_FALSE:    oss << "IF_FALSE " << src1 << " GOTO " << dst; break;
            case TACOp::IF_TRUE:     oss << "IF_TRUE " << src1 << " GOTO " << dst; break;
            case TACOp::ADDR_OF:     oss << dst << " = ADDR_OF " << src1; break;
            case TACOp::LOAD_MEM:    oss << dst << " = LOAD_MEM " << src1 << (is_float ? "  [f64]" : ""); break;
            case TACOp::STORE_MEM:   oss << "STORE_MEM " << dst << ", " << src1 << (is_float ? "  [f64]" : ""); break;
            case TACOp::PARAM:       oss << "PARAM " << src1 << (is_float ? "  [f64]" : ""); break;
            case TACOp::CALL:
                if (!dst.empty()) oss << dst << " = ";
                oss << "CALL " << src1 << ", " << arg_count;
                break;
            case TACOp::RETURN:
                if (!src1.empty()) oss << "RETURN " << src1;
                else oss << "RETURN";
                break;
            case TACOp::PRINT_INT:   oss << "PRINT_INT " << src1; break;
            case TACOp::PRINT_FLOAT: oss << "PRINT_FLOAT " << src1; break;
            case TACOp::PRINT_CHAR:  oss << "PRINT_CHAR " << src1; break;
            case TACOp::PRINT_STR:   oss << "PRINT_STR " << src1; break;
            case TACOp::PRINT_NL:    oss << "PRINT_NL"; break;
            case TACOp::READ_INT:    oss << "READ_INT " << src1; break;
            case TACOp::READ_FLOAT:  oss << "READ_FLOAT " << src1; break;
            case TACOp::READ_CHAR:   oss << "READ_CHAR " << src1; break;
            case TACOp::NOP:         oss << "NOP"; break;
        }
        return oss.str();
    }
};

/// Metadata for a function parameter, local variable, or compiler-generated temporary.
struct TACVarInfo {
    std::string name;
    bool is_float = false;
    int byte_size = 8;
    bool is_aggregate_param = false;  ///< True for struct/class params passed by hidden pointer.
};

/// Metadata for a statically allocated global variable (zero-initialized unless set in __global_init).
struct TACGlobalInfo {
    std::string name;
    bool is_float = false;
    int byte_size = 8;
};

/// Lowered representation of a single function, class method, constructor, or __global_init.
struct TACFunction {
    std::string name;
    bool return_is_float = false;
    std::vector<TACVarInfo> params;
    std::vector<TACVarInfo> locals;
    std::vector<TACInstr> instrs;

    /// Returns true if @p v is already registered as a parameter or local/temp in this function.
    bool hasVar(const std::string& v) const {
        for (const auto& p : params) if (p.name == v) return true;
        for (const auto& l : locals) if (l.name == v) return true;
        return false;
    }

    /// Registers a local variable or temporary once so stack frame layout has no duplicate slots.
    void ensureLocal(const std::string& v, bool is_float = false, int byte_size = 8) {
        if (v.empty() || hasVar(v)) return;
        TACVarInfo info;
        info.name = v;
        info.is_float = is_float;
        info.byte_size = byte_size;
        locals.push_back(info);
    }
};

/// Top-level container for a complete TAC translation unit.
struct TACProgram {
    std::vector<std::string> string_literals;  ///< Deduplicated pool referenced as "@str0", "@str1", ...
    std::vector<TACGlobalInfo> globals;
    std::vector<TACFunction> functions;

    /// Returns the sum of instructions across all functions (used for pipeline stats).
    size_t totalInstructions() const {
        size_t total = 0;
        for (const auto& f : functions) total += f.instrs.size();
        return total;
    }

    /// Serializes the entire TAC program into an indented, human-readable listing.
    std::string toText(const std::string& title = "THREE-ADDRESS CODE (TAC)") const {
        std::ostringstream oss;
        oss << "=== " << title << " ===\n";
        if (!string_literals.empty()) {
            oss << "--- String Literals ---\n";
            for (size_t i = 0; i < string_literals.size(); ++i) {
                oss << "  @str" << i << " = \"" << jsonEscape(string_literals[i]) << "\"\n";
            }
        }
        if (!globals.empty()) {
            oss << "--- Globals ---\n";
            for (const auto& g : globals) {
                oss << "  " << g.name << " (" << g.byte_size << " B"
                    << (g.is_float ? ", f64" : "") << ")\n";
            }
        }
        for (const auto& f : functions) {
            oss << "\nfunc " << f.name << "(";
            for (size_t i = 0; i < f.params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << f.params[i].name;
                if (f.params[i].is_float) oss << ":f64";
            }
            oss << "):\n";
            for (const auto& ins : f.instrs) {
                if (ins.op == TACOp::LABEL) {
                    oss << "  " << ins.toString() << "\n";
                } else {
                    oss << "      " << ins.toString();
                    if (!ins.comment.empty()) {
                        oss << "    ; " << ins.comment;
                    }
                    oss << "\n";
                }
            }
        }
        return oss.str();
    }

    /// Serializes the TAC program to JSON for the compiler's structured output / UI visualizer.
    std::string toJson() const {
        JsonWriter jw;
        jw.beginObject();
        jw.key("string_literals");
        jw.beginArray();
        for (size_t i = 0; i < string_literals.size(); ++i) {
            jw.beginObject();
            jw.kv("id", "@str" + std::to_string(i));
            jw.kv("value", string_literals[i]);
            jw.endObject();
        }
        jw.endArray();

        jw.key("globals");
        jw.beginArray();
        for (const auto& g : globals) {
            jw.beginObject();
            jw.kv("name", g.name);
            jw.kv("is_float", g.is_float);
            jw.kv("byte_size", g.byte_size);
            jw.endObject();
        }
        jw.endArray();

        jw.key("functions");
        jw.beginArray();
        for (const auto& f : functions) {
            jw.beginObject();
            jw.kv("name", f.name);
            jw.kv("return_is_float", f.return_is_float);
            jw.key("params");
            jw.beginArray();
            for (const auto& p : f.params) jw.value(p.name);
            jw.endArray();
            jw.key("instructions");
            jw.beginArray();
            for (size_t i = 0; i < f.instrs.size(); ++i) {
                const auto& ins = f.instrs[i];
                jw.beginObject();
                jw.kv("index", i);
                jw.kv("op", tacOpName(ins.op));
                jw.kv("dst", ins.dst);
                jw.kv("src1", ins.src1);
                jw.kv("src2", ins.src2);
                jw.kv("is_float", ins.is_float);
                jw.kv("text", ins.toString());
                jw.endObject();
            }
            jw.endArray();
            jw.endObject();
        }
        jw.endArray();
        jw.endObject();
        return jw.str();
    }
};

}  // namespace prismcc
