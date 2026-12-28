#include <pybind11/pybind11.h>
#include <pybind11/stl.h>
#include <stdexcept>
#include <string>
#include "risk/analysis.hpp"

namespace py = pybind11;

PYBIND11_MODULE(ficc_pricing, m) {
  m.doc() = "HY_FICC interest rate pricing and risk engine";
  m.def(
      "analyze_json",
      [](const std::string& input) {
        std::string output;
        {
          py::gil_scoped_release release;
          try {
            output = ficc::analyze(ficc::Json::parse(input)).dump();
          } catch (const std::bad_alloc&) {
            throw;
          } catch (const std::exception& e) {
            throw std::invalid_argument(e.what());
          }
        }
        return output;
      },
      py::arg("input"), "Price a portfolio and calculate risk from a JSON request.");
  m.def("instruments", []() {
    std::vector<std::string> out;
    for (const auto& item : ficc::registry().items) out.push_back(item.first);
    return out;
  });
#ifdef _OPENMP
  m.attr("parallel") = "OpenMP";
#else
  m.attr("parallel") = "std::thread";
#endif
}
