# PrismCC++ — Architecture & Viva Defense Guide
**Course**: CC CS424 Compiler Construction Term Project & OEL Project  
**Compiler**: PrismCC++ (C++ Subset to Native x86-64 Linux Assembly)  
**Team Lead**: Mahd Zeeshan  

---

## 1. End-to-End Compiler Pipeline

```mermaid
flowchart LR
    Src["Source (.cpp)"] --> Lex["Phase 1: Flex Lexer"]
    Lex -->|"Tokens + line:col"| Par["Phase 2: Bison LALR(1) Parser"]
    Par <-->|"TOK_TYPE_NAME feedback"| Lex
    Par -->|"Strongly-typed AST"| Sem["Phase 3: Two-Pass Semantic Analyzer"]
    Sem -->|"Annotated AST + Symbol Table + Layouts"| IR["Phase 4: TAC IR Generator"]
    IR -->|"Raw Quadruples"| Opt["Phase 5: CFG + 5-Pass Optimizer"]
    Opt -->|"Optimized TAC"| CG["Phase 6: x86-64 Codegen (SysV ABI)"]
    CG -->|"Intel-Syntax .s"| GCC["gcc -no-pie -> Native ELF Binary"]
```

---

## 2. Phase-by-Phase Technical Design

### Phase 1: Lexical Analyzer (`src/lexer/lexer.l`, `src/lexer/token.hpp`)
- **Location Tracking**: `YY_USER_ACTION` invokes `updateLoc(yytext, yyleng)` before every rule action, recording `g_tok_line` and `g_tok_col` and advancing `g_line` / `g_col` across multi-line tokens and block comments (`/* ... */` via an exclusive `%x BLOCK_COMMENT` start condition).
- **Literal Decoding**: Handles C++ string escapes (`\n`, `\t`, `\r`, `\"`, `\\`, `\0`), character literals, IEEE-754 floating-point literals (including scientific notation), and 64-bit decimal integers.
- **Error Recovery**: Unrecognized characters, unterminated strings, and unterminated block comments log diagnostics into `DiagnosticEngine` and continue scanning so multiple errors are reported in a single pass.

### Phase 2: Syntax Analyzer (`src/parser/parser.y`, `src/parser/ast.hpp`)
- **Zero-Conflict LALR(1) Grammar**: Compiles under GNU Bison with **0 shift/reduce** and **0 reduce/reduce** conflicts.
- **Solving the C++ Type-Name Ambiguity**: Standard C++ grammars suffer from conflicts between variable declarations (`ClassName obj(args);`) and function calls (`func(args);`) or constructors inside class bodies. PrismCC++ eliminates this cleanly using a **Lexer-Parser Type Registry** (`g_registered_types`):
  - When `parser.y` sees `class ID` or `struct ID`, a mid-rule action `{ g_registered_types.insert(*$2); }` registers the type name *before* `{` is shifted.
  - The lexer checks `g_registered_types` on identifiers and emits `TOK_TYPE_NAME` instead of `TOK_ID`.
  - Disjoint lookahead sets between `func_decl` (`param_list_opt`) and `global_var_decl` (non-empty `arg_list`), plus separating `TOK_ID '(' arg_list_opt ')'` from `postfix_expr '.' TOK_ID '(' arg_list_opt ')'`, eliminate all remaining ambiguities.
- **Dangling-Else Resolution**: Resolved via `%nonassoc LOWER_THAN_ELSE` / `%nonassoc TOK_ELSE`.

### Phase 3: Semantic Analyzer & Memory Layout Engine (`src/semantic/`)
- **Two-Pass Design**:
  - **Pass 3A**: Registers all `struct`/`class` skeletons, computes deterministic **8-byte (qword) slot** field offsets (`+0, +8, +16, ...`) and total `byte_size`, and registers all constructors (`ClassName__ClassName`), member methods (`ClassName__method`), and global function prototypes (enabling mutual and forward recursion).
  - **Pass 3B**: Walks bodies with a **cactus-stack Symbol Table** (`Scope` nodes with parent links preserved for inspection).
- **OOP & Access Control**:
  - `struct` defaults to `public`, `class` defaults to `private`.
  - Accessing a `private` field or method when `current_class_ != owner_class` emits a detailed diagnostic with exact `line:col` and source caret.
  - Every constructor/method receives an implicit `this` pointer (`ClassName*`). Unqualified identifiers inside methods search local/parameter scopes first (preserving shadowing), then `current_class_` fields, then global scope.
