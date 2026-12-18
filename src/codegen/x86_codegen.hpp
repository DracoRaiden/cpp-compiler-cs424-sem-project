// ============================================================================
// x86_codegen.hpp — Phase 6: Native x86-64 Code Generation (Interface)
//
// Declares X86CodeGenerator, which lowers PrismCC++'s three-address code (TAC)
// into GNU assembler (GAS) Intel-syntax x86-64 assembly targeting the Linux
// System V AMD64 ABI (linkable via `gcc -no-pie`).
// ============================================================================

#pragma once

#include "ir/tac.hpp"

#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace prismcc {

/// Translates a TACProgram into a complete, self-contained x86-64 assembly unit
/// using a straightforward stack-allocated frame model (no register allocator)
/// with 64-bit integer slots and IEEE-754 double-precision SSE2 floats.
class X86CodeGenerator {
public:
    /// Emits Intel-syntax x86-64 assembly (.rodata, .bss, .text) for `prog`.
    std::string generate(const TACProgram& prog);

private:
    /// Stack-frame metadata for a single local variable, parameter, or temp.
    /// Every scalar occupies an 8-byte-aligned slot; aggregate parameters passed
    /// by pointer reserve an extra 8-byte slot for the incoming address before
    /// copying the aggregate value into local storage in the prologue.
    struct SlotInfo {
        int rbp_offset = 0;      // [rbp - rbp_offset]
        int ptr_param_offset = 0; // For aggregate params: incoming ptr slot
        int byte_size = 8;
        bool is_float = false;
        bool is_aggregate_param = false;
    };

    // Program-wide state shared across all functions in a translation unit.
    std::unordered_set<std::string> globals_;
    std::vector<std::string> float_constants_;
    std::unordered_map<std::string, std::string> float_const_labels_;

    // Per-function emission state reset by layoutFunctionFrame().
    std::ostringstream text_out_;
    std::unordered_map<std::string, SlotInfo> cur_slots_;
    int cur_frame_size_ = 0;
    std::string cur_func_end_label_;

    // Symbol naming, constant-pool deduplication, and GAS escaping helpers.
    std::string internFloat(const std::string& lit);
    std::string asmFuncName(const std::string& fn_name) const;
    std::string asmLabelName(const std::string& tac_label) const;
    std::string escapeGasString(const std::string& s) const;

    // Operand classification helpers.
    bool isIntLit(const std::string& s, long long* out = nullptr) const;
    bool isFloatLit(const std::string& s, double* out = nullptr) const;
    bool isGlobal(const std::string& s) const;

    // Function frame layout and emission.
    void layoutFunctionFrame(const TACFunction& fn);
    void emitFunction(const TACFunction& fn);
    void emitPrologueParams(const TACFunction& fn);

    // Typed operand load/store helpers (immediates, RIP-relative globals, or [rbp - off]).
    void emitLoadInt(const std::string& op, const std::string& reg);
    void emitStoreInt(const std::string& op, const std::string& reg);
    void emitLoadFloat(const std::string& op, const std::string& xmm);
    void emitStoreFloat(const std::string& op, const std::string& xmm);
    void emitLoadAddr(const std::string& var, const std::string& reg);

    /// Argument queued by a TACOp::PARAM instruction until the matching CALL.
    struct PendingParam {
        std::string val;
        bool is_float = false;
    };
    void emitCallSeq(const TACInstr& call_ins, const std::vector<PendingParam>& params);
};

}  // namespace prismcc
