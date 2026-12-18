// PrismCC++ compiler driver (entry point).
// Parses CLI options, orchestrates the 6-phase pipeline (lexer, parser,
// semantic analyzer, TAC IR generator, CFG optimizer, x86-64 code generator),
// emits text/JSON artifacts, and optionally invokes gcc to assemble/link/run.

#include "codegen/x86_codegen.hpp"
#include "common/diagnostics.hpp"
#include "common/json_writer.hpp"
#include "ir/ir_generator.hpp"
#include "lexer/token.hpp"
#include "optimizer/cfg.hpp"
#include "optimizer/optimizer.hpp"
#include "parser/ast.hpp"
#include "parser/ast_printer.hpp"
#include "semantic/semantic_analyzer.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <sys/stat.h>

// Flex/Bison globals and entry point; yyparse() populates g_ast_root.
extern FILE* yyin;
extern int yyparse();
extern void yyrestart(FILE* input_file);

namespace prismcc {
extern std::unique_ptr<Program> g_ast_root;
}

using namespace prismcc;

// Reads an entire file in binary mode into a string; sets *ok if non-null.
static std::string readFile(const std::string& path, bool* ok) {
    std::ifstream ifs(path.c_str(), std::ios::in | std::ios::binary);
    if (!ifs) {
        if (ok) *ok = false;
        return "";
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ok) *ok = true;
    return oss.str();
}

// Writes content verbatim to path in binary mode; returns true on success.
static bool writeFile(const std::string& path, const std::string& content) {
    std::ofstream ofs(path.c_str(), std::ios::out | std::ios::binary);
    if (!ofs) return false;
    ofs << content;
    return ofs.good();
}

// Creates dir (and missing parents) via mkdir -p for --out-dir artifact dumps.
static void ensureDir(const std::string& dir) {
    if (dir.empty()) return;
    std::string cmd = "mkdir -p \"" + dir + "\"";
    int rc = std::system(cmd.c_str());
    (void)rc;
}

// Prints CLI usage and supported flags to stdout.
static void printUsage(const char* prog) {
    std::cout << "PrismCC++ — C++ Subset to x86-64 Linux Assembly Compiler\n"
              << "Usage: " << prog << " <source.cpp> [options]\n\n"
              << "Options:\n"
              << "  -O0                Disable IR optimization passes\n"
              << "  -O1                Enable 5-pass CFG optimization (default)\n"
              << "  -o <file.s>        Write x86-64 Intel-syntax assembly to <file.s>\n"
              << "  --bin <exe>        Assemble & link native binary via gcc -no-pie\n"
              << "  --run              Execute compiled native binary after linking\n"
              << "  --json             Emit complete pipeline artifacts as JSON to stdout\n"
              << "  --dump-tokens      Print lexical tokens table\n"
              << "  --dump-ast         Print ASCII Abstract Syntax Tree\n"
              << "  --dump-sem         Print Symbol Table & Struct/Class Memory Layouts\n"
              << "  --dump-ir          Print unoptimized Three-Address Code (TAC)\n"
              << "  --dump-opt         Print CFG, optimization telemetry & optimized TAC\n"
              << "  --dump-asm         Print generated x86-64 assembly\n"
              << "  --dump-all         Print all 6 phases\n"
              << "  --out-dir <dir>    Write all phase dumps & pipeline.json into <dir>\n"
              << "  -h, --help         Show this help message\n";
}

