//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Scaling tests of <numeric>.
//
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cstddef>
#include <memory>
#include <numeric>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
ut::suite<"numeric"> tests = [] {
  using namespace ut;

  // Beyond the last-level cache, memory bandwidth gives every element the
  // same cost, so the time is linear, with a small constant.  Within and
  // between the caches it is not, so the sizes start at 32 MB, beyond the
  // caches of most computers, though not a 96 MB L3.  Every point sums the
  // start of one 1 GB buffer.  Telling N from N log N needs sizes over a
  // factor of about 3000, and 32 MB to 1 GB is a factor of 32, so the test
  // cannot decide.  Deciding it would take more memory than a test
  // should, so it runs only on request.
  tag("long") /
      "accumulate"_theta(limits{.min_input_size = {1 << 23},
                                .max_input_size = {1 << 28},
                                .record_bytes = {sizeof(int)}},
                         complexity::cost_model{
                             .expected = {complexity::linear},
                             .access = complexity::access_pattern::cyclic}) =
      [values = std::make_shared<const std::vector<int>>(std::size_t{1} << 28,
                                                         1)](std::size_t n) {
        return inputs::steady_state(
            [values, n] {
              return std::accumulate(
                  values->begin(),
                  values->begin() + static_cast<std::ptrdiff_t>(n), 0);
            },
            0);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
