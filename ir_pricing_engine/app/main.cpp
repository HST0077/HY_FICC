#include <iostream>
#include <iterator>
#include "risk/analysis.hpp"

int main() {
  try {
    std::string input((std::istreambuf_iterator<char>(std::cin)), std::istreambuf_iterator<char>());
    auto result = ficc::analyze(ficc::Json::parse(input));
    std::cout << result.dump() << '\n';
    return 0;
  } catch (const std::exception& e) {
    ficc::Json error = ficc::Json::object();
    error["error"] = e.what();
    std::cout << error.dump() << '\n';
    return 2;
  }
}