// Orchestrates argument parsing, all 6 compilation phases, artifact output,
// and optional native linking/execution. Returns 0 on success, 1 on failure.
int main(int argc, char** argv) {
    std::string input_path;
    std::string asm_out_path;
    std::string bin_out_path;
    std::string out_dir;
    bool opt_enabled = true;
    bool run_binary = false;
    bool json_mode = false;
    bool dump_tokens = false;
    bool dump_ast = false;
    bool dump_sem = false;
    bool dump_ir = false;
    bool dump_opt = false;
    bool dump_asm = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            printUsage(argv[0]);
            return 0;
        } else if (arg == "-O0") {
            opt_enabled = false;
        } else if (arg == "-O1") {
            opt_enabled = true;
        } else if (arg == "-o" && i + 1 < argc) {
            asm_out_path = argv[++i];
        } else if (arg == "--bin" && i + 1 < argc) {
            bin_out_path = argv[++i];
        } else if (arg == "--run") {
            run_binary = true;
        } else if (arg == "--json") {
            json_mode = true;
        } else if (arg == "--dump-tokens") {
            dump_tokens = true;
        } else if (arg == "--dump-ast") {
            dump_ast = true;
        } else if (arg == "--dump-sem") {
            dump_sem = true;
        } else if (arg == "--dump-ir") {
            dump_ir = true;
        } else if (arg == "--dump-opt") {
            dump_opt = true;
        } else if (arg == "--dump-asm") {
            dump_asm = true;
        } else if (arg == "--dump-all") {
            dump_tokens = dump_ast = dump_sem = dump_ir = dump_opt = dump_asm = true;
        } else if (arg == "--out-dir" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (!arg.empty() && arg[0] != '-') {
            input_path = arg;
        } else {
            std::cerr << "Unknown or incomplete option: " << arg << "\n";
            return 1;
        }
    }

    if (input_path.empty()) {
        printUsage(argv[0]);
        return 1;
    }

    bool read_ok = false;
    std::string source = readFile(input_path, &read_ok);
    if (!read_ok) {
        std::cerr << "Error: Could not open input file '" << input_path << "'\n";
        return 1;
    }

    // Reset shared front-end state; source is buffered in diag for caret snippets
    // while Flex reads the same file via a separate FILE* stream.
    DiagnosticEngine diag;
    diag.setSource(input_path, source);
    resetLexerState(&diag);
    g_ast_root.reset();

    FILE* fp = std::fopen(input_path.c_str(), "rb");
    if (!fp) {
        std::cerr << "Error: Failed to open '" << input_path << "' for scanning\n";
        return 1;
    }
    // Phases 1 & 2: Lexical analysis (Flex) and parsing (Bison).
    yyin = fp;
    yyrestart(fp);
    int parse_rc = yyparse();
    std::fclose(fp);

    bool parse_ok = (parse_rc == 0) && !diag.hasErrors() && (g_ast_root != nullptr);

    std::string ast_text;
    std::string ast_json = "null";
    if (g_ast_root) {
        ast_text = ASTPrinter::toAsciiTree(*g_ast_root);
        ast_json = ASTPrinter::toJson(*g_ast_root);
    }

    // Phase 3: Semantic analysis. Re-serialize the AST afterward so dumps
    // include any annotations attached in place during analysis.
    SemanticAnalyzer sem(diag);
    bool sem_ok = false;
    if (parse_ok) {
        sem_ok = sem.analyze(*g_ast_root);
        if (g_ast_root) {
            ast_text = ASTPrinter::toAsciiTree(*g_ast_root);
            ast_json = ASTPrinter::toJson(*g_ast_root);
        }
    }

    TACProgram raw_tac;
    TACProgram opt_tac;
    Optimizer optimizer;
    std::string asm_code;
    bool compile_ok = parse_ok && sem_ok && !diag.hasErrors();

    // Phases 4–6: TAC IR generation, CFG optimization, and x86-64 codegen.
    // Gated on clean front-end completion so downstream passes never inspect partial ASTs.
    if (compile_ok) {
        IRGenerator ir_gen(sem.typeRegistry());
        raw_tac = ir_gen.generate(*g_ast_root);
        opt_tac = optimizer.optimize(raw_tac, opt_enabled);
        X86CodeGenerator codegen;
        asm_code = codegen.generate(opt_tac);
    }

    // Build combined JSON if needed by --json or --out-dir
    std::string full_json;
    if (json_mode || !out_dir.empty()) {
        std::ostringstream j;
        j << "{\n";
        j << "  \"compiler\": \"PrismCC++\",\n";
        j << "  \"input_file\": " << jsonStr(input_path) << ",\n";
        j << "  \"opt_level\": " << (opt_enabled ? "\"-O1\"" : "\"-O0\"") << ",\n";
        j << "  \"success\": " << (compile_ok ? "true" : "false") << ",\n";
        j << "  \"diagnostics\": " << diag.toJson() << ",\n";
        j << "  \"tokens\": " << tokensToJson(g_tokens) << ",\n";
        j << "  \"ast\": " << ast_json << ",\n";
        j << "  \"ast_text\": " << jsonStr(ast_text) << ",\n";
        j << "  \"semantic\": " << (parse_ok ? sem.dumpJson() : "null") << ",\n";
        j << "  \"semantic_text\": " << jsonStr(parse_ok ? sem.dumpText() : "") << ",\n";
        j << "  \"raw_tac\": " << (compile_ok ? raw_tac.toJson() : "null") << ",\n";
        j << "  \"raw_tac_text\": " << jsonStr(compile_ok ? raw_tac.toText("UNOPTIMIZED TAC IR") : "") << ",\n";
        j << "  \"optimized_tac\": " << (compile_ok ? opt_tac.toJson() : "null") << ",\n";
        j << "  \"optimized_tac_text\": " << jsonStr(compile_ok ? opt_tac.toText("OPTIMIZED TAC IR") : "") << ",\n";
        j << "  \"cfg_before\": " << (compile_ok ? cfgToJson(optimizer.cfgsBefore()) : "[]") << ",\n";
        j << "  \"cfg_after\": " << (compile_ok ? cfgToJson(optimizer.cfgsAfter()) : "[]") << ",\n";
        j << "  \"optimization\": " << (compile_ok ? optimizer.telemetryToJson() : "null") << ",\n";
        j << "  \"optimization_text\": " << jsonStr(compile_ok ? optimizer.reportText() : "") << ",\n";
        j << "  \"assembly\": " << jsonStr(asm_code) << "\n";
        j << "}\n";
        full_json = j.str();
    }

    if (!out_dir.empty()) {
        ensureDir(out_dir);
        std::ostringstream tok_ss;
        printTokensText(tok_ss, g_tokens);
        writeFile(out_dir + "/01_tokens.txt", tok_ss.str());
        writeFile(out_dir + "/02_ast.txt", ast_text);
        writeFile(out_dir + "/03_semantic.txt", parse_ok ? sem.dumpText() : "");
        writeFile(out_dir + "/04_tac_raw.txt", compile_ok ? raw_tac.toText("UNOPTIMIZED TAC IR") : "");
        writeFile(out_dir + "/05_tac_opt.txt", compile_ok ? opt_tac.toText("OPTIMIZED TAC IR") : "");
        writeFile(out_dir + "/05_opt_report.txt", compile_ok ? optimizer.reportText() : "");
        writeFile(out_dir + "/05_cfg.txt", compile_ok ? cfgToText(optimizer.cfgsAfter()) : "");
        writeFile(out_dir + "/06_asm.s", asm_code);
        writeFile(out_dir + "/pipeline.json", full_json);
    }

    if (!asm_out_path.empty() && compile_ok) {
        if (!writeFile(asm_out_path, asm_code)) {
            std::cerr << "Error: Failed to write assembly to '" << asm_out_path << "'\n";
            return 1;
        }
    }

    // Emit only JSON on stdout in --json mode so diagnostics/dumps never corrupt it.
    if (json_mode) {
        std::cout << full_json;
        return compile_ok ? 0 : 1;
    }

    if (dump_tokens) {
        printTokensText(std::cout, g_tokens);
        std::cout << "\n";
    }
    if (dump_ast && !ast_text.empty()) {
        std::cout << "=== ABSTRACT SYNTAX TREE (AST) ===\n" << ast_text << "\n";
    }
    if (dump_sem && parse_ok) {
        std::cout << sem.dumpText() << "\n";
    }

    if (!compile_ok) {
        diag.printText(std::cerr);
        return 1;
    }

    if (diag.warningCount() > 0) {
        diag.printText(std::cerr);
    }

    if (dump_ir) {
        std::cout << raw_tac.toText("UNOPTIMIZED TAC IR") << "\n";
    }
    if (dump_opt) {
        std::cout << optimizer.reportText() << "\n";
        std::cout << cfgToText(optimizer.cfgsAfter()) << "\n";
        std::cout << opt_tac.toText("OPTIMIZED TAC IR") << "\n";
    }
    if (dump_asm) {
        std::cout << asm_code << "\n";
    }

    // Write assembly file if requested or needed for linking
    std::string effective_asm = asm_out_path;
    bool temp_asm = false;
    if (effective_asm.empty() && (!bin_out_path.empty() || run_binary)) {
        effective_asm = "/tmp/prismcc_out.s";
        temp_asm = true;
    }
    if (!effective_asm.empty()) {
        if (!writeFile(effective_asm, asm_code)) {
            std::cerr << "Error: Failed to write assembly to '" << effective_asm << "'\n";
            return 1;
        }
    }

    std::string effective_bin = bin_out_path;
    bool temp_bin = false;
    if (effective_bin.empty() && run_binary) {
        effective_bin = "/tmp/prismcc_bin";
        temp_bin = true;
    }

    if (!effective_bin.empty()) {
        std::string gcc_cmd = "gcc -no-pie \"" + effective_asm + "\" -o \"" + effective_bin + "\"";
        int rc = std::system(gcc_cmd.c_str());
        if (rc != 0) {
            std::cerr << "Error: gcc assembly/link failed with exit code " << rc << "\n";
            if (temp_asm) std::remove(effective_asm.c_str());
            return 1;
        }
    }

    // Normalize non-zero exit statuses from std::system (wait status) to 1.
    int run_rc = 0;
    if (run_binary) {
        std::string exec_cmd = "\"" + effective_bin + "\"";
        run_rc = std::system(exec_cmd.c_str());
        if (run_rc != 0) {
            run_rc = 1;
        }
    }

    // Remove scratch assembly/binary files only when created implicitly by the driver.
    if (temp_asm) std::remove(effective_asm.c_str());
    if (temp_bin) std::remove(effective_bin.c_str());
    return run_rc;
}
