// ============================================================================
// x86_codegen.cpp — Phase 6: Native x86-64 Code Generation (Implementation)
//
// Lowers TAC functions, globals, and string/float literals into GAS-compatible
// Intel-syntax x86-64 assembly adhering to the System V AMD64 ABI.
// ============================================================================

#include "codegen/x86_codegen.hpp"

#include <cctype>
#include <cstdlib>
#include <iomanip>

namespace prismcc {

/// Returns true if `s` is a signed decimal integer literal, optionally parsing it.
bool X86CodeGenerator::isIntLit(const std::string& s, long long* out) const {
    if (s.empty()) return false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (s.size() == 1) return false;
        i = 1;
    }
    for (; i < s.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    if (out) *out = std::strtoll(s.c_str(), nullptr, 10);
    return true;
}

/// Returns true if `s` is a floating-point literal (requires '.' or exponent
/// so plain integers stay classified by isIntLit).
bool X86CodeGenerator::isFloatLit(const std::string& s, double* out) const {
    if (s.empty()) return false;
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        return false;
    }
    char* endp = nullptr;
    double v = std::strtod(s.c_str(), &endp);
    if (endp == s.c_str() || *endp != '\0') return false;
    if (out) *out = v;
    return true;
}

/// Returns true if `s` refers to a global symbol emitted in `.bss`.
bool X86CodeGenerator::isGlobal(const std::string& s) const {
    return globals_.count(s) > 0;
}

/// Deduplicates a double-precision literal into the `.rodata` constant pool
/// (`.L_flt_<n>`) because SSE2 has no instruction to load a 64-bit float immediate.
/// Integer-shaped literals used in float contexts are normalized with ".0".
std::string X86CodeGenerator::internFloat(const std::string& lit) {
    std::string norm = lit;
    if (norm.find('.') == std::string::npos && norm.find('e') == std::string::npos &&
        norm.find('E') == std::string::npos) {
        norm += ".0";
    }
    auto it = float_const_labels_.find(norm);
    if (it != float_const_labels_.end()) return it->second;
    std::string lbl = ".L_flt_" + std::to_string(float_constants_.size());
    float_constants_.push_back(norm);
    float_const_labels_[norm] = lbl;
    return lbl;
}

/// Prefixes user-defined function symbols with `fn_` to avoid linker collisions
/// with libc symbols (e.g., `printf`, `exit`), leaving `main` unprefixed as the entry point.
std::string X86CodeGenerator::asmFuncName(const std::string& fn_name) const {
    if (fn_name == "main") return "main";
    return "fn_" + fn_name;
}

/// Prefixes TAC branch labels with `.L_` so GAS treats them as assembler-local symbols.
std::string X86CodeGenerator::asmLabelName(const std::string& tac_label) const {
    return ".L_" + tac_label;
}