- **Type System**:
  - Enforces declaration-before-use, `const` immutability, integer array subscripts, loop context for `break`/`continue`, argument arity/type matching, and safe implicit widening (`int`/`bool`/`char` -> `float`) while rejecting unsafe narrowing (`float` -> `int`).

### Phase 4: Intermediate Code Generation (`src/ir/`)
- **Three-Address Code (TAC) Quadruples**: Machine-independent instructions (`ASSIGN`, `ADD`, `SUB`, `MUL`, `DIV`, `MOD`, `SHL`, `NEG`, `NOT`, `I2F`, `F2I`, comparisons, `LABEL`, `GOTO`, `IF_FALSE`, `IF_TRUE`, `ADDR_OF`, `LOAD_MEM`, `STORE_MEM`, `PARAM`, `CALL`, `RETURN`, and typed `PRINT_*`/`READ_*`).
- **Address Lowering**:
  - `obj.field` -> `t1 = ADDR_OF obj`, `t2 = t1 + offset`, `LOAD_MEM`/`STORE_MEM`.
  - `mat[i][j]` -> row-major stride arithmetic `(&mat + i * (cols * 8)) + j * 8`.
  - `obj.method(a, b)` -> evaluates arguments first into temporaries, emits `PARAM &obj` (`this`), `PARAM a`, `PARAM b`, then `CALL ClassName__method, 3`.
  - Short-circuit `&&` and `||` branch immediately without evaluating the RHS when the result is already determined.

### Phase 5: CFG & 5-Pass Optimizer (`src/optimizer/`)
Each function is partitioned into **Basic Blocks (`BB0`, `BB1`, ...)** linked into a **Control Flow Graph (CFG)**. Up to 5 fixpoint iterations execute:
1. **Constant Folding**: Evaluates compile-time integer/float arithmetic, comparisons, `I2F`, and folds constant `IF_FALSE`/`IF_TRUE` branches into `GOTO` or `NOP`.
2. **Constant & Copy Propagation**: Propagates known literals and variable copies within basic blocks, soundly invalidating `address_taken_vars` and `globals` across `STORE_MEM`, `CALL`, and `READ_*`.
3. **Algebraic Simplification & Strength Reduction**: Eliminates identities (`x + 0`, `x * 1`, `x * 0`, `x - x`, `x / 1`) and replaces `x * 2` -> `x + x` and `x * 2^k` -> `x << k` (`SHL`).
4. **Local Common Subexpression Elimination (CSE)**: Reuses previously computed expressions within a basic block (normalizing commutative operands `ADD`, `MUL`, `EQ`, `NEQ`).
5. **Dead Code Elimination (DCE) & Unreachable Block Removal**: Runs BFS from `BB0` to prune unreachable blocks, then performs backward CFG liveness analysis (`live_in` / `live_out`) to eliminate dead pure assignments.

### Phase 6: Native x86-64 Code Generation (`src/codegen/x86_codegen.cpp`)
- **System V AMD64 ABI**:
  - First 6 integer/pointer arguments in `rdi, rsi, rdx, rcx, r8, r9`.
  - First 8 floating-point (`double`) arguments in `xmm0..xmm7`.
  - Overflow arguments pushed right-to-left on the stack with automatic 8-byte alignment padding so `rsp` is **16-byte aligned** before every `call`.
  - Integer return values in `rax`; `float` (`double`) return values in `xmm0`.
- **Float Arithmetic & Comparisons**: Uses SSE2 scalar double instructions (`addsd`, `subsd`, `mulsd`, `divsd`, `cvtsi2sd`, `ucomisd` with unsigned flags `seta`/`setae`/`setb`/`setbe`/`sete`/`setne`).
- **Position-Independent Data Access**: Uses RIP-relative addressing (`QWORD PTR sym[rip]`, `lea rdi, .LC_fmt_int[rip]`) and links cleanly via `gcc -no-pie`.

---

## 3. Viva Defense Q&A Preparation

1. **Q: Why did you introduce `TOK_TYPE_NAME` feedback between Bison and Flex?**  
   **A:** In C++, `T x(y);` (object construction) and `f(y);` (function call) look lexically identical unless the parser knows whether `T` is a user-defined type. By inserting the type name into `g_registered_types` via a mid-rule action in `class_decl`/`struct_decl` before `{`, Flex returns `TOK_TYPE_NAME` for types and `TOK_ID` for variables/functions, giving us an unambiguous LALR(1) grammar with 0 conflicts.

