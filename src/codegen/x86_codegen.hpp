#pragma once

#include "ir/tac.hpp"

#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace prismcc {

class X86CodeGenerator {
public:
    std::string generate(const TACProgram& prog);

private:
    struct SlotInfo {
        int rbp_offset = 0;      // [rbp - rbp_offset]
        int ptr_param_offset = 0; // For aggregate params: incoming ptr slot
        int byte_size = 8;
        bool is_float = false;
        bool is_aggregate_param = false;
    };

    std::unordered_set<std::string> globals_;
    std::vector<std::string> float_constants_;
    std::unordered_map<std::string, std::string> float_const_labels_;

    std::ostringstream text_out_;
    std::unordered_map<std::string, SlotInfo> cur_slots_;
    int cur_frame_size_ = 0;
    std::string cur_func_end_label_;

    std::string internFloat(const std::string& lit);
    std::string asmFuncName(const std::string& fn_name) const;
    std::string asmLabelName(const std::string& tac_label) const;
    std::string escapeGasString(const std::string& s) const;

    bool isIntLit(const std::string& s, long long* out = nullptr) const;
    bool isFloatLit(const std::string& s, double* out = nullptr) const;
    bool isGlobal(const std::string& s) const;

    void layoutFunctionFrame(const TACFunction& fn);
    void emitFunction(const TACFunction& fn);
    void emitPrologueParams(const TACFunction& fn);

    void emitLoadInt(const std::string& op, const std::string& reg);
    void emitStoreInt(const std::string& op, const std::string& reg);
    void emitLoadFloat(const std::string& op, const std::string& xmm);
    void emitStoreFloat(const std::string& op, const std::string& xmm);
    void emitLoadAddr(const std::string& var, const std::string& reg);

    struct PendingParam {
        std::string val;
        bool is_float = false;
    };
    void emitCallSeq(const TACInstr& call_ins, const std::vector<PendingParam>& params);
};

}  // namespace prismcc
