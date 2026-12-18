#!/usr/bin/env python3
"""
PrismCC++ Automated Project Report Pack Generator
Generates formatted Markdown and TXT artifacts for all 8 CS424 Project Report sections.
Compatible with Python 3.6+.
"""

import json
import os
import subprocess
import sys

# Repository and output paths anchored to the project root.
ROOT_DIR = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PRISMCC = os.path.join(ROOT_DIR, "prismcc")
TEAM_JSON = os.path.join(ROOT_DIR, "config", "team.json")
OUT_DIR = os.path.join(ROOT_DIR, "report_pack")


def run_cmd(cmd):
    """Run a command from ROOT_DIR with a 20s timeout and return (rc, stdout, stderr)."""
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        universal_newlines=True,
        cwd=ROOT_DIR,
    )
    out, err = proc.communicate(timeout=20)
    return proc.returncode, out, err


def write_txt(filename, content):
    """Write UTF-8 text content into OUT_DIR/filename and return its full path."""
    path = os.path.join(OUT_DIR, filename)
    with open(path, "w", encoding="utf-8") as f:
        f.write(content)
    return path


def main():
    """Compile sample programs and write per-section TXT files plus the combined Markdown report."""
    if not os.path.isfile(PRISMCC):
        sys.stderr.write("Error: prismcc binary not found. Run 'make' first.\n")
        sys.exit(1)

    if not os.path.isdir(OUT_DIR):
        os.makedirs(OUT_DIR)

    with open(TEAM_JSON, "r", encoding="utf-8") as f:
        team = json.load(f)

    # 1. Group Members
    sec1_lines = ["=== SECTION 1: GROUP MEMBERS ==="]
    for idx, m in enumerate(team.get("group_members", []), 1):
        sec1_lines.append("%d. %s (%s) — %s" % (idx, m.get("name", ""), m.get("reg_no", ""), m.get("role", "")))
    sec1 = "\n".join(sec1_lines) + "\n"
    write_txt("01_group_members.txt", sec1)

    # 2. Compiler Name & Overview
    sec2 = (
        "=== SECTION 2: COMPILER NAME & OVERVIEW ===\n"
        "Compiler Name       : %s (v%s)\n"
        "Course              : %s\n"
        "Implementation      : %s\n"
        "Target Architecture : %s\n"
        "Phases Implemented  : Lexer -> LALR(1) Parser -> Semantic Analyzer -> TAC IR -> 5-Pass CFG Optimizer -> x86-64 Codegen\n"
    ) % (
        team.get("compiler_name", "PrismCC++"),
        team.get("version", "1.0.0"),
        team.get("course", ""),
        team.get("implementation_language", ""),
        team.get("target_architecture", ""),
    )
    write_txt("02_compiler_name.txt", sec2)

    # Compile examples and collect phase dumps
    ex1 = os.path.join(ROOT_DIR, "examples", "01_oop_student_grading.cpp")
    ex2 = os.path.join(ROOT_DIR, "examples", "02_struct_matrix_ops.cpp")
    ex3 = os.path.join(ROOT_DIR, "examples", "03_recursive_bank_ledger.cpp")
    ex4 = os.path.join(ROOT_DIR, "examples", "04_semantic_error_demo.cpp")

    dump1 = os.path.join(OUT_DIR, "ex1_dumps")
    dump2 = os.path.join(OUT_DIR, "ex2_dumps")
    dump3 = os.path.join(OUT_DIR, "ex3_dumps")

    run_cmd([PRISMCC, ex1, "--out-dir", dump1])
    run_cmd([PRISMCC, ex2, "--out-dir", dump2])
    run_cmd([PRISMCC, ex3, "--out-dir", dump3])

    # Run valid examples natively for execution output; capture stderr for the error demo.
    _, run1_out, _ = run_cmd([PRISMCC, ex1, "--run"])
    _, run2_out, _ = run_cmd([PRISMCC, ex2, "--run"])
    _, run3_out, _ = run_cmd([PRISMCC, ex3, "--run"])
    _, _, err4_out = run_cmd([PRISMCC, ex4])

    def read_dump(folder, fname):
        """Read a compiler phase-dump file if present, returning empty string otherwise."""
        p = os.path.join(folder, fname)
        if os.path.isfile(p):
            with open(p, "r", encoding="utf-8") as f:
                return f.read()
        return ""

    # 3. Lexer Sample & Output
    tok_ex1 = read_dump(dump1, "01_tokens.txt")
    sec3 = "=== SECTION 3: LEXICAL ANALYZER SAMPLE (01_oop_student_grading.cpp) ===\n" + tok_ex1
    write_txt("03_lexer_sample.txt", sec3)

    # 4. Parser Sample & Output
    ast_ex1 = read_dump(dump1, "02_ast.txt")
    sem_ex1 = read_dump(dump1, "03_semantic.txt")
    sec4 = (
        "=== SECTION 4: SYNTAX & SEMANTIC ANALYZER SAMPLES (01_oop_student_grading.cpp) ===\n"
        + ast_ex1 + "\n" + sem_ex1 + "\n"
        + "=== SEMANTIC ERROR DIAGNOSTICS SAMPLE (04_semantic_error_demo.cpp) ===\n"
        + err4_out + "\n"
    )
    write_txt("04_parser_semantic_sample.txt", sec4)

    # 5. Intermediate Code Generation Sample
    tac_raw_ex2 = read_dump(dump2, "04_tac_raw.txt")
    sec5 = "=== SECTION 5: INTERMEDIATE CODE GENERATION (TAC) SAMPLE (02_struct_matrix_ops.cpp) ===\n" + tac_raw_ex2
    write_txt("05_ir_tac_sample.txt", sec5)

    # 6. Code Optimization Sample
    opt_rep_ex2 = read_dump(dump2, "05_opt_report.txt")
    tac_opt_ex2 = read_dump(dump2, "05_tac_opt.txt")
    cfg_ex2 = read_dump(dump2, "05_cfg.txt")
    sec6 = (
        "=== SECTION 6: CODE OPTIMIZATION SAMPLE (02_struct_matrix_ops.cpp) ===\n"
        + opt_rep_ex2 + "\n" + tac_opt_ex2 + "\n" + cfg_ex2
    )
    write_txt("06_optimization_sample.txt", sec6)

    # 7. Machine Code Generation Sample
    asm_ex3 = read_dump(dump3, "06_asm.s")
    sec7 = (
        "=== SECTION 7: MACHINE CODE GENERATION (x86-64 ASSEMBLY) & EXECUTION ===\n"
        "--- Execution Output: 01_oop_student_grading.cpp ---\n" + run1_out + "\n"
        "--- Execution Output: 02_struct_matrix_ops.cpp ---\n" + run2_out + "\n"
        "--- Execution Output: 03_recursive_bank_ledger.cpp ---\n" + run3_out + "\n"
        "--- Generated x86-64 Intel-Syntax Assembly (03_recursive_bank_ledger.cpp) ---\n" + asm_ex3
    )
    write_txt("07_codegen_sample.txt", sec7)

    # 8. Compiler Interface
    _, help_out, _ = run_cmd([PRISMCC, "--help"])
    sec8 = (
        "=== SECTION 8: COMPILER CONSTRUCTION INTERFACE ===\n"
        "1. Command-Line Driver (./prismcc):\n"
        + help_out + "\n"
        "2. Interactive Web Visualizer Workbench (ui/server.py + ui/index.html):\n"
        "   Launch with: make ui (or python3 ui/server.py)\n"
        "   Open browser at: http://127.0.0.1:8424\n"
        "   Features: Live C++ editor, Stdin/Native Terminal, Token filter table, Interactive AST,\n"
        "             Cactus-Stack Symbol Table & Memory Layout cards, Raw vs Optimized TAC diff,\n"
        "             SVG Control Flow Graph (CFG), Optimizer telemetry, and x86-64 Assembly viewer.\n"
    )
    write_txt("08_interface.txt", sec8)

    # Combined Markdown Report Pack (uses truncated excerpts for large token/AST/asm dumps)
    with open(ex1, "r", encoding="utf-8") as f: ex1_src = f.read()
    with open(ex2, "r", encoding="utf-8") as f: ex2_src = f.read()
    with open(ex3, "r", encoding="utf-8") as f: ex3_src = f.read()

    md = []
    md.append("# PrismCC++ — CS424 Compiler Construction Term Project & OEL Report Pack\n")
    md.append("## 1. Group Members\n")
    md.append("| # | Name | Reg No | Role |")
    md.append("|---|------|--------|------|")
    for idx, m in enumerate(team.get("group_members", []), 1):
        md.append("| %d | %s | %s | %s |" % (idx, m.get("name", ""), m.get("reg_no", ""), m.get("role", "")))
    md.append("\n## 2. Compiler Name & Architecture\n")
    md.append("- **Compiler Name**: `PrismCC++` (v%s)" % team.get("version", "1.0.0"))
    md.append("- **Implementation**: C++17, Flex, Bison (0 shift/reduce, 0 reduce/reduce conflicts)")
    md.append("- **Target**: Native x86-64 Linux Assembly (Intel syntax, System V AMD64 ABI) linked with `gcc -no-pie`")
    md.append("- **Supported Features**: `int`, `float`, `bool`, `char`, `void`, `const`, 1D/2D arrays, `struct`, `class` (`public`/`private`, constructors, methods, implicit `this`), recursion, `if`/`else`, `while`, `do-while`, `for`, `break`/`continue`, `cout`/`cin`.\n")

    md.append("## 3. Sample Examples & Outputs for Lexer\n")
    md.append("### Input Source (`examples/01_oop_student_grading.cpp`)\n```cpp\n" + ex1_src + "```\n")
    md.append("### Lexer Token Stream (Excerpt)\n```text\n" + "\n".join(tok_ex1.splitlines()[:45]) + "\n...\n```\n")

    md.append("## 4. Sample Examples & Outputs for Parser & Semantic Analyzer\n")
    md.append("### Abstract Syntax Tree (`examples/01_oop_student_grading.cpp`)\n```text\n" + "\n".join(ast_ex1.splitlines()[:55]) + "\n...\n```\n")
    md.append("### Symbol Table & Class Memory Layout\n```text\n" + sem_ex1 + "```\n")
    md.append("### Intentional Semantic Error Diagnostics (`examples/04_semantic_error_demo.cpp`)\n```text\n" + err4_out + "```\n")

    md.append("## 5. Sample Examples for Intermediate Code Generation (TAC)\n")
    md.append("### Input Source (`examples/02_struct_matrix_ops.cpp`)\n```cpp\n" + ex2_src + "```\n")
    md.append("### Unoptimized Three-Address Code (TAC)\n```text\n" + tac_raw_ex2 + "```\n")

    md.append("## 6. Sample Examples of Code Optimization\n")
    md.append("### Optimizer Telemetry & Transformation Log (`examples/02_struct_matrix_ops.cpp`)\n```text\n" + opt_rep_ex2 + "```\n")
    md.append("### Optimized TAC IR\n```text\n" + tac_opt_ex2 + "```\n")

    md.append("## 7. Sample Examples of Machine Code Generation (x86-64 Assembly)\n")
    md.append("### Native Binary Execution Outputs\n")
    md.append("**01_oop_student_grading.cpp**:\n```text\n" + run1_out + "```\n")
    md.append("**02_struct_matrix_ops.cpp**:\n```text\n" + run2_out + "```\n")
    md.append("**03_recursive_bank_ledger.cpp**:\n```text\n" + run3_out + "```\n")
    md.append("### Input Source (`examples/03_recursive_bank_ledger.cpp`)\n```cpp\n" + ex3_src + "```\n")
    md.append("### Generated x86-64 Assembly (`03_recursive_bank_ledger.cpp`)\n```asm\n" + "\n".join(asm_ex3.splitlines()[:120]) + "\n...\n```\n")

    md.append("## 8. Interface of Compiler Construction\n")
    md.append("### CLI Interface\n```text\n" + help_out + "```\n")
    md.append("### Web Visualizer Dashboard\nRun `make ui` (or `python3 ui/server.py`) and visit `http://127.0.0.1:8424` for the interactive Compiler Workbench.\n")

    write_txt("PrismCCpp_Report_Pack.md", "\n".join(md))
    print("Report pack generated successfully in: %s" % OUT_DIR)


if __name__ == "__main__":
    main()
