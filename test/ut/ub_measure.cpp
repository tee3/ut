//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
//
// Tests of how ub.hpp measures: the sampler and the keeping of results,
// the statistics and the fitting on values whose class is known exactly,
// the sizes and the memory of scaling tests.
//
#include <algorithm>
#include <array>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
using ut::duration;

constexpr auto odd_times =
    std::array{duration{3.0}, duration{1.0}, duration{2.0}};
constexpr auto even_times =
    std::array{duration{4.0}, duration{1.0}, duration{3.0}, duration{2.0}};

static_assert(ut::minimum(std::span<const duration>{odd_times}) ==
              duration{1.0});
static_assert(ut::minimum(std::span<const duration>{even_times}) ==
              duration{1.0});
static_assert(ut::median(std::span<const duration>{odd_times}) ==
              duration{2.0});
static_assert(ut::median(std::span<const duration>{even_times}) ==
              duration{2.5});
static_assert(ut::median_absolute_deviation(std::span<const duration>{
                  odd_times}) == duration{1.0});
static_assert(ut::median_absolute_deviation(std::span<const duration>{
                  even_times}) == duration{1.0});

constexpr auto one_size =
    std::array{64.0, 256.0, 1024.0, 4096.0, 16384.0, 65536.0};

auto values_of(double (*f)(double)) -> std::vector<double> {
  auto result = std::vector<double>{};
  for (const auto n : one_size) {
    result.push_back(f(n));
  }
  return result;
}

/// One point for each size.
auto points_of(std::span<const double> sizes)
    -> std::vector<std::vector<double>> {
  auto result = std::vector<std::vector<double>>{};
  for (const auto size : sizes) {
    result.push_back({size});
  }
  return result;
}

/// The points a scaling test with these two lists of sizes measures.
auto two_size_points() -> std::vector<std::vector<double>> {
  constexpr auto n_sizes = std::array{16.0, 64.0, 256.0, 1024.0};
  constexpr auto m_sizes = std::array{4.0, 16.0, 64.0, 256.0};
  auto result = std::vector<std::vector<double>>{};
  for (const auto n : n_sizes) {
    result.push_back({n, m_sizes.front()});
    result.push_back({n, m_sizes.back()});
  }
  for (const auto m : m_sizes) {
    result.push_back({n_sizes.front(), m});
    result.push_back({n_sizes.back(), m});
  }
  return result;
}

auto values_at(const std::vector<std::vector<double>>& points,
               double (*f)(double, double)) -> std::vector<double> {
  auto result = std::vector<double>{};
  for (const auto& point : points) {
    result.push_back(f(point[0], point[1]));
  }
  return result;
}

/// A result that can be neither copied nor moved, and counts how many
/// were made and how many are alive.
struct counted_result {
  std::size_t* made;
  std::size_t* alive;

  counted_result(std::size_t* _made, std::size_t* _alive)
      : made{_made}, alive{_alive} {
    ++*made;
    ++*alive;
  }
  counted_result(const counted_result&) = delete;
  counted_result(counted_result&&) = delete;
  auto operator=(const counted_result&) -> counted_result& = delete;
  auto operator=(counted_result&&) -> counted_result& = delete;
  ~counted_result() { --*alive; }
};
}  // namespace

