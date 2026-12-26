//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of <cstdlib>.
//
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <cstdlib>
#include <utility>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"cstdlib"> tests = [] {
  using namespace ut;

  // The memory limit and max_test_duration, not max_input_size, stop
  // the input sizes of these tests.

  "qsort"_theta(
      limits{.max_input_size = {std::size_t{1} << 34},
             .record_bytes = {sizeof(int)}},
      complexity::cost_model{.expected = {complexity::linearithmic},
                             .access = complexity::access_pattern::halving}) =
      [](std::size_t n) {
        auto engine = inputs::random_engine();
        auto permutations = inputs::random_permutations<int>{n, engine};
        const auto pass = permutations.size();
        return inputs::steady_state(
            [permutations = std::move(permutations)]() mutable {
              auto& sorted = permutations.next();
              std::qsort(sorted.data(), sorted.size(), sizeof(int),
                         [](const void* a, const void* b) {
                           const auto x = *static_cast<const int*>(a);
                           const auto y = *static_cast<const int*>(b);
                           return (x > y) - (x < y);
                         });
              return sorted[sorted.size() / 2];
            },
            pass);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
