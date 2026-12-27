//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
//
// Tests of the cost model on times made from the model with known
// parameters at the sizes of the ladder: the fit must recover each
// parameter, fail the upper bound of a hidden challenger, and find a
// level in pure noise rarely.  The expected values come from the
// parameters, never from the fit.
//
#include <algorithm>
#include <array>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numbers>
#include <random>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;

namespace {
/// The sizes of the ladder from 16 to 2^26.
auto ladder() -> std::vector<double> {
  auto sizes = std::vector<double>{};
  for (auto size = std::size_t{16}; size <= (std::size_t{1} << 26);
       size = ut::next_size(size)) {
    sizes.push_back(static_cast<double>(size));
  }
  return sizes;
}

/// Times of a cost at the sizes, each times 1 plus normal noise of
/// relative deviation.
auto times_of(const std::vector<double>& sizes,
              const std::function<double(double)>& cost, double deviation,
              std::mt19937_64& engine) -> std::vector<double> {
  auto noise = std::normal_distribution<double>{0.0, deviation};
  auto times = std::vector<double>{};
  for (const auto n : sizes) {
    times.push_back(cost(n) * (1.0 + noise(engine)));
  }
  return times;
}

auto points_of(const std::vector<double>& sizes)
    -> std::vector<std::vector<double>> {
  auto points = std::vector<std::vector<double>>{};
  for (const auto n : sizes) {
    points.push_back({n});
  }
  return points;
}

/// Whether psi lies within a breakpoint's interval widened by one step
/// of the ladder at either end: a cost that changes between two sizes
/// fits the same at any breakpoint between them.
auto brackets(const complexity::breakpoint& found, double psi) -> bool {
  constexpr auto step = 1.189207115002721;  // 2^(1/4)
  return found.psi.has_value() and found.lower / step <= psi and
         psi <= found.upper * step;
}

constexpr auto deviation = 0.01;
}  // namespace

