#pragma once

// Phase 5 (CFG Construction & 5-Pass Fixpoint Optimizer) — PrismCC++
// Declares the Control Flow Graph (CFG) representation built over Three-Address
// Code (TAC), along with construction, flattening, and text/JSON export helpers.

#include "ir/tac.hpp"

#include <string>
#include <vector>

namespace prismcc {

// Maximal straight-line sequence of TAC instructions entered only at the first
// instruction and exited only at the last. `preds` and `succs` store indices
// into the owning `FunctionCFG::blocks` vector.
struct BasicBlock {
    int id = 0;
    std::string name;
    std::vector<TACInstr> instrs;
    std::vector<int> preds;
    std::vector<int> succs;
};

// Intraprocedural CFG for a single TAC function; `blocks[0]` is always the
// entry block (BB0).
struct FunctionCFG {
    std::string func_name;
    std::vector<BasicBlock> blocks;
};

// Partitions `fn`'s linear TAC stream into basic blocks using leader-based
// partitioning and wires predecessor/successor control-flow edges.
FunctionCFG buildFunctionCFG(const TACFunction& fn);
// Concatenates all basic blocks in `cfg` back into `out_fn.instrs` in block order.
void flattenCFG(const FunctionCFG& cfg, TACFunction& out_fn);

// Builds a CFG for every function in `prog`.
std::vector<FunctionCFG> buildProgramCFG(const TACProgram& prog);
// Formats a program's CFGs as a human-readable diagnostic listing.
std::string cfgToText(const std::vector<FunctionCFG>& cfgs);
// Serializes a program's CFGs as a JSON array for tooling/UI inspection.
std::string cfgToJson(const std::vector<FunctionCFG>& cfgs);

}  // namespace prismcc
