#pragma once

#include "ir/tac.hpp"
#include "optimizer/cfg.hpp"

#include <map>
#include <string>
#include <unordered_set>
#include <vector>

namespace prismcc {

struct OptLogEntry {
    int iteration = 1;
    std::string pass_name;
    std::string func_name;
    std::string block_id;
    std::string before_instr;
    std::string after_instr;
};

struct OptMetrics {
    size_t instrs_before = 0;
    size_t instrs_after = 0;
    double reduction_pct = 0.0;
    size_t blocks_before = 0;
    size_t blocks_after = 0;
    std::map<std::string, size_t> pass_counts;
};

class Optimizer {
public:
    TACProgram optimize(const TACProgram& input, bool enabled = true);

    const std::vector<OptLogEntry>& log() const { return log_; }
    const OptMetrics& metrics() const { return metrics_; }
    const std::vector<FunctionCFG>& cfgsBefore() const { return cfgs_before_; }
    const std::vector<FunctionCFG>& cfgsAfter() const { return cfgs_after_; }

    std::string reportText() const;
    std::string telemetryToJson() const;

private:
    std::vector<OptLogEntry> log_;
    OptMetrics metrics_;
    std::vector<FunctionCFG> cfgs_before_;
    std::vector<FunctionCFG> cfgs_after_;
    std::unordered_set<std::string> global_vars_;

    void recordTransform(int iter, const std::string& pass, const std::string& func,
                         const std::string& bb, const std::string& before, const std::string& after);

    bool passConstantFolding(TACFunction& fn, int iter);
    bool passConstantAndCopyProp(TACFunction& fn, int iter,
                                 const std::unordered_set<std::string>& addr_taken);
    bool passAlgebraicAndStrength(TACFunction& fn, int iter);
    bool passLocalCSE(TACFunction& fn, int iter,
                      const std::unordered_set<std::string>& addr_taken);
    bool passDeadCodeAndUnreachable(TACFunction& fn, int iter,
                                    const std::unordered_set<std::string>& addr_taken);
};

}  // namespace prismcc
