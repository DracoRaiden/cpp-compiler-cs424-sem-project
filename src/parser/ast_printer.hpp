#pragma once

#include "parser/ast.hpp"
#include <string>

namespace prismcc {

class ASTPrinter {
public:
    static std::string toAsciiTree(const Program& prog);
    static std::string toJson(const Program& prog);
};

}  // namespace prismcc
