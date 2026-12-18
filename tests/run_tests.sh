#!/usr/bin/env bash
set -euo pipefail

# PrismCC++ end-to-end test suite (invoked via `make test`).
# Requires a built ./prismcc binary, build/parser.output, and python3.

# Run from the repository root regardless of the caller's working directory.
ROOT_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT_DIR"

PASS=0
FAIL=0

# Record and print a passing test assertion.
pass() {
    echo "[PASS] $1"
    PASS=$((PASS + 1))
}

# Record and print a failing test assertion (does not abort remaining tests).
fail() {
    echo "[FAIL] $1"
    FAIL=$((FAIL + 1))
}

echo "============================================================"
echo "  PrismCC++ End-to-End Automated Test Suite"
echo "============================================================"

# 1. Verify Bison generated 0 conflicts
if [ -f build/parser.output ]; then
    if grep -qiE "shift/reduce|reduce/reduce|conflict" build/parser.output; then
        fail "Bison grammar reported conflicts in build/parser.output"
    else
        pass "Bison LALR(1) grammar has 0 shift/reduce and 0 reduce/reduce conflicts"
    fi
else
    fail "build/parser.output missing"
fi

# 2. Verify Examples 01, 02, 03 compile and execute identically at -O1 and -O0
for ex in examples/01_oop_student_grading.cpp examples/02_struct_matrix_ops.cpp examples/03_recursive_bank_ledger.cpp; do
    name="$(basename "$ex")"
    out_o1="$(./prismcc "$ex" -O1 --run)"
    out_o0="$(./prismcc "$ex" -O0 --run)"
    if [ "$out_o1" = "$out_o0" ] && [ -n "$out_o1" ]; then
        pass "$name: native x86-64 execution matches between -O1 and -O0"
    else
        fail "$name: -O1 vs -O0 mismatch"
    fi
done

# 3. Verify optimization reduction > 0% on 02_struct_matrix_ops.cpp
opt_report="$(./prismcc examples/02_struct_matrix_ops.cpp --dump-opt)"
if echo "$opt_report" | grep -q "Constant Folding" && echo "$opt_report" | grep -q "Strength Reduction"; then
    pass "Optimizer fired Constant Folding & Strength Reduction on 02_struct_matrix_ops.cpp"
else
    fail "Optimizer missed expected passes on 02_struct_matrix_ops.cpp"
fi

# Extract the numeric percentage from "Reduction: X%" and compare as float via awk.
pct="$(echo "$opt_report" | awk -F: '/^Reduction/{gsub(/[% ]/, "", $2); print $2}')"
if awk "BEGIN{exit !($pct > 0)}"; then
    pass "Optimizer achieved positive IR reduction (${pct}%)"
else
    fail "Optimizer reduction was not positive (${pct}%)"
fi

# 4. Verify semantic error detection on 04_semantic_error_demo.cpp
# Temporarily disable errexit because prismcc is expected to return non-zero here.
set +e
err_out="$(./prismcc examples/04_semantic_error_demo.cpp 2>&1)"
err_rc=$?
set -e
if [ $err_rc -ne 0 ] && \
   echo "$err_out" | grep -q "Cannot assign to 'const'" && \
   echo "$err_out" | grep -q "Cannot access private member 'secretPin'" && \
   echo "$err_out" | grep -q "Cannot call private method 'resetPin'" && \
   echo "$err_out" | grep -q "Type mismatch" && \
   echo "$err_out" | grep -q "Undeclared identifier 'unknownVar'" && \
   echo "$err_out" | grep -q "'break' statement not within a loop"; then
    pass "04_semantic_error_demo.cpp caught all 6 intentional semantic errors"
else
    fail "04_semantic_error_demo.cpp missing expected diagnostics"
fi

# 5. Edge case: Float widening, float comparisons, unary float neg
cat << 'EOF' > /tmp/prism_test_float.cpp
float compute(int a, float b) {
    float x = a + b;
    float neg = -x;
    if (x > 5.0 && neg < 0.0) {
        return x * 2.0;
    }
    return 0.0;
}
int main() {
    float r = compute(3, 4.5);
    cout << r << " " << (3.5 <= 3.5) << " " << (2.5 != 3.5) << endl;
    return 0;
}
EOF
flt_out="$(./prismcc /tmp/prism_test_float.cpp --run)"
if [ "$flt_out" = "15 1 1" ]; then
    pass "Float arithmetic, widening, negation & ucomisd comparisons"
