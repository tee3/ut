//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of std::unordered_map.
//
#include <algorithm>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <numeric>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"unordered_map"> tests = [] {
  using namespace ut;

  // The memory limit and max_test_duration, not max_input_size, stop
  // the input sizes of these tests.

  // Successful searches of every key, after one pass over every key,
  // of a container built by inserting the keys in random order, the
  // random permutation model (Knuth, The Art of Computer Programming,
  // volume 3, 6.2.2).
  // The bytes given are those of the values: each node and bucket takes
  // more.
  "unordered_map find"_theta(
      limits{
          .max_input_size = {std::size_t{1} << 34},
          .record_bytes = {sizeof(std::pair<const std::size_t, std::size_t>)}},
      complexity::cost_model{
          .expected = {complexity::constant},
          .access = complexity::access_pattern::uniform}) = [](std::size_t n) {
    auto engine = inputs::random_engine();
    auto insertion_order = std::vector<std::size_t>(n);
    std::iota(insertion_order.begin(), insertion_order.end(), std::size_t{0});
    std::ranges::shuffle(insertion_order, engine);
    auto values = std::unordered_map<std::size_t, std::size_t>{};
    for (const auto key : insertion_order) {
      values.emplace(key, key);
    }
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
