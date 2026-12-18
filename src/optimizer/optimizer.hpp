#pragma once

// Phase 5 (CFG Construction & 5-Pass Fixpoint Optimizer) — PrismCC++
// Declares the `Optimizer` driver and its telemetry records (`OptLogEntry`,
// `OptMetrics`) for the 5-pass intraprocedural TAC fixpoint pipeline.

#include "ir/tac.hpp"
#include "optimizer/cfg.hpp"

#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

// Single transformation recorded during an optimization pass for telemetry.
struct OptLogEntry {
    int iteration = 1;
    std::string pass_name;
    std::string func_name;
    std::string block_id;
    std::string before_instr;
    std::string after_instr;
};

// Aggregate before/after IR counts and per-pass transformation totals.
struct OptMetrics {
    size_t instrs_before = 0;
    size_t instrs_after = 0;
    double reduction_pct = 0.0;
    size_t blocks_before = 0;
    size_t blocks_after = 0;
    std::map<std::string, size_t> pass_counts;
};

// Runs up to 5 fixpoint iterations of 5 intraprocedural optimization passes
// over each function in a TACProgram, capturing before/after CFGs and metrics.
class Optimizer {
public:
    // Optimizes `input` and returns the transformed copy. When `enabled` is
    // false, returns `input` unchanged while still populating baseline CFGs
    // and instruction/block metrics.
    TACProgram optimize(const TACProgram& input, bool enabled = true);

    const std::vector<OptLogEntry>& log() const { return log_; }
    const OptMetrics& metrics() const { return metrics_; }
    const std::vector<FunctionCFG>& cfgsBefore() const { return cfgs_before_; }
    const std::vector<FunctionCFG>& cfgsAfter() const { return cfgs_after_; }

    // Formats metrics and the full transformation log as readable text.
    std::string reportText() const;
    // Serializes metrics and transformation log entries to JSON.
    std::string telemetryToJson() const;

private:
    std::vector<OptLogEntry> log_;
    OptMetrics metrics_;
    std::vector<FunctionCFG> cfgs_before_;
    std::vector<FunctionCFG> cfgs_after_;
    // Program-level global variables, treated conservatively across indirect
    // stores/calls/reads and never eliminated as dead local stores.
    std::unordered_set<std::string> global_vars_;

    // Appends an `OptLogEntry` and increments the counter for `pass`.
    void recordTransform(int iter, const std::string& pass, const std::string& func,
                         const std::string& bb, const std::string& before, const std::string& after);

    // Pass 1: Folds constant int/float expressions, I2F, and constant branches.
    bool passConstantFolding(TACFunction& fn, int iter);
    // Pass 2: Local (per-block) constant and copy propagation with conservative
    // invalidation of `addr_taken` and `global_vars_` on side-effecting ops.
    bool passConstantAndCopyProp(TACFunction& fn, int iter,
                                 const std::unordered_set<std::string>& addr_taken);
    // Pass 3: Algebraic identity/annihilator rewrites and strength reduction
    // (e.g., `x * 2^k -> x << k`).
    bool passAlgebraicAndStrength(TACFunction& fn, int iter);
    // Pass 4: Block-local Common Subexpression Elimination with commutative
    // operand normalization and alias-safe invalidation.
    bool passLocalCSE(TACFunction& fn, int iter,
                      const std::unordered_set<std::string>& addr_taken);
    // Pass 5: Strips NOPs, prunes unreachable blocks via BFS from BB0, and runs
    // backward CFG liveness analysis to eliminate dead pure stores.
    bool passDeadCodeAndUnreachable(TACFunction& fn, int iter,
                                    const std::unordered_set<std::string>& addr_taken);
};

}  // namespace prismcc
