//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of std::map.
//
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <map>
#include <utility>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"map"> tests = [] {
  using namespace ut;

  // The memory limit and max_test_duration, not max_input_size, stop
  // the input sizes of these tests.

  // Successful searches of every key, after one pass over every key.
  // The bytes given are those of the values: each node takes more.
  "map find"_theta(
      limits{
          .max_input_size = {std::size_t{1} << 34},
          .record_bytes = {sizeof(std::pair<const std::size_t, std::size_t>)}},
      complexity::cost_model{.expected = {complexity::logarithmic},
                             .access = complexity::access_pattern::halving}) =
      [](std::size_t n) {
        auto values = std::map<std::size_t, std::size_t>{};
        for (auto i = std::size_t{0}; i != n; ++i) {
          values.emplace(i, i);
        }
        auto engine = inputs::random_engine();
        return inputs::steady_state(
            [values = std::move(values),
             keys = inputs::successful_searches(n, engine)]() mutable {
              return values.find(keys.next())->second;
            },
            n);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