/// Escapes a raw string for safe emission inside a GAS `.string "..."` directive.
std::string X86CodeGenerator::escapeGasString(const std::string& s) const {
    std::ostringstream oss;
    for (unsigned char c : s) {
        switch (c) {
            case '\\': oss << "\\\\"; break;
            case '"':  oss << "\\\""; break;
            case '\n': oss << "\\n"; break;
            case '\t': oss << "\\t"; break;
            case '\r': oss << "\\r"; break;
            default:
                if (c < 0x20 || c >= 0x7F) {
                    oss << "\\" << std::oct << std::setw(3) << std::setfill('0') << static_cast<int>(c) << std::dec;
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    return oss.str();
}

/// Assigns `[rbp - offset]` stack slots (each rounded up to an 8-byte multiple)
/// for all parameters, declared locals, and implicit TAC temporaries in `fn`.
/// The total frame size is rounded up to a 16-byte multiple (minimum 16) so that,
/// combined with the 8-byte return address and `push rbp`, `rsp` stays 16-byte
/// aligned before every `call` as required by the System V AMD64 ABI.
void X86CodeGenerator::layoutFunctionFrame(const TACFunction& fn) {
    cur_slots_.clear();
    int offset = 0;

    auto allocSlot = [&](const std::string& name, int byte_size, bool is_float, bool is_agg_param) {
        if (name.empty() || isGlobal(name) || cur_slots_.count(name)) return;
        int sz = (byte_size < 8) ? 8 : ((byte_size + 7) & ~7);
        SlotInfo info;
        info.byte_size = sz;
        info.is_float = is_float;
        info.is_aggregate_param = is_agg_param;
        if (is_agg_param) {
            // Reserve a separate 8-byte slot to hold the caller-supplied pointer
            // before emitPrologueParams copies the aggregate into local storage.
            offset += 8;
            info.ptr_param_offset = offset;
        }
        offset += sz;
        info.rbp_offset = offset;
        cur_slots_[name] = info;
    };

    for (const auto& p : fn.params) {
        allocSlot(p.name, p.byte_size, p.is_float, p.is_aggregate_param);
    }
    for (const auto& l : fn.locals) {
        allocSlot(l.name, l.byte_size, l.is_float, false);
    }

    // Skip '@' (string-literal pool tags), literals, and globals when scanning for temps.
    auto maybeAllocVar = [&](const std::string& op, bool is_f) {
        if (op.empty() || op[0] == '@' || isIntLit(op) || isFloatLit(op) || isGlobal(op)) return;
        allocSlot(op, 8, is_f, false);
    };

    for (const auto& ins : fn.instrs) {
        if (ins.op == TACOp::LABEL || ins.op == TACOp::GOTO) continue;
        if (ins.op != TACOp::IF_FALSE && ins.op != TACOp::IF_TRUE && ins.op != TACOp::STORE_MEM) {
            maybeAllocVar(ins.dst, ins.is_float);
        }
        if (ins.op != TACOp::CALL && ins.op != TACOp::PRINT_STR && ins.op != TACOp::PRINT_NL) {
            maybeAllocVar(ins.src1, ins.is_float);
        }
        maybeAllocVar(ins.src2, ins.is_float);
        // STORE_MEM holds a destination pointer in `dst` even when storing a float value.
        if (ins.op == TACOp::STORE_MEM) {
            maybeAllocVar(ins.dst, false);
        }
    }

    // Round up to multiple of 16 bytes so RSP remains 16-byte aligned before every call
    cur_frame_size_ = (offset + 15) & ~15;
    if (cur_frame_size_ == 0) cur_frame_size_ = 16;
}

/// Loads an integer/pointer operand (immediate, RIP-relative global, or stack slot) into `reg`.
void X86CodeGenerator::emitLoadInt(const std::string& op, const std::string& reg) {
    long long imm = 0;
    if (isIntLit(op, &imm)) {
        text_out_ << "    mov " << reg << ", " << imm << "\n";
        return;
    }
    double fimm = 0.0;
    if (isFloatLit(op, &fimm)) {
        text_out_ << "    mov " << reg << ", " << static_cast<long long>(fimm) << "\n";
        return;
    }
    if (isGlobal(op)) {
        text_out_ << "    mov " << reg << ", QWORD PTR " << op << "[rip]\n";
        return;
    }
    auto it = cur_slots_.find(op);
    if (it != cur_slots_.end()) {
        text_out_ << "    mov " << reg << ", QWORD PTR [rbp - " << it->second.rbp_offset << "]\n";
    } else {
        text_out_ << "    xor " << reg << ", " << reg << "\n";
    }
}

/// Stores `reg` into a RIP-relative global or the local stack slot for `op`.
void X86CodeGenerator::emitStoreInt(const std::string& op, const std::string& reg) {
    if (isGlobal(op)) {
        text_out_ << "    mov QWORD PTR " << op << "[rip], " << reg << "\n";
        return;
    }
    auto it = cur_slots_.find(op);
    if (it != cur_slots_.end()) {
        text_out_ << "    mov QWORD PTR [rbp - " << it->second.rbp_offset << "], " << reg << "\n";
    }
}

/// Loads a double operand into `xmm`, interning numeric literals into `.rodata`.
void X86CodeGenerator::emitLoadFloat(const std::string& op, const std::string& xmm) {
    double imm = 0.0;
    long long iimm = 0;
    if (isFloatLit(op, &imm) || isIntLit(op, &iimm)) {
        std::string lbl = internFloat(op);
        text_out_ << "    movsd " << xmm << ", QWORD PTR " << lbl << "[rip]\n";
        return;
    }
    if (isGlobal(op)) {
        text_out_ << "    movsd " << xmm << ", QWORD PTR " << op << "[rip]\n";
        return;
    }
    auto it = cur_slots_.find(op);
    if (it != cur_slots_.end()) {
        text_out_ << "    movsd " << xmm << ", QWORD PTR [rbp - " << it->second.rbp_offset << "]\n";
    }
}

/// Stores `xmm` (64-bit double) into a RIP-relative global or local stack slot.
void X86CodeGenerator::emitStoreFloat(const std::string& op, const std::string& xmm) {
    if (isGlobal(op)) {
        text_out_ << "    movsd QWORD PTR " << op << "[rip], " << xmm << "\n";
        return;
    }
    auto it = cur_slots_.find(op);
    if (it != cur_slots_.end()) {
        text_out_ << "    movsd QWORD PTR [rbp - " << it->second.rbp_offset << "], " << xmm << "\n";
    }
}

/// Computes the effective address of `var` (global or stack slot) into `reg`.
void X86CodeGenerator::emitLoadAddr(const std::string& var, const std::string& reg) {
    if (isGlobal(var)) {
        text_out_ << "    lea " << reg << ", " << var << "[rip]\n";
        return;
    }
    auto it = cur_slots_.find(var);
    if (it != cur_slots_.end()) {
        text_out_ << "    lea " << reg << ", [rbp - " << it->second.rbp_offset << "]\n";
    } else {
        text_out_ << "    xor " << reg << ", " << reg << "\n";
    }
}

/// Spills incoming System V AMD64 arguments from `rdi..r9` (first 6 int/ptr),
/// `xmm0..xmm7` (first 8 float), and the caller's stack area (`[rbp + 16]`+,
/// above saved `rbp` and return address) into their assigned local slots.
/// Aggregate value parameters are copied in a second pass after all register
/// arguments are safely saved, avoiding clobbering `rsi` while still reading params.
void X86CodeGenerator::emitPrologueParams(const TACFunction& fn) {
    static const char* int_regs[6] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    static const char* xmm_regs[8] = {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"};

    int int_idx = 0;
    int xmm_idx = 0;
    int stack_arg_offset = 16; // [rbp + 16] is first stack argument

    for (const auto& p : fn.params) {
        const SlotInfo& slot = cur_slots_.at(p.name);
        if (p.is_float) {
            if (xmm_idx < 8) {
                text_out_ << "    movsd QWORD PTR [rbp - " << slot.rbp_offset << "], "
                          << xmm_regs[xmm_idx++] << "\n";
            } else {
                text_out_ << "    movsd xmm0, QWORD PTR [rbp + " << stack_arg_offset << "]\n";
                text_out_ << "    movsd QWORD PTR [rbp - " << slot.rbp_offset << "], xmm0\n";
                stack_arg_offset += 8;
            }
        } else {
            int dst_off = p.is_aggregate_param ? slot.ptr_param_offset : slot.rbp_offset;
            if (int_idx < 6) {
                text_out_ << "    mov QWORD PTR [rbp - " << dst_off << "], "
                          << int_regs[int_idx++] << "\n";
            } else {
                text_out_ << "    mov rax, QWORD PTR [rbp + " << stack_arg_offset << "]\n";
                text_out_ << "    mov QWORD PTR [rbp - " << dst_off << "], rax\n";
                stack_arg_offset += 8;
            }
        }
    }

    // Copy aggregate value parameters from incoming pointer into local stack storage
    for (const auto& p : fn.params) {
        if (!p.is_aggregate_param) continue;
        const SlotInfo& slot = cur_slots_.at(p.name);
        text_out_ << "    mov rsi, QWORD PTR [rbp - " << slot.ptr_param_offset << "]\n";
        for (int off = 0; off < slot.byte_size; off += 8) {
            text_out_ << "    mov rax, QWORD PTR [rsi + " << off << "]\n";
            text_out_ << "    mov QWORD PTR [rbp - " << (slot.rbp_offset - off) << "], rax\n";
        }
    }
}

/// Emits a System V AMD64 function call sequence for `call_ins`:
/// 1. Partitions args into register args (`rdi..r9` for first 6 int/ptr,
///    `xmm0..xmm7` for first 8 float) and stack-spilled overflow args.
/// 2. Inserts 8 bytes of padding when the stack-spill count is odd so `rsp`
///    remains 16-byte aligned across `call`, then pushes spills right-to-left.
/// 3. Loads register args (using `xmm15` for earlier float spills to avoid
///    clobbering `xmm0..xmm7`), sets `eax` to the number of XMM register args
///    per the SysV variadic ABI, invokes the callee, cleans up the stack, and
///    stores the return value from `rax` or `xmm0`.
void X86CodeGenerator::emitCallSeq(const TACInstr& call_ins, const std::vector<PendingParam>& params) {
    static const char* int_regs[6] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    static const char* xmm_regs[8] = {"xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"};

    struct AssignedParam {
        PendingParam param;
        bool on_stack = false;
        int reg_idx = 0;
    };

    std::vector<AssignedParam> reg_params;
    std::vector<PendingParam> stack_params;
    int int_idx = 0;
    int xmm_idx = 0;

    for (const auto& p : params) {
        if (p.is_float) {
            if (xmm_idx < 8) {
                reg_params.push_back({p, false, xmm_idx++});
            } else {
                stack_params.push_back(p);
            }
        } else {
            if (int_idx < 6) {
                reg_params.push_back({p, false, int_idx++});
            } else {
                stack_params.push_back(p);
            }
        }
    }

    int stack_bytes = static_cast<int>(stack_params.size()) * 8;
    // Maintain 16-byte stack alignment when pushing an odd number of 8-byte spill slots.
    int align_pad = (stack_params.size() % 2 == 1) ? 8 : 0;
    if (align_pad > 0) {
        text_out_ << "    sub rsp, " << align_pad << "\n";
    }
    for (int i = static_cast<int>(stack_params.size()) - 1; i >= 0; --i) {
        const auto& sp = stack_params[static_cast<size_t>(i)];
        if (sp.is_float) {
            emitLoadFloat(sp.val, "xmm15");
            text_out_ << "    sub rsp, 8\n";
            text_out_ << "    movsd QWORD PTR [rsp], xmm15\n";
        } else {
            emitLoadInt(sp.val, "rax");
            text_out_ << "    push rax\n";
        }
    }
     for (const auto& rp : reg_params) {
        if (rp.param.is_float) {
            emitLoadFloat(rp.param.val, xmm_regs[rp.reg_idx]);
        } else {
            emitLoadInt(rp.param.val, int_regs[rp.reg_idx]);
        }
    }

   

    // SysV ABI: `al` carries the number of vector registers used for variadic callees.
    text_out_ << "    mov eax, " << xmm_idx << "\n";
    text_out_ << "    call " << asmFuncName(call_ins.src1) << "\n";
    int total_pop = stack_bytes + align_pad;
    if (total_pop > 0) {
        text_out_ << "    add rsp, " << total_pop << "\n";
    }

    if (!call_ins.dst.empty()) {
        if (call_ins.is_float) {
            emitStoreFloat(call_ins.dst, "xmm0");
        } else {
            emitStoreInt(call_ins.dst, "rax");
        }
    }
}
/// Emits the complete prologue, TAC instruction lowering, and unified epilogue
/// for a single function `fn` into `text_out_`.
void X86CodeGenerator::emitFunction(const TACFunction& fn) {
    layoutFunctionFrame(fn);
    cur_func_end_label_ = ".L_epilogue_" + fn.name;
    std::string afn = asmFuncName(fn.name);
    text_out_ << "\n.globl " << afn << "\n";
    text_out_ << ".type " << afn << ", @function\n";
    text_out_ << afn << ":\n";
    text_out_ << "    push rbp\n";
    text_out_ << "    mov rbp, rsp\n";
    text_out_ << "    sub rsp, " << cur_frame_size_ << "\n";
    emitPrologueParams(fn);
    std::vector<PendingParam> pending_params;
     for (const auto& ins : fn.instrs) {
        if (ins.op == TACOp::LABEL) {
            text_out_ << asmLabelName(ins.dst) << ":\n";
            continue;
        }
        if (ins.op == TACOp::NOP) {
            continue;
        }
   

        text_out_ << " #" << ins.toString() << "\n";

        switch (ins.op) {
            case TACOp::PARAM:
                pending_params.push_back({ins.src1, ins.is_float});
                break;

            case TACOp::CALL:
                emitCallSeq(ins, pending_params);
                pending_params.clear();
                break;

            case TACOp::ASSIGN:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::ADD:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    emitLoadFloat(ins.src2, "xmm1");
                    text_out_ << "    addsd xmm0, xmm1\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    emitLoadInt(ins.src2, "rcx");
                    text_out_ << "    add rax, rcx\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::SUB:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    emitLoadFloat(ins.src2, "xmm1");
                    text_out_ << "    subsd xmm0, xmm1\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    emitLoadInt(ins.src2, "rcx");
                    text_out_ << "    sub rax, rcx\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::MUL:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    emitLoadFloat(ins.src2, "xmm1");
                    text_out_ << "    mulsd xmm0, xmm1\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    emitLoadInt(ins.src2, "rcx");
                    text_out_ << "    imul rax, rcx\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::DIV:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    emitLoadFloat(ins.src2, "xmm1");
                    text_out_ << "    divsd xmm0, xmm1\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    emitLoadInt(ins.src2, "rcx");
                    // Sign-extend rax into rdx:rax before signed 64-bit division; quotient is in rax.
                    text_out_ << "    cqo\n";
                    text_out_ << "    idiv rcx\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::MOD:
                emitLoadInt(ins.src1, "rax");
                emitLoadInt(ins.src2, "rcx");
                // Remainder of signed rdx:rax / rcx is returned in rdx.
                text_out_ << "    cqo\n";
                text_out_ << "    idiv rcx\n";
                emitStoreInt(ins.dst, "rdx");
                break;

            case TACOp::SHL:
                emitLoadInt(ins.src1, "rax");
                emitLoadInt(ins.src2, "rcx");
                text_out_ << "    sal rax, cl\n";
                emitStoreInt(ins.dst, "rax");
                break;

            case TACOp::NEG:
                if (ins.is_float) {
                    // SSE2 has no float-negate instruction; flip sign bit 63 via the 16-byte-aligned mask.
                    emitLoadFloat(ins.src1, "xmm0");
                    text_out_ << "    xorpd xmm0, XMMWORD PTR .L_fsign[rip]\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    text_out_ << "    neg rax\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::NOT:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    text_out_ << "    xorpd xmm1, xmm1\n";
                    text_out_ << "    ucomisd xmm0, xmm1\n";
                    text_out_ << "    sete al\n";
                    text_out_ << "    movzx rax, al\n";
                    emitStoreInt(ins.dst, "rax");
                } else {
                    emitLoadInt(ins.src1, "rax");
                    text_out_ << "    cmp rax, 0\n";
                    text_out_ << "    sete al\n";
                    text_out_ << "    movzx rax, al\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;

            case TACOp::I2F:
                emitLoadInt(ins.src1, "rax");
                text_out_ << "    cvtsi2sd xmm0, rax\n";
                emitStoreFloat(ins.dst, "xmm0");
                break;

            case TACOp::F2I:
                // Use truncating conversion (cvttsd2si) to match C/C++ float-to-int semantics.
                emitLoadFloat(ins.src1, "xmm0");
                text_out_ << "    cvttsd2si rax, xmm0\n";
                emitStoreInt(ins.dst, "rax");
                break;

            case TACOp::EQ:
            case TACOp::NEQ:
            case TACOp::LT:
            case TACOp::LE:
            case TACOp::GT:
            case TACOp::GE: {
                if (ins.is_float) {
                    // `ucomisd` reports ordering in CF/ZF (not SF/OF), so use unsigned setb/seta flags.
                    emitLoadFloat(ins.src1, "xmm0");
                    emitLoadFloat(ins.src2, "xmm1");
                    text_out_ << "    ucomisd xmm0, xmm1\n";
                    const char* setcc = "sete";
                    switch (ins.op) {
                        case TACOp::EQ:  setcc = "sete";  break;
                        case TACOp::NEQ: setcc = "setne"; break;
                        case TACOp::LT:  setcc = "setb";  break;
                        case TACOp::LE:  setcc = "setbe"; break;
                        case TACOp::GT:  setcc = "seta";  break;
                        case TACOp::GE:  setcc = "setae"; break;
                        default: break;
                    }
                    text_out_ << "    " << setcc << " al\n";
                    text_out_ << "    movzx rax, al\n";
                    emitStoreInt(ins.dst, "rax");
                } else {
                    // Integer `cmp` sets SF/OF, so use signed setl/setg condition codes.
                    emitLoadInt(ins.src1, "rax");
                    emitLoadInt(ins.src2, "rcx");
                    text_out_ << "    cmp rax, rcx\n";
                    const char* setcc = "sete";
                    switch (ins.op) {
                        case TACOp::EQ:  setcc = "sete";  break;
                        case TACOp::NEQ: setcc = "setne"; break;
                        case TACOp::LT:  setcc = "setl";  break;
                        case TACOp::LE:  setcc = "setle"; break;
                        case TACOp::GT:  setcc = "setg";  break;
                        case TACOp::GE:  setcc = "setge"; break;
                        default: break;
                    }
                    text_out_ << "    " << setcc << " al\n";
                    text_out_ << "    movzx rax, al\n";
                    emitStoreInt(ins.dst, "rax");
                }
                break;
            }

            case TACOp::GOTO:
                text_out_ << "    jmp " << asmLabelName(ins.dst) << "\n";
                break;

            case TACOp::IF_FALSE:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    text_out_ << "    xorpd xmm1, xmm1\n";
                    text_out_ << "    ucomisd xmm0, xmm1\n";
                    text_out_ << "    je " << asmLabelName(ins.dst) << "\n";
                } else {
                    emitLoadInt(ins.src1, "rax");
                    text_out_ << "    cmp rax, 0\n";
                    text_out_ << "    je " << asmLabelName(ins.dst) << "\n";
                }
                break;

            case TACOp::IF_TRUE:
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    text_out_ << "    xorpd xmm1, xmm1\n";
                    text_out_ << "    ucomisd xmm0, xmm1\n";
                    text_out_ << "    jne " << asmLabelName(ins.dst) << "\n";
                } else {
                    emitLoadInt(ins.src1, "rax");
                    text_out_ << "    cmp rax, 0\n";
                    text_out_ << "    jne " << asmLabelName(ins.dst) << "\n";
                }
                break;

            case TACOp::ADDR_OF:
                emitLoadAddr(ins.src1, "rax");
                emitStoreInt(ins.dst, "rax");
                break;

            case TACOp::LOAD_MEM:
                emitLoadInt(ins.src1, "rax");
                if (ins.is_float) {
                    text_out_ << "    movsd xmm0, QWORD PTR [rax]\n";
                    emitStoreFloat(ins.dst, "xmm0");
                } else {
                    text_out_ << "    mov rcx, QWORD PTR [rax]\n";
                    emitStoreInt(ins.dst, "rcx");
                }
                break;

            case TACOp::STORE_MEM:
                emitLoadInt(ins.dst, "rax");
                if (ins.is_float) {
                    emitLoadFloat(ins.src1, "xmm0");
                    text_out_ << "    movsd QWORD PTR [rax], xmm0\n";
                } else {
                    emitLoadInt(ins.src1, "rcx");
                    text_out_ << "    mov QWORD PTR [rax], rcx\n";
                }
                break;

            case TACOp::RETURN:
                if (!ins.src1.empty()) {
                    if (fn.return_is_float) {
                        emitLoadFloat(ins.src1, "xmm0");
                    } else {
                        emitLoadInt(ins.src1, "rax");
                    }
                }
                text_out_ << "    jmp " << cur_func_end_label_ << "\n";
                break;

            // printf/scanf are variadic: SysV ABI requires `al` to hold the count of XMM
            // register arguments (0 for integer/pointer/string calls, 1 for PRINT_FLOAT).
            case TACOp::PRINT_INT:
                emitLoadInt(ins.src1, "rsi");
                text_out_ << "    lea rdi, .LC_fmt_int[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call printf\n";
                break;

            case TACOp::PRINT_FLOAT:
                emitLoadFloat(ins.src1, "xmm0");
                text_out_ << "    lea rdi, .LC_fmt_flt[rip]\n";
                text_out_ << "    mov eax, 1\n";
                text_out_ << "    call printf\n";
                break;

            case TACOp::PRINT_CHAR:
                emitLoadInt(ins.src1, "rsi");
                text_out_ << "    lea rdi, .LC_fmt_chr[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call printf\n";
                break;

            case TACOp::PRINT_STR: {
                // Strip the 4-character "@str" prefix emitted by TAC to recover the pool index.
                std::string idx_str = ins.src1.size() > 4 ? ins.src1.substr(4) : "0";
                text_out_ << "    lea rsi, .L_str_" << idx_str << "[rip]\n";
                text_out_ << "    lea rdi, .LC_fmt_str[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call printf\n";
                break;
            }

            case TACOp::PRINT_NL:
                text_out_ << "    lea rdi, .LC_fmt_nl[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call printf\n";
                break;

            case TACOp::READ_INT:
                emitLoadInt(ins.src1, "rsi");
                text_out_ << "    lea rdi, .LC_scn_int[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call scanf\n";
                break;

            case TACOp::READ_FLOAT:
                emitLoadInt(ins.src1, "rsi");
                text_out_ << "    lea rdi, .LC_scn_flt[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call scanf\n";
                break;

            case TACOp::READ_CHAR:
                emitLoadInt(ins.src1, "rax");
                // Zero the full 8-byte slot first because `scanf(" %c", ...)` writes only 1 byte.
                text_out_ << "    mov QWORD PTR [rax], 0\n";
                text_out_ << "    mov rsi, rax\n";
                text_out_ << "    lea rdi, .LC_scn_chr[rip]\n";
                text_out_ << "    xor eax, eax\n";
                text_out_ << "    call scanf\n";
                break;

            default:
                break;
        }
    }

    text_out_ << cur_func_end_label_ << ":\n";
    text_out_ << "    leave\n";
    text_out_ << "    ret\n";
    text_out_ << ".size " << afn << ", .-" << afn << "\n";
}

/// Generates the full assembly translation unit for `prog`.
/// Functions are lowered into `text_out_` first so every float literal encountered
/// during codegen is interned before `.rodata` is serialized.
std::string X86CodeGenerator::generate(const TACProgram& prog) {
    globals_.clear();
    float_constants_.clear();
    float_const_labels_.clear();
    text_out_.str("");
    text_out_.clear();

    for (const auto& g : prog.globals) {
        globals_.insert(g.name);
    }

    for (const auto& fn : prog.functions) {
        emitFunction(fn);
    }

    std::ostringstream out;
    out << "# ============================================================\n";
    out << "# PrismCC++ Native x86-64 Assembly (Intel Syntax, SysV ABI)\n";
    out << "# Assemble & Link: gcc -no-pie <file>.s -o <binary>\n";
    out << "# ============================================================\n";
    out << ".intel_syntax noprefix\n\n";

    out << ".section .rodata\n";
    out << ".LC_fmt_int: .string \"%lld\"\n";
    out << ".LC_fmt_flt: .string \"%g\"\n";
    out << ".LC_fmt_chr: .string \"%c\"\n";
    out << ".LC_fmt_str: .string \"%s\"\n";
    out << ".LC_fmt_nl:  .string \"\\n\"\n";
    out << ".LC_scn_int: .string \"%lld\"\n";
    out << ".LC_scn_flt: .string \"%lf\"\n";
    out << ".LC_scn_chr: .string \" %c\"\n";
    // 16-byte-aligned sign-bit mask for `xorpd` float negation (flips bit 63 of low double).
    out << ".align 16\n";
    out << ".L_fsign: .quad 0x8000000000000000\n";
    out << "          .quad 0x0000000000000000\n";

    for (size_t i = 0; i < prog.string_literals.size(); ++i) {
        out << ".L_str_" << i << ": .string \"" << escapeGasString(prog.string_literals[i]) << "\"\n";
    }
    for (size_t i = 0; i < float_constants_.size(); ++i) {
        out << ".align 8\n";
        out << ".L_flt_" << i << ": .double " << float_constants_[i] << "\n";
    }

    if (!prog.globals.empty()) {
        out << "\n.section .bss\n";
        for (const auto& g : prog.globals) {
            int sz = (g.byte_size < 8) ? 8 : ((g.byte_size + 7) & ~7);
            out << ".align 8\n";
            out << g.name << ": .skip " << sz << "\n";
        }
    }

    out << "\n.section .text\n";
    out << text_out_.str();
    // Mark the stack non-executable for ELF linkers (suppresses GNU ld executable-stack warning).
    out << "\n.section .note.GNU-stack,\"\",@progbits\n";
    return out.str();
}

}  // namespace prismcc