2. **Q: Why is the mid-rule action placed *before* `'{'` instead of *after* `'}'`?**  
   **A:** Because a class can declare constructors (`ClassName(...)`), methods returning `ClassName`, or methods taking `ClassName` parameters inside its own body. Putting `{ g_registered_types.insert(*$2); }` before `'{'` ensures `ClassName` is already tokenized as `TOK_TYPE_NAME` inside its own body.

3. **Q: How does `PrismCC++` lay out `struct` and `class` objects in memory?**  
   **A:** Every primitive field (`int`, `float`, `bool`, `char`) occupies an 8-byte qword slot, arrays occupy `count * element_size` bytes, and nested structs occupy their aligned `byte_size`. Fields are assigned sequential offsets `+0, +8, +16, ...` in Pass 3A, making addressing deterministic and 8-byte aligned on x86-64.

4. **Q: How are class methods and `this` implemented in IR and x86-64 assembly?**  
   **A:** Methods are name-mangled to `ClassName__methodName` and receive the object's address (`ADDR_OF obj`) as hidden parameter 0 (`this` in `rdi`). Inside a method, field access `x` lowers to `LOAD_MEM (this + offset)`.

5. **Q: Why does `IRGenerator` evaluate all call arguments into temporaries before emitting `PARAM` instructions?**  
   **A:** For nested calls like `foo(bar(1), baz(2))`, emitting `PARAM` during argument evaluation would interleave `bar`'s `PARAM` with `foo`'s `PARAM`. Evaluating all arguments into temporaries first guarantees contiguous `PARAM` sequences immediately before each `CALL`.

6. **Q: How does the optimizer avoid breaking pointers, arrays, or `cin >>`?**  
   **A:** Any variable whose address is taken via `ADDR_OF` (including arrays, structs, and `cin >>` targets) is added to `address_taken_vars`. Propagation, CSE, and DCE conservatively invalidate/preserve `address_taken_vars` and `globals` across `STORE_MEM`, `CALL`, and `READ_*`, preventing unsound optimizations.

7. **Q: Why do float comparisons use `seta`/`setb` instead of `setg`/`setl`?**  
   **A:** On x86-64, signed integer `cmp` sets `SF`/`OF`/`ZF`, tested by `setg`/`setl`. Floating-point `ucomisd` sets `CF`/`PF`/`ZF` (unsigned condition flags), so `>` maps to `seta` (`CF=0, ZF=0`) and `<` maps to `setb` (`CF=1`).

8. **Q: How do you guarantee 16-byte stack alignment for `printf`/`scanf` and recursive calls?**  
   **A:** At function entry, `call` pushes 8 bytes and `push rbp` pushes 8 bytes, aligning `rbp` to 16 bytes. We round `cur_frame_size_` up to a multiple of 16, and for calls with an odd number of stack-spilled arguments (>6 int or >8 float), we emit `sub rsp, 8` before pushing so `rsp % 16 == 0` at every `call` instruction.

9. **Q: What happens if a local variable has the same name as a class field or global?**  
   **A:** `IdExpr` resolution checks local/parameter scopes (`scope_id > 0`) first, then `current_class_` fields, then global scope (`scope_id == 0`), matching standard C++ lexical shadowing semantics.

10. **Q: Why does `Arithmetic` / `Strength Reduction` use `sal rax, cl` for `SHL`?**  
    **A:** In x86-64, variable or general shift instructions use `cl` (low 8 bits of `rcx`) as the shift count operand, and arithmetic left shift (`sal`) preserves sign semantics cleanly.

11. **Q: How does DCE know a variable isn't needed in another basic block?**  
    **A:** DCE solves backward dataflow equations (`live_out[B] = union live_in[S]`, `live_in[B] = use[B] U (live_out[B] - def[B])`) over the entire function CFG before scanning each block backward.

12. **Q: How is `-O0` vs `-O1` verified?**  
    **A:** `tests/run_tests.sh` compiles and executes every benchmark natively under both `-O1` and `-O0` and asserts byte-for-byte identical stdout, ensuring optimization passes are strictly semantics-preserving.
