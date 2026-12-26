//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of std::vector.
//
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"vector"> tests = [] {
  using namespace ut;

  // The memory limit and max_test_duration, not max_input_size, stop
  // the input sizes of these tests.

  // Amortized linear: push_back reallocates by a factor, so the copies
  // of all reallocations add up to a multiple of N.
  "vector push_back"_theta(
      limits{.max_input_size = {std::size_t{1} << 34},
             .record_bytes = {sizeof(std::size_t)}},
      complexity::cost_model{.expected = {complexity::linear},
                             .expansion = complexity::table_expansion{},
                             .access = complexity::access_pattern::cyclic}) =
      [](std::size_t n) {
        return inputs::steady_state(
            [n] {
              volatile auto source = std::size_t{1};
              auto values = std::vector<std::size_t>{};
              for (auto i = std::size_t{0}; i != n; ++i) {
                values.push_back(std::size_t{source});
              }
              return values.size() + values.back();
            },
            0);
      };

  // Into memory allocated beforehand, every push_back takes the same
  // time: clear keeps the capacity, so no call allocates.
  "vector push_back, reserved"_theta(
      limits{.max_input_size = {std::size_t{1} << 34},
             .record_bytes = {sizeof(std::size_t)}},
      complexity::cost_model{.expected = {complexity::linear},
                             .access = complexity::access_pattern::cyclic}) =
      [](std::size_t n) {
        auto values = std::vector<std::size_t>{};
        values.reserve(n);
        // One call writes the memory reserved, which the computer may
        // not provide until then.
        return inputs::steady_state(
            [n, values = std::move(values)]() mutable {
              volatile auto source = std::size_t{1};
              values.clear();
              for (auto i = std::size_t{0}; i != n; ++i) {
                values.push_back(std::size_t{source});
              }
              return values.size() + values.back();
            },
            1);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