int main(int argc, const char** argv) {
  using namespace ut;
  const auto sizes = ladder();
  const auto everywhere = std::vector<complexity::breakpoint_bounds>{
      {.lower = sizes.front(), .upper = sizes.back()}};
  auto engine = std::mt19937_64{20261225};

  "cyclic level"_test = [&] {
    // A scan of 2 per record that costs 3 more per record past 100000
    // records, the step of cyclic access.
    constexpr auto psi = 100000.0;
    const auto times = times_of(
        sizes, [](double n) { return 2.0 * n + (n > psi ? 3.0 * n : 0.0); },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::linear},
                              .access = complexity::access_pattern::cyclic},
                             sizes, times, everywhere);
    expect(found.breakpoints.size() == 1_u);
    expect(brackets(found.breakpoints.at(0), psi));
  };

  "uniform level"_test = [&] {
    // Lookups of 50 that miss past 2^20 records with probability
    // 1 - 2^20 / N, each miss 200.
    constexpr auto psi = 1048576.0;
    const auto times = times_of(
        sizes,
        [](double n) {
          return 50.0 + (n > psi ? 200.0 * (1.0 - psi / n) : 0.0);
        },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::constant},
                              .access = complexity::access_pattern::uniform},
                             sizes, times, everywhere);
    expect(brackets(found.breakpoints.at(0), psi));
  };

  "halving level"_test = [&] {
    // A search of 10 for each halving that misses below the top 18
    // depths, each miss 40.
    constexpr auto psi = 262144.0;
    const auto times = times_of(
        sizes,
        [](double n) {
          return 10.0 * std::log2(n) +
                 (n > psi ? 40.0 * std::log2(n / psi) : 0.0);
        },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::logarithmic},
                              .access = complexity::access_pattern::halving},
                             sizes, times, everywhere);
    expect(brackets(found.breakpoints.at(0), psi));
  };

  "level beyond the sizes"_test = [&] {
    // A level whose breakpoint lies past the largest size does not
    // show, and its breakpoint is not identified.
    const auto times =
        times_of(sizes, [](double n) { return 2.0 * n; }, deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::linear},
                              .access = complexity::access_pattern::cyclic},
                             sizes, times, everywhere);
    expect(not found.breakpoints.at(0).psi.has_value());
  };

  "free levels below a larger one"_test = [&] {
    // Loads of 1 that cost 4 more past 4096 records and 100 more past
    // 2^20, as caches before memory: free levels find both, the larger
    // step not keeping the smaller from being found below it.
    constexpr auto small = 4096.0;
    constexpr auto large = 1048576.0;
    const auto times = times_of(
        sizes,
        [](double n) {
          return 1.0 + (n > small ? 4.0 : 0.0) + (n > large ? 100.0 : 0.0);
        },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::constant},
                              .access = complexity::access_pattern::cyclic},
                             sizes, times, {});
    expect(found.breakpoints.size() == 2_u);
    expect(found.breakpoints.size() == 2 and
           brackets(found.breakpoints[0], small) and
           brackets(found.breakpoints[1], large));
  };

  "free uniform levels"_test = [&] {
    // Random loads of 1 over four levels of 2^12, 2^15, 2^18 and 2^22
    // records that miss with probability 1 - M / N past each, at costs
    // of 4, 20, 40 and 100, as caches and TLBs under any replacement:
    // free levels, up to 6 with trimming of 0.05, find all four.
    constexpr auto capacities =
        std::array{4096.0, 32768.0, 262144.0, 4194304.0};
    constexpr auto costs = std::array{4.0, 20.0, 40.0, 100.0};
    const auto times = times_of(
        sizes,
        [&](double n) {
          auto time = 1.0;
          for (auto k = std::size_t{0}; k != capacities.size(); ++k) {
            time +=
                n > capacities[k] ? costs[k] * (1.0 - capacities[k] / n) : 0.0;
          }
          return time;
        },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::constant},
                              .access = complexity::access_pattern::uniform,
                              .trimming = 0.05,
                              .most_estimated_levels = 6},
                             sizes, times, {});
    expect(found.breakpoints.size() == 4_u);
    for (auto k = std::size_t{0};
         k != std::min(found.breakpoints.size(), capacities.size()); ++k) {
      expect(brackets(found.breakpoints[k], capacities[k]));
    }
  };

  "trimming"_test = [&] {
    // A step at the fifth size and another at the fifth from the last,
    // where a breakpoint would leave fewer points than trimming beside
    // it: a breakpoint found keeps trimming of the points below it and
    // above it.
    const auto low = sizes.at(4);
    const auto high = sizes.at(sizes.size() - 5);
    const auto times = times_of(
        sizes,
        [low, high](double n) {
          return 2.0 * n + (n > low ? 3.0 * n : 0.0) +
                 (n > high ? 3.0 * n : 0.0);
        },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::linear},
                              .access = complexity::access_pattern::cyclic},
                             sizes, times, everywhere);
    const auto least = std::ceil(complexity::cost_model{}.trimming *
                                 static_cast<double>(sizes.size()));
    expect(found.breakpoints.size() == 1_u);
    if (const auto& psi = found.breakpoints.at(0).psi) {
      const auto below = static_cast<double>(
          std::ranges::count_if(sizes, [&](double n) { return n < *psi; }));
      expect(below >= least);
      expect(static_cast<double>(sizes.size()) - below >= least);
    }
  };

  "table expansion"_test = [&] {
    // push_back of 3 per record that copies every record at each
    // expansion, by 2 and by 1.5.
    for (const auto factor : {2.0, 1.5}) {
      const auto times = times_of(
          sizes,
          [factor](double n) {
            return 3.0 * n + complexity::expansion_copies(n, factor);
          },
          deviation, engine);
      const auto found =
          complexity::fit_cost({.expected = {complexity::linear},
                                .expansion = complexity::table_expansion{}},
                               sizes, times, {});
      expect(found.growth_factor == std::optional<double>{factor})
          << "factor" << factor;
    }
    // Doubling from 1 copies 1 + 2 + ... + 2^k below n: 2^k+1 - 1.
    expect(complexity::expansion_copies(5.0, 2.0) == 7.0_d);
    expect(complexity::expansion_copies(4.0, 2.0) == 3.0_d);
    // By 1.5, rounded down and at least one more: 1, 2, 3, 4, 6.
    expect(complexity::expansion_copies(7.0, 1.5) == 16.0_d);
  };

  "fourier fluctuation"_test = [&] {
    // N log N with a fluctuation of 5 % of period one octave: with the
    // fluctuation in the model, the fit leaves the noise.
    const auto times = times_of(
        sizes,
        [](double n) {
          return n * std::log2(n) *
                 (1.0 + 0.05 * std::sin(2.0 * std::numbers::pi * std::log2(n)));
        },
        deviation, engine);
    const auto with =
        complexity::fit_cost({.expected = {complexity::linearithmic},
                              .fluctuation = complexity::fourier_fluctuation{}},
                             sizes, times, {});
    const auto without = complexity::fit_cost(
        {.expected = {complexity::linearithmic}}, sizes, times, {});
    expect(with.linear.relative_residual < 1.5 * deviation);
    expect(without.linear.relative_residual > 3.0 * deviation);
  };

  "hidden challenger"_test = [&] {
    // Linear work with 30 % more as N log N at the largest size: a free
    // level must not take up the challenger.
    const auto times = times_of(
        sizes, [](double n) { return n + 0.3 / 26.0 * n * std::log2(n); },
        deviation, engine);
    const auto found =
        complexity::fit_cost({.expected = {complexity::linear},
                              .access = complexity::access_pattern::cyclic},
                             sizes, times, {});
    const auto bounds = complexity::check(
        points_of(sizes), times, {complexity::linear},
        {.variance = deviation * deviation}, found.extra_columns);
    expect(not bounds.upper);
  };

  "levels in noise"_test = [&] {
    // Linear times with noise alone: a level is found at the
    // significance level, 0.001, about 0.2 times in 200 runs, and more
    // than 2 with probability below 0.002.
    auto found_levels = 0;
    constexpr auto runs = 200;
    for (auto run = 0; run != runs; ++run) {
      const auto times =
          times_of(sizes, [](double n) { return 2.0 * n; }, deviation, engine);
      const auto found =
          complexity::fit_cost({.expected = {complexity::linear},
                                .access = complexity::access_pattern::cyclic},
                               sizes, times, {});
      if (std::ranges::any_of(found.breakpoints,
                              [](const complexity::breakpoint& point) {
                                return point.psi.has_value();
                              })) {
        ++found_levels;
      }
    }
    ut::log << "levels found in noise: " << found_levels << " of " << runs
            << '\n';
    expect(found_levels <= 2_i) << found_levels << "of" << runs;
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
