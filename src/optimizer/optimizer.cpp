// Phase 5 (CFG Construction & 5-Pass Fixpoint Optimizer) — PrismCC++
// Implements the 5-iteration intraprocedural fixpoint optimizer:
//   Pass 1: Constant Folding
//   Pass 2: Constant & Copy Propagation
//   Pass 3: Algebraic Simplification & Strength Reduction
//   Pass 4: Local Common Subexpression Elimination (CSE)
//   Pass 5: Dead Code & Unreachable Block Removal (BFS + backward liveness)
// Also handles alias-safe invalidation and text/JSON telemetry output.

#include "optimizer/optimizer.hpp"
#include "common/json_writer.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <queue>
#include <sstream>
#include <unordered_map>

namespace prismcc {

namespace {

// Parses an optional-sign base-10 integer literal, storing its value in `out`.
bool isIntLiteral(const std::string& s, long long* out = nullptr) {
    if (s.empty()) return false;
    size_t idx = 0;
    if (s[0] == '-' || s[0] == '+') {
        if (s.size() == 1) return false;
        idx = 1;
    }
    for (; idx < s.size(); ++idx) {
        if (!std::isdigit(static_cast<unsigned char>(s[idx]))) return false;
    }
    if (out) *out = std::strtoll(s.c_str(), nullptr, 10);
    return true;
}

// Parses a floating-point literal (requires `.`, `e`, or `E` so plain integers
// are not misclassified as floats).
bool isFloatLiteral(const std::string& s, double* out = nullptr) {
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

// Accepts either an integer or floating-point literal, returning it as double.
bool isNumericLiteral(const std::string& s, double* out = nullptr) {
    long long iv = 0;
    if (isIntLiteral(s, &iv)) {
        if (out) *out = static_cast<double>(iv);
        return true;
    }
    return isFloatLiteral(s, out);
}

// Returns true if `s` names a variable/temporary (excludes `@` string/symbol
// literals and numeric constants).
bool isVariableOperand(const std::string& s) {
    if (s.empty()) return false;
    if (s[0] == '@') return false;
    if (isIntLiteral(s) || isFloatLiteral(s)) return false;
    return true;
}

// Formats a folded double with a guaranteed decimal/exponent marker so later
// passes continue to recognize it as a float literal; clamps NaN/Inf to "0.0".
std::string formatOptFloat(double v) {
    if (std::isnan(v) || std::isinf(v)) return "0.0";
    std::ostringstream oss;
    oss << std::setprecision(15) << v;
    std::string s = oss.str();
    if (s.find('.') == std::string::npos && s.find('e') == std::string::npos &&
        s.find('E') == std::string::npos) {
        s += ".0";
    }
    return s;
}

// Returns true when `n` is a power of two in (1, 2^30], writing its exponent
// `k` to `out_shift` for strength reduction (`x * 2^k -> x << k`).
bool isPowerOfTwo(long long n, int* out_shift) {
    if (n <= 1 || n > (1LL << 30)) return false;
    if ((n & (n - 1)) != 0) return false;
    int k = 0;
    while ((1LL << k) < n) ++k;
    if (out_shift) *out_shift = k;
    return true;
}

// Returns true for value-producing ops that are safe to drop in dead-store
// elimination when their destination is unused (excludes calls, stores, I/O).
bool isPureDefOp(TACOp op) {
    switch (op) {
        case TACOp::ASSIGN:
        case TACOp::ADD:
        case TACOp::SUB:
        case TACOp::MUL:
        case TACOp::DIV:
        case TACOp::MOD:
        case TACOp::SHL:
        case TACOp::NEG:
        case TACOp::NOT:
        case TACOp::I2F:
        case TACOp::F2I:
        case TACOp::EQ:
        case TACOp::NEQ:
        case TACOp::LT:
        case TACOp::LE:
        case TACOp::GT:
        case TACOp::GE:
        case TACOp::ADDR_OF:
        case TACOp::LOAD_MEM:
            return true;
        default:
            return false;
    }
}

// Scans `fn` for variables whose address is taken via `ADDR_OF`. These may be
// mutated or read through pointers and therefore require conservative handling.
std::unordered_set<std::string> collectAddrTakenVars(const TACFunction& fn) {
    std::unordered_set<std::string> s;
    for (const auto& ins : fn.instrs) {
        if (ins.op == TACOp::ADDR_OF && isVariableOperand(ins.src1)) {
            s.insert(ins.src1);
        }
    }
    return s;
}

}  // namespace

// Records a single IR rewrite in the transformation log and pass counter map.
void Optimizer::recordTransform(int iter, const std::string& pass, const std::string& func,
                                const std::string& bb, const std::string& before, const std::string& after) {
    OptLogEntry entry;
    entry.iteration = iter;
    entry.pass_name = pass;
    entry.func_name = func;
    entry.block_id = bb;
    entry.before_instr = before;
    entry.after_instr = after;
    log_.push_back(std::move(entry));
    metrics_.pass_counts[pass]++;
}

// Drives the 5-pass fixpoint optimizer over every function in `input` (capped
// at 5 iterations per function, stopping early once an iteration makes no
// changes). Recomputes `addr_taken` each round in case `ADDR_OF` was pruned.
TACProgram Optimizer::optimize(const TACProgram& input, bool enabled) {
    log_.clear();
    metrics_ = OptMetrics();
    global_vars_.clear();
    for (const auto& g : input.globals) {
        global_vars_.insert(g.name);
    }

    cfgs_before_ = buildProgramCFG(input);
    metrics_.instrs_before = input.totalInstructions();
    for (const auto& cfg : cfgs_before_) {
        metrics_.blocks_before += cfg.blocks.size();
    }

    TACProgram out = input;
    if (!enabled) {
        cfgs_after_ = cfgs_before_;
        metrics_.instrs_after = metrics_.instrs_before;
        metrics_.blocks_after = metrics_.blocks_before;
        metrics_.reduction_pct = 0.0;
        return out;
    }

    for (auto& fn : out.functions) {
        std::unordered_set<std::string> addr_taken = collectAddrTakenVars(fn);
        for (int iter = 1; iter <= 5; ++iter) {
            bool changed = false;
            // Use bitwise OR (`|=`) rather than `||` so all 5 passes execute
            // every iteration instead of short-circuiting after the first change.
            changed |= passConstantFolding(fn, iter);
            changed |= passConstantAndCopyProp(fn, iter, addr_taken);
            changed |= passAlgebraicAndStrength(fn, iter);
            changed |= passLocalCSE(fn, iter, addr_taken);
            changed |= passDeadCodeAndUnreachable(fn, iter, addr_taken);
            addr_taken = collectAddrTakenVars(fn);
            if (!changed) break;
        }
    }

    cfgs_after_ = buildProgramCFG(out);
    metrics_.instrs_after = out.totalInstructions();
    for (const auto& cfg : cfgs_after_) {
        metrics_.blocks_after += cfg.blocks.size();
    }
    if (metrics_.instrs_before > 0) {
        double diff = static_cast<double>(metrics_.instrs_before) - static_cast<double>(metrics_.instrs_after);
        metrics_.reduction_pct = (diff / static_cast<double>(metrics_.instrs_before)) * 100.0;
    }
    return out;
}

// Pass 1 — Constant Folding.
// Evaluates compile-time constant integer and float operations (binary, unary,
// `I2F`) into `ASSIGN`, and folds constant `IF_FALSE`/`IF_TRUE` branches into
// unconditional `GOTO` or `NOP` (later stripped by Pass 5).
bool Optimizer::passConstantFolding(TACFunction& fn, int iter) {
    bool changed = false;
    FunctionCFG cfg = buildFunctionCFG(fn);
    const std::string pass = "Constant Folding";

    for (auto& bb : cfg.blocks) {
        for (auto& ins : bb.instrs) {
            std::string before = ins.toString();

            if (!ins.is_float) {
                long long a = 0, b = 0;
                if (isIntLiteral(ins.src1, &a) && isIntLiteral(ins.src2, &b)) {
                    bool folded = true;
                    long long res = 0;
                    switch (ins.op) {
                        case TACOp::ADD: res = a + b; break;
                        case TACOp::SUB: res = a - b; break;
                        case TACOp::MUL: res = a * b; break;
                        // Guard against div/mod by zero and out-of-range shifts.
                        case TACOp::DIV: if (b != 0) res = a / b; else folded = false; break;
                        case TACOp::MOD: if (b != 0) res = a % b; else folded = false; break;
                        case TACOp::SHL: if (b >= 0 && b < 63) res = (a << b); else folded = false; break;
                        case TACOp::EQ:  res = (a == b) ? 1 : 0; break;
                        case TACOp::NEQ: res = (a != b) ? 1 : 0; break;
                        case TACOp::LT:  res = (a < b)  ? 1 : 0; break;
                        case TACOp::LE:  res = (a <= b) ? 1 : 0; break;
                        case TACOp::GT:  res = (a > b)  ? 1 : 0; break;
                        case TACOp::GE:  res = (a >= b) ? 1 : 0; break;
                        default: folded = false; break;
                    }
                    if (folded) {
                        ins.op = TACOp::ASSIGN;
                        ins.src1 = std::to_string(res);
                        ins.src2.clear();
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                }
                if (isIntLiteral(ins.src1, &a)) {
                    if (ins.op == TACOp::NEG) {
                        ins.op = TACOp::ASSIGN;
                        ins.src1 = std::to_string(-a);
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                    if (ins.op == TACOp::NOT) {
                        ins.op = TACOp::ASSIGN;
                        ins.src1 = std::to_string(a == 0 ? 1 : 0);
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                    if (ins.op == TACOp::IF_FALSE) {
                        if (a == 0) {
                            ins.op = TACOp::GOTO;
                            ins.src1.clear();
                        } else {
                            ins.op = TACOp::NOP;
                            ins.dst.clear();
                            ins.src1.clear();
                        }
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                    if (ins.op == TACOp::IF_TRUE) {
                        if (a != 0) {
                            ins.op = TACOp::GOTO;
                            ins.src1.clear();
                        } else {
                            ins.op = TACOp::NOP;
                            ins.dst.clear();
                            ins.src1.clear();
                        }
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                }
            } else {
                double da = 0.0, db = 0.0;
                if (isNumericLiteral(ins.src1, &da) && isNumericLiteral(ins.src2, &db)) {
                    bool folded = true;
                    bool bool_res = false;
                    long long ires = 0;
                    double dres = 0.0;
                    switch (ins.op) {
                        case TACOp::ADD: dres = da + db; break;
                        case TACOp::SUB: dres = da - db; break;
                        case TACOp::MUL: dres = da * db; break;
                        case TACOp::DIV: if (db != 0.0) dres = da / db; else folded = false; break;
                        case TACOp::EQ:  bool_res = true; ires = (da == db) ? 1 : 0; break;
                        case TACOp::NEQ: bool_res = true; ires = (da != db) ? 1 : 0; break;
                        case TACOp::LT:  bool_res = true; ires = (da < db)  ? 1 : 0; break;
                        case TACOp::LE:  bool_res = true; ires = (da <= db) ? 1 : 0; break;
                        case TACOp::GT:  bool_res = true; ires = (da > db)  ? 1 : 0; break;
                        case TACOp::GE:  bool_res = true; ires = (da >= db) ? 1 : 0; break;
                        default: folded = false; break;
                    }
                    if (folded) {
                        ins.op = TACOp::ASSIGN;
                        if (bool_res) {
                            // Float comparisons produce an integer boolean (0/1).
                            ins.src1 = std::to_string(ires);
                            ins.is_float = false;
                        } else {
                            ins.src1 = formatOptFloat(dres);
                            ins.is_float = true;
                        }
                        ins.src2.clear();
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                }
                if (isNumericLiteral(ins.src1, &da)) {
                    if (ins.op == TACOp::NEG) {
                        ins.op = TACOp::ASSIGN;
                        ins.src1 = formatOptFloat(-da);
                        ins.is_float = true;
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                    if (ins.op == TACOp::I2F) {
                        ins.op = TACOp::ASSIGN;
                        ins.src1 = formatOptFloat(da);
                        ins.is_float = true;
                        recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                        changed = true;
                        continue;
                    }
                }
            }
            // Handle `I2F` even when `is_float` was left unset on the instruction.
            if (ins.op == TACOp::I2F) {
                long long a = 0;
                if (isIntLiteral(ins.src1, &a)) {
                    ins.op = TACOp::ASSIGN;
                    ins.src1 = formatOptFloat(static_cast<double>(a));
                    ins.is_float = true;
                    recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                    changed = true;
                }
            }
        }
    }

    flattenCFG(cfg, fn);
    return changed;
}

// Pass 2 — Constant & Copy Propagation (block-local).
// Tracks known constant literals (`const_map`) and variable aliases (`copy_map`)
// within each basic block, preserving int/float compatibility and conservatively
// invalidating `addr_taken` and `global_vars_` across `STORE_MEM`, `CALL`, and
// `READ_*` instructions.
bool Optimizer::passConstantAndCopyProp(TACFunction& fn, int iter,
                                        const std::unordered_set<std::string>& addr_taken) {
    bool changed = false;
    FunctionCFG cfg = buildFunctionCFG(fn);
    const std::string pass = "Constant & Copy Propagation";

    for (auto& bb : cfg.blocks) {
        std::unordered_map<std::string, std::string> const_map;
        std::unordered_map<std::string, std::string> copy_map;

        // Drops `v`'s own binding plus any copy entry whose RHS referenced `v`.
        auto invalidateVar = [&](const std::string& v) {
            const_map.erase(v);
            copy_map.erase(v);
            for (auto it = copy_map.begin(); it != copy_map.end();) {
                if (it->second == v) it = copy_map.erase(it);
                else ++it;
            }
        };

        // Conservatively kills all variables reachable via pointers or globals.
        auto invalidateAliased = [&]() {
            for (const auto& v : addr_taken) invalidateVar(v);
            for (const auto& g : global_vars_) invalidateVar(g);
        };

        auto resolve = [&](const std::string& op) -> std::string {
            if (!isVariableOperand(op)) return op;
            auto cit = const_map.find(op);
            if (cit != const_map.end()) return cit->second;
            auto vit = copy_map.find(op);
            if (vit != copy_map.end()) return vit->second;
            return op;
        };

        for (auto& ins : bb.instrs) {
            if (ins.op == TACOp::LABEL || ins.op == TACOp::GOTO || ins.op == TACOp::NOP) {
                continue;
            }
            std::string before = ins.toString();
            bool modified = false;

            // Propagate read operands (never rewrite ADDR_OF src1 or CALL callee)
            if (ins.op != TACOp::ADDR_OF && ins.op != TACOp::CALL &&
                ins.op != TACOp::PRINT_STR && ins.op != TACOp::PRINT_NL &&
                ins.op != TACOp::READ_INT && ins.op != TACOp::READ_FLOAT &&
                ins.op != TACOp::READ_CHAR) {
                std::string r1 = resolve(ins.src1);
                if (r1 != ins.src1) {
                    ins.src1 = r1;
                    modified = true;
                }
            }
            if (!ins.src2.empty()) {
                std::string r2 = resolve(ins.src2);
                if (r2 != ins.src2) {
                    ins.src2 = r2;
                    modified = true;
                }
            }
            if (ins.op == TACOp::STORE_MEM) {
                // For `STORE_MEM`, `dst` is the target address operand (a read).
                std::string rd = resolve(ins.dst);
                if (rd != ins.dst) {
                    ins.dst = rd;
                    modified = true;
                }
            }

            if (modified) {
                recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                changed = true;
            }

            // Update propagation maps for definitions & side effects
            if (ins.op == TACOp::STORE_MEM || ins.op == TACOp::CALL ||
                ins.op == TACOp::READ_INT || ins.op == TACOp::READ_FLOAT ||
                ins.op == TACOp::READ_CHAR) {
                invalidateAliased();
            }

            if (ins.op == TACOp::ASSIGN && isVariableOperand(ins.dst)) {
                invalidateVar(ins.dst);
                if (isIntLiteral(ins.src1) || isFloatLiteral(ins.src1)) {
                    // Only propagate int literal into int/non-float, float literal into float
                    if (ins.is_float && isFloatLiteral(ins.src1)) {
                        const_map[ins.dst] = ins.src1;
                    } else if (!ins.is_float && isIntLiteral(ins.src1)) {
                        const_map[ins.dst] = ins.src1;
                    }
                } else if (isVariableOperand(ins.src1) && ins.src1 != ins.dst) {
                    // Check type compatibility: don't blindly copy float var to int or vice versa
                    bool dst_f = ins.is_float;
                    bool src_f = false;
                    for (const auto& l : fn.locals) if (l.name == ins.src1) src_f = l.is_float;
                    for (const auto& p : fn.params) if (p.name == ins.src1) src_f = p.is_float;
                    if (dst_f == src_f) {
                        copy_map[ins.dst] = ins.src1;
                    }
                }
            } else if (isPureDefOp(ins.op) || ins.op == TACOp::CALL) {
                if (!ins.dst.empty() && ins.op != TACOp::STORE_MEM) {
                    invalidateVar(ins.dst);
                }
            }
        }
    }

    flattenCFG(cfg, fn);
    return changed;
}

// Pass 3 — Algebraic Simplification & Strength Reduction.
// Rewrites identity/annihilator patterns (e.g., `x + 0 -> x`, `x * 0 -> 0`,
// `x - x -> 0`, `x % 1 -> 0`) and reduces integer multiplies by powers of two
// (`x * 2 -> x + x`, `x * 2^k -> x << k`). Float rules stay conservative,
// omitting `x * 0.0` and `x - x` to avoid NaN / signed-zero discrepancies.
bool Optimizer::passAlgebraicAndStrength(TACFunction& fn, int iter) {
    bool changed = false;
    FunctionCFG cfg = buildFunctionCFG(fn);
    const std::string pass = "Algebraic Simplification & Strength Reduction";

    for (auto& bb : cfg.blocks) {
        for (auto& ins : bb.instrs) {
            std::string before = ins.toString();

            if (!ins.is_float) {
                long long v1 = 0, v2 = 0;
                bool c1 = isIntLiteral(ins.src1, &v1);
                bool c2 = isIntLiteral(ins.src2, &v2);

                if (ins.op == TACOp::ADD) {
                    if (c2 && v2 == 0) {
                        ins.op = TACOp::ASSIGN; ins.src2.clear();
                    } else if (c1 && v1 == 0) {
                        ins.op = TACOp::ASSIGN; ins.src1 = ins.src2; ins.src2.clear();
                    }
                } else if (ins.op == TACOp::SUB) {
                    if (c2 && v2 == 0) {
                        ins.op = TACOp::ASSIGN; ins.src2.clear();
                    } else if (ins.src1 == ins.src2 && !ins.src1.empty()) {
                        ins.op = TACOp::ASSIGN; ins.src1 = "0"; ins.src2.clear();
                    }
                } else if (ins.op == TACOp::MUL) {
                    int shift = 0;
                    if ((c2 && v2 == 0) || (c1 && v1 == 0)) {
                        ins.op = TACOp::ASSIGN; ins.src1 = "0"; ins.src2.clear();
                    } else if (c2 && v2 == 1) {
                        ins.op = TACOp::ASSIGN; ins.src2.clear();
                    } else if (c1 && v1 == 1) {
                        ins.op = TACOp::ASSIGN; ins.src1 = ins.src2; ins.src2.clear();
                    } else if (c2 && v2 == 2) {
                        ins.op = TACOp::ADD; ins.src2 = ins.src1;
                    } else if (c1 && v1 == 2) {
                        ins.op = TACOp::ADD; ins.src1 = ins.src2;
                    } else if (c2 && isPowerOfTwo(v2, &shift)) {
                        ins.op = TACOp::SHL; ins.src2 = std::to_string(shift);
                    } else if (c1 && isPowerOfTwo(v1, &shift)) {
                        ins.op = TACOp::SHL; ins.src1 = ins.src2; ins.src2 = std::to_string(shift);
                    }
                } else if (ins.op == TACOp::DIV) {
                    if (c2 && v2 == 1) {
                        ins.op = TACOp::ASSIGN; ins.src2.clear();
                    }
                } else if (ins.op == TACOp::MOD) {
                    if (c2 && v2 == 1) {
                        ins.op = TACOp::ASSIGN; ins.src1 = "0"; ins.src2.clear();
                    }
                }
            } else {
                double d1 = 0.0, d2 = 0.0;
                bool c1 = isNumericLiteral(ins.src1, &d1);
                bool c2 = isNumericLiteral(ins.src2, &d2);
                if (ins.op == TACOp::ADD) {
                    if (c2 && d2 == 0.0) { ins.op = TACOp::ASSIGN; ins.src2.clear(); }
                    else if (c1 && d1 == 0.0) { ins.op = TACOp::ASSIGN; ins.src1 = ins.src2; ins.src2.clear(); }
                } else if (ins.op == TACOp::SUB) {
                    if (c2 && d2 == 0.0) { ins.op = TACOp::ASSIGN; ins.src2.clear(); }
                } else if (ins.op == TACOp::MUL) {
                    if (c2 && d2 == 1.0) { ins.op = TACOp::ASSIGN; ins.src2.clear(); }
                    else if (c1 && d1 == 1.0) { ins.op = TACOp::ASSIGN; ins.src1 = ins.src2; ins.src2.clear(); }
                } else if (ins.op == TACOp::DIV) {
                    if (c2 && d2 == 1.0) { ins.op = TACOp::ASSIGN; ins.src2.clear(); }
                }
            }

            if (ins.toString() != before) {
                recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                changed = true;
            }
        }
    }

    flattenCFG(cfg, fn);
    return changed;
}

// Pass 4 — Local Common Subexpression Elimination (CSE).
// Maintains a per-block available-expression list keyed by `op|type|s1|s2`,
// sorting operands for commutative ops (`ADD`, `MUL`, `EQ`, `NEQ`) so `a + b`
// and `b + a` share the same key. Conservatively invalidates `addr_taken` and
// `global_vars_` across `STORE_MEM`, `CALL`, and `READ_*`.
bool Optimizer::passLocalCSE(TACFunction& fn, int iter,
                             const std::unordered_set<std::string>& addr_taken) {
    bool changed = false;
    FunctionCFG cfg = buildFunctionCFG(fn);
    const std::string pass = "Common Subexpression Elimination (CSE)";

    auto isCSEEligible = [](TACOp op) {
        switch (op) {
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
            case TACOp::NEG:
            case TACOp::NOT:
            case TACOp::I2F:
            case TACOp::F2I:
                return true;
            default:
                return false;
        }
    };

    auto isCommutative = [](TACOp op) {
        return op == TACOp::ADD || op == TACOp::MUL || op == TACOp::EQ || op == TACOp::NEQ;
    };

    struct ExprEntry {
        std::string key;
        std::string dst_var;
        std::string op1;
        std::string op2;
        bool is_float;
    };

    for (auto& bb : cfg.blocks) {
        std::vector<ExprEntry> avail;

        auto invalidateByVar = [&](const std::string& v) {
            avail.erase(std::remove_if(avail.begin(), avail.end(), [&](const ExprEntry& e) {
                return e.dst_var == v || e.op1 == v || e.op2 == v;
            }), avail.end());
        };

        for (auto& ins : bb.instrs) {
            if (ins.op == TACOp::STORE_MEM || ins.op == TACOp::CALL ||
                ins.op == TACOp::READ_INT || ins.op == TACOp::READ_FLOAT ||
                ins.op == TACOp::READ_CHAR) {
                for (const auto& v : addr_taken) invalidateByVar(v);
                for (const auto& g : global_vars_) invalidateByVar(g);
            }

            if (isCSEEligible(ins.op) && isVariableOperand(ins.dst)) {
                std::string s1 = ins.src1;
                std::string s2 = ins.src2;
                // Canonicalize operand order for commutative operators.
                if (isCommutative(ins.op) && s2 < s1) {
                    std::swap(s1, s2);
                }
                std::string key = tacOpName(ins.op) + "|" + (ins.is_float ? "F" : "I") +
                                  "|" + s1 + "|" + s2;

                std::string found_var;
                for (const auto& e : avail) {
                    if (e.key == key) {
                        found_var = e.dst_var;
                        break;
                    }
                }

                if (!found_var.empty() && found_var != ins.dst) {
                    std::string before = ins.toString();
                    ins.op = TACOp::ASSIGN;
                    ins.src1 = found_var;
                    ins.src2.clear();
                    // Note: for comparison ops, result is int/bool even if ins.is_float was set on inputs
                    if (before.find("[f64]") != std::string::npos &&
                        (tacOpName(ins.op) == "ASSIGN")) {
                        // Determine dst floatness from locals/params
                        bool dst_f = false;
                        for (const auto& l : fn.locals) if (l.name == ins.dst) dst_f = l.is_float;
                        for (const auto& p : fn.params) if (p.name == ins.dst) dst_f = p.is_float;
                        ins.is_float = dst_f;
                    }
                    recordTransform(iter, pass, fn.name, bb.name, before, ins.toString());
                    changed = true;
                    invalidateByVar(ins.dst);
                    continue;
                }

                invalidateByVar(ins.dst);
                // Record new expression only if dst does not alias one of its own inputs
                if (ins.dst != ins.src1 && ins.dst != ins.src2) {
                    avail.push_back({key, ins.dst, ins.src1, ins.src2, ins.is_float});
                }
            } else if (!ins.dst.empty() && ins.op != TACOp::LABEL &&
                       ins.op != TACOp::GOTO && ins.op != TACOp::IF_FALSE &&
                       ins.op != TACOp::IF_TRUE && ins.op != TACOp::STORE_MEM) {
                invalidateByVar(ins.dst);
            }
        }
    }

    flattenCFG(cfg, fn);
    return changed;
}

// Pass 5 — Dead Code & Unreachable Block Removal.
// Runs three cleanup stages:
//   1. Remove `NOP` instructions left behind by earlier passes.
//   2. Prune basic blocks unreachable from `BB0` via BFS.
//   3. Solve backward CFG liveness to a fixpoint:
//        live_out[B] = union_{S in succs(B)} live_in[S]
//        live_in[B]  = use[B] U (live_out[B] - def[B])
//      and remove pure definitions whose destination is dead (preserving writes
//      to `global_vars_` and `addr_taken` variables).
bool Optimizer::passDeadCodeAndUnreachable(TACFunction& fn, int iter,
                                           const std::unordered_set<std::string>& addr_taken) {
    bool changed = false;
    const std::string pass = "Dead Code & Unreachable Block Removal";

    // 1. Remove NOPs left by earlier passes
    for (auto it = fn.instrs.begin(); it != fn.instrs.end();) {
        if (it->op == TACOp::NOP) {
            recordTransform(iter, pass, fn.name, "BB?", "NOP", "<removed>");
            it = fn.instrs.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    // 2. Unreachable Basic Block Removal via BFS from BB0
    {
        FunctionCFG cfg = buildFunctionCFG(fn);
        if (!cfg.blocks.empty()) {
            std::vector<bool> reachable(cfg.blocks.size(), false);
            std::queue<int> q;
            reachable[0] = true;
            q.push(0);
            while (!q.empty()) {
                int u = q.front();
                q.pop();
                for (int v : cfg.blocks[static_cast<size_t>(u)].succs) {
                    if (v >= 0 && static_cast<size_t>(v) < cfg.blocks.size() && !reachable[static_cast<size_t>(v)]) {
                        reachable[static_cast<size_t>(v)] = true;
                        q.push(v);
                    }
                }
            }
            FunctionCFG kept;
            kept.func_name = cfg.func_name;
            for (size_t i = 0; i < cfg.blocks.size(); ++i) {
                if (reachable[i]) {
                    kept.blocks.push_back(cfg.blocks[i]);
                } else {
                    for (const auto& ins : cfg.blocks[i].instrs) {
                        recordTransform(iter, pass, fn.name, cfg.blocks[i].name,
                                        ins.toString(), "<unreachable block pruned>");
                    }
                    changed = true;
                }
            }
            flattenCFG(kept, fn);
        }
    }

    // 3. Liveness-based Dead Store Elimination across CFG
    FunctionCFG cfg = buildFunctionCFG(fn);
    size_t nb = cfg.blocks.size();
    if (nb == 0) return changed;

    auto collectReads = [](const TACInstr& ins) -> std::vector<std::string> {
        std::vector<std::string> reads;
        if (ins.op != TACOp::ADDR_OF && ins.op != TACOp::CALL &&
            ins.op != TACOp::PRINT_STR && ins.op != TACOp::PRINT_NL &&
            ins.op != TACOp::LABEL && ins.op != TACOp::GOTO) {
            if (isVariableOperand(ins.src1)) reads.push_back(ins.src1);
            if (isVariableOperand(ins.src2)) reads.push_back(ins.src2);
        }
        if (ins.op == TACOp::STORE_MEM && isVariableOperand(ins.dst)) {
            reads.push_back(ins.dst);
        }
        return reads;
    };

    auto getDef = [](const TACInstr& ins) -> std::string {
        if (ins.op == TACOp::LABEL || ins.op == TACOp::GOTO ||
            ins.op == TACOp::IF_FALSE || ins.op == TACOp::IF_TRUE ||
            ins.op == TACOp::STORE_MEM || ins.op == TACOp::PARAM ||
            ins.op == TACOp::RETURN || ins.op == TACOp::PRINT_INT ||
            ins.op == TACOp::PRINT_FLOAT || ins.op == TACOp::PRINT_CHAR ||
            ins.op == TACOp::PRINT_STR || ins.op == TACOp::PRINT_NL ||
            ins.op == TACOp::READ_INT || ins.op == TACOp::READ_FLOAT ||
            ins.op == TACOp::READ_CHAR || ins.op == TACOp::NOP) {
            return "";
        }
        return isVariableOperand(ins.dst) ? ins.dst : "";
    };

    // Collect upward-exposed uses (`use`) and defs (`def`) per basic block.
    std::vector<std::unordered_set<std::string>> use(nb), def(nb), live_in(nb), live_out(nb);
    for (size_t b = 0; b < nb; ++b) {
        for (const auto& ins : cfg.blocks[b].instrs) {
            for (const auto& r : collectReads(ins)) {
                if (!def[b].count(r)) use[b].insert(r);
            }
            std::string d = getDef(ins);
            if (!d.empty() && !use[b].count(d)) {
                def[b].insert(d);
            }
        }
    }

    // Iterate backward until `live_in` and `live_out` stabilize for all blocks.
    bool liveness_changed = true;
    while (liveness_changed) {
        liveness_changed = false;
        for (int b = static_cast<int>(nb) - 1; b >= 0; --b) {
            size_t bi = static_cast<size_t>(b);
            std::unordered_set<std::string> new_out;
            for (int succ : cfg.blocks[bi].succs) {
                if (succ >= 0 && static_cast<size_t>(succ) < nb) {
                    const auto& sin = live_in[static_cast<size_t>(succ)];
                    new_out.insert(sin.begin(), sin.end());
                }
            }
            std::unordered_set<std::string> new_in = use[bi];
            for (const auto& v : new_out) {
                if (!def[bi].count(v)) new_in.insert(v);
            }
            if (new_out != live_out[bi] || new_in != live_in[bi]) {
                live_out[bi] = std::move(new_out);
                live_in[bi] = std::move(new_in);
                liveness_changed = true;
            }
        }
    }

    // Walk each block backward from `live_out[b]` to drop dead pure stores.
    for (size_t b = 0; b < nb; ++b) {
        std::unordered_set<std::string> live = live_out[b];
        auto& instrs = cfg.blocks[b].instrs;
        std::vector<bool> keep(instrs.size(), true);

        for (int i = static_cast<int>(instrs.size()) - 1; i >= 0; --i) {
            const TACInstr& ins = instrs[static_cast<size_t>(i)];
            std::string d = getDef(ins);

            bool can_remove = isPureDefOp(ins.op) && !d.empty() && !live.count(d) &&
                              !global_vars_.count(d) && !addr_taken.count(d);
            if (can_remove) {
                keep[static_cast<size_t>(i)] = false;
                recordTransform(iter, pass, fn.name, cfg.blocks[b].name,
                                ins.toString(), "<dead store eliminated>");
                changed = true;
                continue;
            }
            if (!d.empty()) {
                live.erase(d);
            }
            for (const auto& r : collectReads(ins)) {
                live.insert(r);
            }
        }

        std::vector<TACInstr> filtered;
        filtered.reserve(instrs.size());
        for (size_t i = 0; i < instrs.size(); ++i) {
            if (keep[i]) filtered.push_back(std::move(instrs[i]));
        }
        instrs = std::move(filtered);
    }

    flattenCFG(cfg, fn);
    return changed;
}

// Formats aggregate optimization metrics and the per-rewrite log as plain text.
std::string Optimizer::reportText() const {
    std::ostringstream oss;
    oss << "=== OPTIMIZATION TELEMETRY & SUMMARY ===\n";
    oss << "Instructions Before : " << metrics_.instrs_before << "\n";
    oss << "Instructions After  : " << metrics_.instrs_after << "\n";
    oss << "Reduction           : " << std::fixed << std::setprecision(2)
        << metrics_.reduction_pct << "%\n";
    oss << "Basic Blocks        : " << metrics_.blocks_before << " -> "
        << metrics_.blocks_after << "\n\n";

    oss << "Per-Pass Transformation Counts:\n";
    if (metrics_.pass_counts.empty()) {
        oss << "  (no transformations applied)\n";
    } else {
        for (const auto& kv : metrics_.pass_counts) {
            oss << "  - " << std::left << std::setw(46) << kv.first << ": " << kv.second << "\n";
        }
    }

    oss << "\nTransformation Log (" << log_.size() << " entries):\n";
    for (size_t i = 0; i < log_.size(); ++i) {
        const auto& e = log_[i];
        oss << "  [" << std::setw(3) << (i + 1) << "] iter=" << e.iteration
            << " | " << e.func_name << "::" << e.block_id
            << " | " << e.pass_name << "\n"
            << "        before: " << e.before_instr << "\n"
            << "        after : " << e.after_instr << "\n";
    }
    return oss.str();
}

// Serializes `metrics_` and `log_` as a JSON object for external tools/UI.
std::string Optimizer::telemetryToJson() const {
    JsonWriter jw;
    jw.beginObject();
    jw.key("metrics");
    jw.beginObject();
    jw.kv("instrs_before", metrics_.instrs_before);
    jw.kv("instrs_after", metrics_.instrs_after);
    jw.kv("reduction_pct", metrics_.reduction_pct);
    jw.kv("blocks_before", metrics_.blocks_before);
    jw.kv("blocks_after", metrics_.blocks_after);
    jw.key("pass_counts");
    jw.beginObject();
    for (const auto& kv : metrics_.pass_counts) {
        jw.kv(kv.first, kv.second);
    }
    jw.endObject();
    jw.endObject();

    jw.key("log");
    jw.beginArray();
    for (const auto& e : log_) {
        jw.beginObject();
        jw.kv("iteration", e.iteration);
        jw.kv("pass", e.pass_name);
        jw.kv("func", e.func_name);
        jw.kv("block", e.block_id);
        jw.kv("before", e.before_instr);
        jw.kv("after", e.after_instr);
        jw.endObject();
    }
    jw.endArray();
    jw.endObject();
    return jw.str();
}

}  // namespace prismcc
