// Phase 5 (CFG Construction & 5-Pass Fixpoint Optimizer) — PrismCC++
// Implements leader-based CFG construction, flattening back to linear TAC,
// and human-readable / JSON serialization.

#include "optimizer/cfg.hpp"
#include "common/json_writer.hpp"

#include <algorithm>
#include <sstream>
#include <unordered_map>

namespace prismcc {

// Returns true for control-transfer opcodes that terminate a basic block.
static bool isTerminator(TACOp op) {
    return op == TACOp::GOTO || op == TACOp::IF_FALSE ||
           op == TACOp::IF_TRUE || op == TACOp::RETURN;
}

// Appends block index `v` only if absent (avoids duplicate edges when a
// conditional branch targets its immediate fall-through block).
static void addUniqueEdge(std::vector<int>& vec, int v) {
    if (std::find(vec.begin(), vec.end(), v) == vec.end()) {
        vec.push_back(v);
    }
}

// Constructs a function CFG in three passes:
//   1. Mark leaders (first instruction, branch targets/LABELs, instructions
//      immediately following a terminator).
//   2. Slice instructions at each leader into numbered basic blocks (BB0..BBn)
//      and record label -> block index mappings.
//   3. Connect `succs` and `preds` based on each block's final instruction.
FunctionCFG buildFunctionCFG(const TACFunction& fn) {
    FunctionCFG cfg;
    cfg.func_name = fn.name;
    const auto& instrs = fn.instrs;
    if (instrs.empty()) {
        // Ensure every function CFG has at least a single empty entry block (BB0).
        BasicBlock bb;
        bb.id = 0;
        bb.name = "BB0";
        cfg.blocks.push_back(bb);
        return cfg;
    }

    // 1. Identify basic block leaders.
    size_t n = instrs.size();
    std::vector<bool> is_leader(n, false);
    is_leader[0] = true;
    for (size_t i = 0; i < n; ++i) {
        if (instrs[i].op == TACOp::LABEL) {
            is_leader[i] = true;
        }
        if (isTerminator(instrs[i].op) && i + 1 < n) {
            is_leader[i + 1] = true;
        }
    }

    // 2. Partition instructions at leaders and index labels for edge resolution.
    std::unordered_map<std::string, int> label_to_bb;
    BasicBlock cur;
    for (size_t i = 0; i < n; ++i) {
        if (is_leader[i] && !cur.instrs.empty()) {
            cfg.blocks.push_back(std::move(cur));
            cur = BasicBlock();
        }
        if (cur.instrs.empty()) {
            cur.id = static_cast<int>(cfg.blocks.size());
            cur.name = "BB" + std::to_string(cur.id);
        }
        if (instrs[i].op == TACOp::LABEL) {
            label_to_bb[instrs[i].dst] = cur.id;
        }
        cur.instrs.push_back(instrs[i]);
    }
    if (!cur.instrs.empty()) {
        cfg.blocks.push_back(std::move(cur));
    }

    // 3. Wire directed control-flow edges from each block's trailing instruction.
    int nb = static_cast<int>(cfg.blocks.size());
    for (int i = 0; i < nb; ++i) {
        BasicBlock& bb = cfg.blocks[static_cast<size_t>(i)];
        if (bb.instrs.empty()) continue;
        const TACInstr& last = bb.instrs.back();
        if (last.op == TACOp::GOTO) {
            auto it = label_to_bb.find(last.dst);
            if (it != label_to_bb.end()) {
                addUniqueEdge(bb.succs, it->second);
                addUniqueEdge(cfg.blocks[static_cast<size_t>(it->second)].preds, i);
            }
        } else if (last.op == TACOp::IF_FALSE || last.op == TACOp::IF_TRUE) {
            auto it = label_to_bb.find(last.dst);
            if (it != label_to_bb.end()) {
                addUniqueEdge(bb.succs, it->second);
                addUniqueEdge(cfg.blocks[static_cast<size_t>(it->second)].preds, i);
            }
            if (i + 1 < nb) {
                addUniqueEdge(bb.succs, i + 1);
                addUniqueEdge(cfg.blocks[static_cast<size_t>(i + 1)].preds, i);
            }
        } else if (last.op == TACOp::RETURN) {
            // Exit block: no successors
        } else {
            // Non-terminator ending: implicit fall-through to the next block.
            if (i + 1 < nb) {
                addUniqueEdge(bb.succs, i + 1);
                addUniqueEdge(cfg.blocks[static_cast<size_t>(i + 1)].preds, i);
            }
        }
    }

    return cfg;
}

// Linearizes `cfg` back into `out_fn.instrs`, preserving existing block order
// (which preserves implicit fall-through edges).
void flattenCFG(const FunctionCFG& cfg, TACFunction& out_fn) {
    out_fn.instrs.clear();
    for (const auto& bb : cfg.blocks) {
        for (const auto& ins : bb.instrs) {
            out_fn.instrs.push_back(ins);
        }
    }
}

// Builds a CFG for each function defined in `prog`.
std::vector<FunctionCFG> buildProgramCFG(const TACProgram& prog) {
    std::vector<FunctionCFG> out;
    for (const auto& fn : prog.functions) {
        out.push_back(buildFunctionCFG(fn));
    }
    return out;
}

// Renders all function CFGs, including predecessor/successor lists and TAC.
std::string cfgToText(const std::vector<FunctionCFG>& cfgs) {
    std::ostringstream oss;
    oss << "=== CONTROL FLOW GRAPH (CFG) ===\n";
    for (const auto& cfg : cfgs) {
        oss << "\nFunction: " << cfg.func_name << " (" << cfg.blocks.size() << " basic blocks)\n";
        for (const auto& bb : cfg.blocks) {
            oss << "  [" << bb.name << "] preds={";
            for (size_t i = 0; i < bb.preds.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "BB" << bb.preds[i];
            }
            oss << "} succs={";
            for (size_t i = 0; i < bb.succs.size(); ++i) {
                if (i > 0) oss << ",";
                oss << "BB" << bb.succs[i];
            }
            oss << "}\n";
            for (const auto& ins : bb.instrs) {
                oss << "      " << ins.toString() << "\n";
            }
        }
    }
    return oss.str();
}

// Serializes all function CFGs as a JSON array of `{func_name, blocks}`.
std::string cfgToJson(const std::vector<FunctionCFG>& cfgs) {
    JsonWriter jw;
    jw.beginArray();
    for (const auto& cfg : cfgs) {
        jw.beginObject();
        jw.kv("func_name", cfg.func_name);
        jw.key("blocks");
        jw.beginArray();
        for (const auto& bb : cfg.blocks) {
            jw.beginObject();
            jw.kv("id", bb.id);
            jw.kv("name", bb.name);
            jw.key("preds");
            jw.beginArray();
            for (int p : bb.preds) jw.value(p);
            jw.endArray();
            jw.key("succs");
            jw.beginArray();
            for (int s : bb.succs) jw.value(s);
            jw.endArray();
            jw.key("instructions");
            jw.beginArray();
            for (const auto& ins : bb.instrs) jw.value(ins.toString());
            jw.endArray();
            jw.endObject();
        }
        jw.endArray();
        jw.endObject();
    }
    jw.endArray();
    return jw.str();
}

}  // namespace prismcc
