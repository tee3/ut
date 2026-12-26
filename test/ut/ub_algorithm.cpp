//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of <algorithm>: searching, heaps and sorting.
//
#include <algorithm>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <utility>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"algorithm"> tests = [] {
  using namespace ut;

  // The memory limit and max_test_duration, not max_input_size, stop
  // the input sizes of these tests.

  // The order statistics of uniform deviates, searched for other
  // uniform deviates, any of which may fall between them, after one
  // pass over the searched deviates.  Within a 128 KB first-level data
  // cache every element costs the same.  Beyond it, on an Apple M1 Max,
  // the cost of each level of a search grew with the size: lower_bound
  // to 65536 elements left a residual of 17 % to log N.
  "lower_bound"_theta(
      limits{.max_input_size = {std::size_t{1} << 34},
             .record_bytes = {sizeof(std::uint64_t)}},
      complexity::cost_model{
          .expected = {complexity::logarithmic},
          .access = complexity::access_pattern::halving}) = [](std::size_t n) {
    auto engine = inputs::random_engine();
    auto values = inputs::uniform_order_statistics<std::uint64_t>(n, engine);
    return inputs::steady_state(
        [values = std::move(values),
         searched =
             inputs::uniform_deviates<std::uint64_t>(n, engine)]() mutable {
          return std::ranges::distance(
              values.begin(),
              std::ranges::lower_bound(values, searched.next()));
        },
        inputs::input_count(n));
  };

  "make_heap"_theta(
      limits{.max_input_size = {std::size_t{1} << 34},
             .record_bytes = {sizeof(int)}},
      complexity::cost_model{.expected = {complexity::linear},
                             .access = complexity::access_pattern::cyclic}) =
      [](std::size_t n) {
        auto engine = inputs::random_engine();
        auto permutations = inputs::random_permutations<int>{n, engine};
        const auto pass = permutations.size();
        return inputs::steady_state(
            [permutations = std::move(permutations)]() mutable {
              auto& heap = permutations.next();
              std::ranges::make_heap(heap);
              return heap.front();
            },
            pass);
      };

  "sort"_theta(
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
              std::ranges::sort(sorted);
              return sorted[sorted.size() / 2];
            },
            pass);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
