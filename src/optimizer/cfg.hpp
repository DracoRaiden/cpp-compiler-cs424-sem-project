#pragma once

#include "ir/tac.hpp"

#include <string>
#include <vector>

namespace prismcc {

struct BasicBlock {
    int id = 0;
    std::string name;
    std::vector<TACInstr> instrs;
    std::vector<int> preds;
    std::vector<int> succs;
};

struct FunctionCFG {
    std::string func_name;
    std::vector<BasicBlock> blocks;
};

FunctionCFG buildFunctionCFG(const TACFunction& fn);
void flattenCFG(const FunctionCFG& cfg, TACFunction& out_fn);

std::vector<FunctionCFG> buildProgramCFG(const TACProgram& prog);
std::string cfgToText(const std::vector<FunctionCFG>& cfgs);
std::string cfgToJson(const std::vector<FunctionCFG>& cfgs);

}  // namespace prismcc
