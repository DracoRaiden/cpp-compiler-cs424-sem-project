# PrismCC++ Makefile — builds the Flex/Bison/C++17 compiler and helper targets.

# Toolchain and compiler flags (overridable via environment or CLI).
CXX      ?= g++
FLEX     ?= flex
BISON    ?= bison
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Isrc -Ibuild

# Output paths.
BUILD_DIR := build
TARGET    := prismcc

# Hand-written compiler phase sources.
SRCS := \
	src/main.cpp \
	src/common/diagnostics.cpp \
	src/lexer/token.cpp \
	src/parser/ast_printer.cpp \
	src/semantic/symbol_table.cpp \
	src/semantic/semantic_analyzer.cpp \
	src/ir/ir_generator.cpp \
	src/optimizer/cfg.cpp \
	src/optimizer/optimizer.cpp \
	src/codegen/x86_codegen.cpp

# Map src/<path>.cpp -> build/<path>.o.
OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean test report ui

# Default target: build the prismcc executable.
all: $(TARGET)

# Generate LALR(1) parser (-d emits token header, -v emits parser.output for conflict checks).
$(BUILD_DIR)/parser.tab.cpp $(BUILD_DIR)/parser.tab.hpp: src/parser/parser.y
	@mkdir -p $(BUILD_DIR)
	$(BISON) -d -v -o $(BUILD_DIR)/parser.tab.cpp src/parser/parser.y

# Generate Flex lexer after parser.tab.hpp so token enum values are available.
$(BUILD_DIR)/lex.yy.cpp: src/lexer/lexer.l $(BUILD_DIR)/parser.tab.hpp
	@mkdir -p $(BUILD_DIR)
	$(FLEX) -o $(BUILD_DIR)/lex.yy.cpp src/lexer/lexer.l

# Compile Bison-generated parser.
$(BUILD_DIR)/parser.tab.o: $(BUILD_DIR)/parser.tab.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Compile Flex-generated lexer with benign generated-code warnings suppressed.
$(BUILD_DIR)/lex.yy.o: $(BUILD_DIR)/lex.yy.cpp
	$(CXX) $(CXXFLAGS) -Wno-register -Wno-sign-compare -Wno-unused-function -Wno-unused-label -c $< -o $@

# Compile C++ sources; order-depend on parser.tab.hpp so Bison runs first.
$(BUILD_DIR)/%.o: src/%.cpp $(BUILD_DIR)/parser.tab.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Link parser, lexer, and compiler objects into the final prismcc binary.
$(TARGET): $(BUILD_DIR)/parser.tab.o $(BUILD_DIR)/lex.yy.o $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

# Run the end-to-end automated test suite.
test: $(TARGET)
	bash tests/run_tests.sh

# Generate the 8-section CS424 Markdown/TXT report pack.
report: $(TARGET)
	python3 scripts/generate_report_pack.py

# Launch the local interactive web workbench at http://127.0.0.1:8424.
ui: $(TARGET)
	python3 ui/server.py

# Remove build artifacts, the compiler binary, and generated report pack.
clean:
	rm -rf $(BUILD_DIR) $(TARGET) report_pack