else
    fail "Float test failed (got: '$flt_out')"
fi

# 6. Edge case: Short-circuit && and ||
cat << 'EOF' > /tmp/prism_test_sc.cpp
int sideEffectCount = 0;
bool bump() {
    sideEffectCount++;
    return true;
}
int main() {
    bool a = false && bump();
    bool b = true || bump();
    cout << a << " " << b << " " << sideEffectCount << endl;
    return 0;
}
EOF
sc_out="$(./prismcc /tmp/prism_test_sc.cpp --run)"
if [ "$sc_out" = "0 1 0" ]; then
    pass "Short-circuit && and || prevent RHS side effects"
else
    fail "Short-circuit test failed (got: '$sc_out')"
fi

# 7. Edge case: break, continue, shadowing, >6 int args & >8 float args (SysV ABI stack spill)
cat << 'EOF' > /tmp/prism_test_abi.cpp
int sum8(int a, int b, int c, int d, int e, int f, int g, int h) {
    return a + b + c + d + e + f + g + h;
}
float sum10f(float f1, float f2, float f3, float f4, float f5,
             float f6, float f7, float f8, float f9, float f10) {
    return f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8 + f9 + f10;
}
int main() {
    int x = 10;
    {
        int x = 99;
        cout << x << " ";
    }
    int total = 0;
    for (int i = 0; i < 10; i++) {
        if (i % 2 == 0) continue;
        if (i > 7) break;
        total += i;
    }
    cout << x << " " << total << " "
         << sum8(1, 2, 3, 4, 5, 6, 7, 8) << " "
         << sum10f(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0) << endl;
    return 0;
}
EOF
abi_out="$(./prismcc /tmp/prism_test_abi.cpp --run)"
if [ "$abi_out" = "99 10 16 36 55" ]; then
    pass "Shadowing, break/continue, and SysV ABI >6 int / >8 float stack-spilled args"
else
    fail "SysV ABI / control-flow test failed (got: '$abi_out')"
fi

# 8. Edge case: cin >> stdin input
cat << 'EOF' > /tmp/prism_test_cin.cpp
int main() {
    int a;
    float b;
    cin >> a >> b;
    cout << (a * 2) << " " << (b + 1.5) << endl;
    return 0;
}
EOF
# Compile to a standalone binary so stdin can be piped directly into it.
./prismcc /tmp/prism_test_cin.cpp --bin /tmp/prism_test_cin_bin
cin_out="$(printf "21 4.5\n" | /tmp/prism_test_cin_bin)"
if [ "$cin_out" = "42 6" ]; then
    pass "cin >> interactive integer and float input"
else
    fail "cin >> test failed (got: '$cin_out')"
fi

# 9. Edge case: JSON mode + Lexer & Syntax error recovery
cat << 'EOF' > /tmp/prism_test_err.cpp
int main() {
    int x = @;
    return 0;
}
EOF
# Allow non-zero exit from prismcc and verify the JSON payload reports diagnostics.
set +e
json_err="$(./prismcc /tmp/prism_test_err.cpp --json 2>/dev/null)"
set -e
if echo "$json_err" | python3 -c "import sys,json; d=json.load(sys.stdin); assert d['success']==False and len(d['diagnostics'])>=1"; then
    pass "JSON mode reports structured diagnostics on lexical/syntax error"
else
    fail "JSON error reporting failed"
fi

# 10. Report pack generation
python3 scripts/generate_report_pack.py >/dev/null
if [ -f report_pack/PrismCCpp_Report_Pack.md ] && [ -f report_pack/06_optimization_sample.txt ]; then
    pass "Automated 8-section CS424 report pack generated"
else
    fail "Report pack generation failed"
fi

# Remove temporary test programs and compiled binary before printing summary.
rm -f /tmp/prism_test_*.cpp /tmp/prism_test_cin_bin

echo "============================================================"
echo "  Test Summary: $PASS passed, $FAIL failed"
echo "============================================================"
# Exit non-zero if any test failed.
[ $FAIL -eq 0 ]