int main(int argc, const char** argv) {
  using namespace ut;
  using ut::operator""_benchmark;
  using ut::operator""_omega;
  using ut::operator""_omicron;
  using ut::operator""_theta;

  "measure without doubling"_test = [] {
    auto calls = std::size_t{0};
    const auto result =
        measure([&calls] { return ++calls; },
                {.samples = 3,
                 .minimum_sample_time = std::chrono::nanoseconds{0},
                 .clock_resolution_multiple = 0});
    expect(result.iterations_per_sample == 1_ul);
    expect(result.times.size() == 3_ul);
    const auto counted_runs =
        result.counters.empty() ? std::size_t{0} : std::size_t{3};
    expect(that % calls == std::size_t{1} + std::size_t{3} + counted_runs);
  };

  "measure calls"_test = [] {
    auto calls = std::size_t{0};
    const auto result = measure([&calls] { return ++calls; });
    const auto n = result.iterations_per_sample;
    const auto samples = benchmark_options{}.samples;
    const auto calibration_calls = 2 * n - 1;
    const auto runs_per_sample =
        result.counters.empty() ? std::size_t{1} : std::size_t{2};
    expect(that % result.times.size() == samples);
    expect(that % calls == calibration_calls + samples * n * runs_per_sample);
  };

  "measure counters"_test = [] {
    const auto result = measure([] { return 1; });
    expect(result.counters.empty() or
           result.counters.size() == result.times.size());
  };

  "measure keeps results in place"_test = [] {
    auto made = std::size_t{0};
    auto alive = std::size_t{0};
    const auto result =
        measure([&made, &alive] { return counted_result{&made, &alive}; },
                {.samples = 3,
                 .minimum_sample_time = std::chrono::nanoseconds{0},
                 .clock_resolution_multiple = 0});
    const auto counted_runs =
        result.counters.empty() ? std::size_t{0} : std::size_t{3};
    expect(that % made == std::size_t{1} + std::size_t{3} + counted_runs);
    expect(that % alive == std::size_t{0});
  };

  "measure keeps any object"_test = [] {
    const auto result = measure([] { return std::string{"hello"}; });
    expect(that % result.times.size() == benchmark_options{}.samples);
  };

  "benchmark runs"_test = [] {
    auto calls = std::size_t{0};
    "counted"_benchmark = [&calls] { return ++calls; };
    expect(calls > 0_ul);
  };

  "benchmark skip"_test = [] {
    auto calls = std::size_t{0};
    skip / "skipped"_benchmark = [&calls] { return ++calls; };
    expect(calls == 0_ul);
  };

  "f tail"_test = [] {
    // F(1, n) is the square of Student's t with n degrees of freedom,
    // whose tails have closed forms for small n.
    constexpr auto pi = 3.14159265358979323846;
    struct {
      double freedom;
      double (*tail)(double);
    } const cases[] = {
        {1.0,
         [](double f) { return 1.0 - 2.0 / pi * std::atan(std::sqrt(f)); }},
        {2.0, [](double f) { return 1.0 - std::sqrt(f / (2.0 + f)); }},
        {3.0,
         [](double f) {
           const auto s = std::sqrt(f / 3.0);
           return 1.0 - 2.0 / pi * (std::atan(s) + s / (1.0 + s * s));
         }},
    };
    for (const auto& [freedom, tail] : cases) {
      for (const auto value : {0.01, 0.5, 1.0, 4.0, 10.0, 161.0, 1e4}) {
        const auto found = complexity::f_tail(value, freedom);
        expect(std::abs(found - tail(value)) < 1e-12)
            << "F(1," << freedom << ") beyond" << value << ":" << found << "not"
            << tail(value);
      }
    }
  };

  "incomplete beta symmetry"_test = [] {
    for (const auto x : {0.1, 0.3, 0.6, 0.9}) {
      const auto sum = complexity::incomplete_beta(2.5, 4.0, x) +
                       complexity::incomplete_beta(4.0, 2.5, 1.0 - x);
      expect(std::abs(sum - 1.0) < 1e-12);
    }
  };

  "upper incomplete gamma"_test = [] {
    // The chi-squared tails of 2 and 1 degrees of freedom have closed
    // forms: exp(-x / 2) and erfc(sqrt(x / 2)).
    for (const auto x : {0.01, 0.5, 1.0, 4.0, 10.0, 50.0}) {
      expect(std::abs(complexity::upper_incomplete_gamma(1.0, x / 2.0) -
                      std::exp(-x / 2.0)) < 1e-12);
      expect(std::abs(complexity::upper_incomplete_gamma(0.5, x / 2.0) -
                      std::erfc(std::sqrt(x / 2.0))) < 1e-12);
    }
  };

  "f tail of several terms"_test = [] {
    // The tail of F(2, n) is (1 + 2 f / n)^(-n / 2).
    for (const auto freedom : {1.0, 3.0, 10.0, 55.0}) {
      for (const auto value : {0.1, 1.0, 4.0, 30.0}) {
        expect(std::abs(complexity::f_tail(value, 2.0, freedom) -
                        std::pow(1.0 + 2.0 * value / freedom, -freedom / 2.0)) <
               1e-12);
      }
    }
  };

  "trend"_test = [] {
    // 1 + d k for k = 0 to 10: every pair rises, so Mann and Kendall's
    // score is 55, its variance 11 10 27 / 18 = 165, and z = 54 /
    // sqrt(165).  Every slope is d, and the median sample 1 + 5 d.
    const auto rising = [](double d) {
      auto samples = std::vector<double>{};
      for (auto k = 0; k != 11; ++k) {
        samples.push_back(1.0 + d * k);
      }
      return samples;
    };
    const auto small = rising(0.01);
    const auto slow = complexity::trend_of(std::span<const double>{small});
    expect(std::abs(slow.z - 54.0 / std::sqrt(165.0)) < 1e-12);
    expect(std::abs(slow.change - 0.1 / 1.05) < 1e-12);
    expect(not complexity::unsettled(slow, 1));
    const auto large = rising(0.02);
    const auto fast = complexity::trend_of(std::span<const double>{large});
    expect(std::abs(fast.change - 0.2 / 1.1) < 1e-12);
    expect(complexity::unsettled(fast, 1));
    const auto falling = std::vector<double>(large.rbegin(), large.rend());
    const auto down = complexity::trend_of(std::span<const double>{falling});
    expect(std::abs(down.z + 54.0 / std::sqrt(165.0)) < 1e-12);
    expect(complexity::unsettled(down, 1));
    const auto level = std::vector<double>(11, 1.0);
    const auto flat = complexity::trend_of(std::span<const double>{level});
    expect(flat.z == 0.0 and flat.change == 0.0);
    expect(not complexity::unsettled(flat, 1));
  };

  "shift between stages"_test = [] {
    // 1 to 5 before and 6 to 10 after: every pair rises, so Mann and
    // Whitney's score is 25 against a mean of 12.5 and a variance of
    // 25 11 / 12.  The medians are 3 and 8, and of both 5.5.
    const auto before = std::vector<double>{1.0, 2.0, 3.0, 4.0, 5.0};
    const auto after = std::vector<double>{6.0, 7.0, 8.0, 9.0, 10.0};
    const auto shift = complexity::shift_of(std::span<const double>{before},
                                            std::span<const double>{after});
    expect(std::abs(shift.z - 12.5 / std::sqrt(25.0 * 11.0 / 12.0)) < 1e-12);
    expect(std::abs(shift.change - 5.0 / 5.5) < 1e-12);
    // z is 2.61, short of significance at 0.001.
    expect(not complexity::unsettled(shift, 1));
    const auto same = complexity::shift_of(std::span<const double>{before},
                                           std::span<const double>{before});
    expect(same.z == 0.0 and same.change == 0.0);
  };

  "next size"_test = [] {
    // n 2^(1 / max(4, 64 / log2 n)), rounded up: 16 2^(1/16) = 16.71,
    // 256 2^(1/8) = 279.17 and 65536 2^(1/4) = 77935.1.  Below 2, and
    // where rounding up stays, the next size is one more.
    expect(ut::next_size(1) == 2_u);
    expect(ut::next_size(2) == 3_u);
    expect(ut::next_size(16) == 17_u);
    expect(ut::next_size(256) == 280_u);
    expect(ut::next_size(65536) == 77936_u);
  };

  "record memory"_test = [] {
    // 1000 records of 8 bytes and 10 of 16: 8000 + 160 bytes.  Without
    // record bytes, a point has no record memory and no memory limit
    // applies to it.
    const auto pair = ut::record_memory({1000, 10}, {8, 16});
    expect(pair.has_value() and *pair == 8160.0_d);
    const auto one = ut::record_memory({1u << 20}, {4});
    expect(one.has_value() and *one == 4194304.0_d);
    expect(not ut::record_memory({1000}, {}).has_value());
    // No --benchmark-max-memory-bytes: no limit but max_input_size, and no
    // --benchmark-max-test-duration: the test's max_test_duration.
    expect(not ut::memory_limit().has_value());
    expect(ut::time_limit(std::chrono::minutes{3}) == std::chrono::minutes{3});
  };

  "memory levels"_test = [] {
    // Lists of positive byte counts separated by commas, and nothing
    // else.
    expect(ut::byte_counts("") == std::vector<std::size_t>{});
    expect(ut::byte_counts("131072,16777216") ==
           std::vector<std::size_t>{131072, 16777216});
    expect(not ut::byte_counts("131072,").has_value());
    expect(not ut::byte_counts(",128").has_value());
    expect(not ut::byte_counts("128 ,128").has_value());
    expect(not ut::byte_counts("0").has_value());
    expect(not ut::byte_counts("-128").has_value());
    expect(not ut::byte_counts("64KiB").has_value());
    // No cache options: no levels, which is not an error.
    const auto levels = ut::memory_levels();
    expect(levels.has_value() and levels->empty());
    // A 128 KiB cache with 128-byte lines holds 16384 records of 8 bytes
    // and moves 16 at a time.  A record larger than a line still moves
    // whole: B is at least 1.
    const auto level =
        ut::memory_level{.memory_bytes = 131072, .block_bytes = 128};
    const auto words = ut::in_records(level, 8);
    expect(words.M == 16384.0_d and words.B == 16.0_d);
    const auto blocks = ut::in_records(level, 256);
    expect(blocks.M == 512.0_d and blocks.B == 1.0_d);
    // The level holds 1024 lines.  Records of 8 bytes lie in at most 2
    // lines, so the level holds at least 512 of them, and at most 16384.
    // Records of 200 bytes lie in at most 3: at least 1024 / 3 =
    // 341.33, and at most 131072 / 200 = 655.36.
    const auto word_bounds = ut::breakpoint_bounds_of(level, 8);
    expect(word_bounds.lower == 512.0_d and word_bounds.upper == 16384.0_d);
    const auto large_bounds = ut::breakpoint_bounds_of(level, 200);
    expect(std::abs(large_bounds.lower - 1024.0 / 3.0) < 1e-9 and
           large_bounds.upper == 655.36_d);
  };

  "change points"_test = [] {
    // Segments starting at sizes 16 and 64 of 16, 32, 64, 128: one change
    // point, at the geometric mean of 32 and 64, 32 sqrt 2 = 45.2548.
    const auto sizes = std::vector<double>{16, 32, 64, 128};
    const auto points =
        ut::change_points_of(sizes, std::vector<std::size_t>{0, 2});
    expect(points.size() == 1_u);
    expect(std::abs(points.at(0) - 45.254834) < 1e-6);
    // One segment: no change point.
    expect(ut::change_points_of(sizes, std::vector<std::size_t>{0}).empty());
    expect(ut::bytes_text(512.0) == "512 B");
    expect(ut::bytes_text(1536.0) == "1.5 KiB");
    expect(ut::bytes_text(12.0 * 1024 * 1024) == "12 MiB");
  };

  "segments"_test = [] {
    // N log N at sizes 16 to 2^20 a square root of 2 apart, costing 60%
    // more per unit of work from 2^12 on: one change point, before 4096.
    auto sizes = std::vector<double>{};
    for (auto size = 16.0; size <= 1048576.0; size *= std::numbers::sqrt2) {
      sizes.push_back(std::round(size));
    }
    const auto points = points_of(sizes);
    auto constant = std::vector<double>{};
    auto stepped = std::vector<double>{};
    for (const auto n : sizes) {
      constant.push_back(n * std::log2(n) + 8.0 * n);
      stepped.push_back(constant.back() * (n >= 4096.0 ? 1.6 : 1.0));
    }
    const auto one =
        complexity::segments_of(points, constant, {complexity::linearithmic});
    expect(one.starts == std::vector<std::size_t>{0});
    expect(one.anomalies.empty());
    const auto two =
        complexity::segments_of(points, stepped, {complexity::linearithmic});
    const auto change_point = static_cast<std::size_t>(
        std::ranges::distance(sizes.begin(), std::ranges::find(sizes, 4096.0)));
    expect(two.starts == std::vector<std::size_t>{0, change_point});
    expect(two.anomalies.empty());
  };

  "anomalies"_test = [] {
    // Linear at sizes 16 to 2^20, with every eighth size 30% slower.
    auto sizes = std::vector<double>{};
    for (auto size = 16.0; size <= 1048576.0; size *= std::numbers::sqrt2) {
      sizes.push_back(std::round(size));
    }
    auto values = std::vector<double>{};
    auto slower = std::vector<std::size_t>{};
    for (auto i = std::size_t{0}; i != sizes.size(); ++i) {
      values.push_back(sizes[i] + 100.0);
      if (i % 8 == 4) {
        values.back() *= 1.3;
        slower.push_back(i);
      }
    }
    const auto found =
        complexity::segments_of(points_of(sizes), values, {complexity::linear});
    expect(found.starts == std::vector<std::size_t>{0});
    expect(found.anomalies == slower);
  };

  "check one size"_test = [] {
    struct {
      double (*f)(double);
      complexity::term expected;
    } const cases[] = {
        {[](double) { return 7.0; }, complexity::constant},
        {[](double n) { return 3.0 * std::log2(n) + 5.0; },
         complexity::logarithmic},
        {[](double n) { return 2.0 * n + 100.0; }, complexity::linear},
        {[](double n) { return n * std::log2(n); }, complexity::linearithmic},
        {[](double n) { return n * n + n; }, complexity::quadratic},
        {[](double n) { return std::sqrt(n) + 1.0; }, complexity::power{0.5}},
        {[](double n) { return n * std::sqrt(n); }, complexity::power{1.5}},
        {[](double n) { return n * n * n; }, complexity::power{3}},
    };
    for (const auto& [f, expected] : cases) {
      const auto points = points_of(one_size);
      const auto found = complexity::check(points, values_of(f), {expected});
      expect(found.upper and found.lower) << complexity::to_string(expected);
    }
  };

  "check one size below its class"_test = [] {
    struct {
      double (*f)(double);
      complexity::term below;
    } const cases[] = {
        {[](double n) { return 3.0 * std::log2(n) + 5.0; },
         complexity::constant},
        {[](double n) { return 2.0 * n + 100.0; }, complexity::logarithmic},
        {[](double n) { return n * std::log2(n); }, complexity::linear},
        {[](double n) { return n * n + n; }, complexity::linearithmic},
        {[](double n) { return n * std::sqrt(n); }, complexity::linearithmic},
        {[](double n) { return n * n * n; }, complexity::quadratic},
    };
    for (const auto& [f, below] : cases) {
      const auto points = points_of(one_size);
      const auto found = complexity::check(points, values_of(f), {below});
      expect(not found.upper) << complexity::to_string(below);
    }
  };

  "check lower-order term"_test = [] {
    const auto points = points_of(one_size);
    const auto values =
        values_of([](double n) { return n * std::log2(n) + 8.0 * n; });
    const auto linearithmic =
        complexity::check(points, values, {complexity::linearithmic});
    expect(linearithmic.upper and linearithmic.lower);
    const auto linear = complexity::check(points, values, {complexity::linear});
    expect(not linear.upper);
  };

  "check decreasing"_test = [] {
    const auto points = points_of(one_size);
    const auto values = values_of([](double n) { return 1000.0 / n + 1.0; });
    const auto found =
        complexity::check(points, values, {complexity::constant});
    expect(found.upper);
  };

  "slope"_test = [] {
    const auto values = values_of([](double n) { return n * n * n; });
    expect(std::abs(complexity::slope(one_size, values) - 3.0) < 1e-9);
  };

  "check sum of sizes"_test = [] {
    const auto points = two_size_points();
    const auto values =
        values_at(points, [](double n, double m) { return n + m + 10.0; });
    const auto found = complexity::check(
        points, values,
        {complexity::term{complexity::linear, complexity::constant},
         complexity::term{complexity::constant, complexity::linear}});
    expect(found.upper);
    expect(found.lower);
  };

  "check product of sizes"_test = [] {
    const auto points = two_size_points();
    const auto values =
        values_at(points, [](double n, double m) { return n * m; });
    const auto found = complexity::check(
        points, values,
        {complexity::term{complexity::linear, complexity::constant},
         complexity::term{complexity::constant, complexity::linear}});
    expect(not found.upper);
    expect(found.challenger.has_value() and
           *found.challenger ==
               complexity::term{complexity::linear, complexity::linear});
  };

  "check missing size"_test = [] {
    const auto points = two_size_points();
    const auto values =
        values_at(points, [](double n, double) { return n + 10.0; });
    const auto found = complexity::check(
        points, values,
        {complexity::term{complexity::linear, complexity::constant},
         complexity::term{complexity::constant, complexity::linear}});
    expect(found.upper);
    expect(not found.lower);
    expect(found.missing.has_value() and
           *found.missing ==
               complexity::term{complexity::constant, complexity::linear});
  };

  "scaling points"_test = [] {
    auto prepared = std::vector<std::size_t>{};
    "constant work is at most constant"_omicron(
        limits{.min_input_size = {64}, .max_input_size = {1 << 20}},
        complexity::constant) = [&prepared](std::size_t n) {
      prepared.push_back(n);
      return inputs::steady_state([n] { return n; }, 0);
    };
    // Each size is prepared once to time a call as the sizes grow, and
    // then once more to be measured: m sizes take 2 m.  From 64, each
    // size is the one before times 2^(1 / max(4, 64 / log2 n)), rounded
    // up: 64 2^(1/10.67) = 68.3, 69 2^(1/10.47) = 73.7, and 79 sizes to
    // 1041690, whose next, 1041690 2^(1/4) = 1238785, passes 2^20.
    constexpr auto start = std::array<std::size_t, 12>{
        64, 69, 74, 80, 86, 93, 100, 108, 117, 127, 137, 148};
    expect(prepared.size() == 158_ul);
    const auto measured = std::vector<std::size_t>(
        prepared.end() - std::ptrdiff_t{79}, prepared.end());
    expect(std::ranges::equal(std::span{measured}.first(start.size()), start));
    expect(std::ranges::is_sorted(measured));
    expect(measured.back() == 1041690_ul);
  };

  "scaling two sizes"_test = [] {
    auto prepared = std::vector<std::vector<std::size_t>>{};
    "constant work, two sizes"_omicron(
        limits{.min_input_size = {16, 4}, .max_input_size = {1 << 20, 1 << 20}},
        complexity::term{complexity::constant, complexity::constant}) =
        [&prepared](std::size_t n, std::size_t m) {
          prepared.push_back({n, m});
          return inputs::steady_state([n, m] { return n + m; }, 0);
        };
    expect(not prepared.empty());
    expect(std::ranges::all_of(prepared, [](const auto& point) {
      return point[0] >= 16 and point[1] >= 4;
    }));
  };

  "scaling skip"_test = [] {
    auto prepared = std::size_t{0};
    skip / "skipped"_theta(limits{.max_input_size = {1024}},
                           complexity::linear) = [&prepared](std::size_t n) {
      ++prepared;
      return inputs::steady_state([n] { return n; }, 0);
    };
    expect(prepared == 0_ul);
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
