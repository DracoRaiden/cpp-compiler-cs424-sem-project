CXX      ?= g++
FLEX     ?= flex
BISON    ?= bison
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Isrc -Ibuild

BUILD_DIR := build
TARGET    := prismcc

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

OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean test report ui

all: $(TARGET)

$(BUILD_DIR)/parser.tab.cpp $(BUILD_DIR)/parser.tab.hpp: src/parser/parser.y
	@mkdir -p $(BUILD_DIR)
	$(BISON) -d -v -o $(BUILD_DIR)/parser.tab.cpp src/parser/parser.y

$(BUILD_DIR)/lex.yy.cpp: src/lexer/lexer.l $(BUILD_DIR)/parser.tab.hpp
	@mkdir -p $(BUILD_DIR)
	$(FLEX) -o $(BUILD_DIR)/lex.yy.cpp src/lexer/lexer.l

$(BUILD_DIR)/parser.tab.o: $(BUILD_DIR)/parser.tab.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD_DIR)/lex.yy.o: $(BUILD_DIR)/lex.yy.cpp
	$(CXX) $(CXXFLAGS) -Wno-register -Wno-sign-compare -Wno-unused-function -Wno-unused-label -c $< -o $@

$(BUILD_DIR)/%.o: src/%.cpp $(BUILD_DIR)/parser.tab.hpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(TARGET): $(BUILD_DIR)/parser.tab.o $(BUILD_DIR)/lex.yy.o $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@

test: $(TARGET)
	bash tests/run_tests.sh

report: $(TARGET)
	python3 scripts/generate_report_pack.py

ui: $(TARGET)
	python3 ui/server.py

clean:
	rm -rf $(BUILD_DIR) $(TARGET) report_pack
