//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <boost/ut.hpp>
#include <cassert>
#include <charconv>
#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <random>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

#if defined(__linux__)
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace boost::inline ext::ut::inline v2_3_1 {

/// A time per iteration, in nanoseconds.
using duration = std::chrono::duration<double, std::nano>;

/// How a benchmark is measured.
struct benchmark_options {
  /// The number of timed samples.
  std::size_t samples = 11;

  /// The shortest time one sample may take.
  std::chrono::nanoseconds minimum_sample_time = std::chrono::milliseconds{1};

  /// The smallest number of clock resolutions one sample may take.
  int clock_resolution_multiple = 1000;

  /// A scaling test takes rounds of one sample of every point, at least
  /// samples rounds, until no point's minimum has dropped by more than
  /// settled_improvement in the last settled_rounds rounds, and at most
  /// maximum_samples rounds.
  std::size_t maximum_samples = 101;
  std::size_t settled_rounds = 5;
  double settled_improvement = 0.01;
};

/// The performance counters of one sample, per iteration.  A counter the
/// computer does not provide is empty.
struct counts {
  std::optional<double> instructions{};
  std::optional<double> cycles{};
  std::optional<double> branches{};
  std::optional<double> branch_misses{};
};

/// What was measured for a benchmark.
struct measurement {
  /// The number of times the function was called in each sample.
  std::size_t iterations_per_sample = 0;

  /// The time per iteration of each sample, in the order measured.
  std::vector<duration> times{};

  /// The counters of each sample, in the order measured.
  std::vector<counts> counters{};
};

/// The relative median absolute deviation from which a measurement is
/// reported as unstable.
inline constexpr auto unstable_deviation = 0.05;

/// The smallest step of std::chrono::steady_clock seen in a few tries.
[[nodiscard]] inline auto clock_resolution()
    -> std::chrono::steady_clock::duration {
  constexpr auto tries = 10;
  auto resolution = std::chrono::steady_clock::duration::max();
  for (auto i = 0; i != tries; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    auto t1 = t0;
    while (t1 == t0) {
      t1 = std::chrono::steady_clock::now();
    }
    resolution = std::min(resolution, t1 - t0);
  }
  return resolution;
}

/// One performance counter of the calling thread, in user space.  On
/// systems without performance counters, or where the kernel refuses
/// them, it is unavailable.
class performance_counter {
 public:
  enum class event { instructions, cycles, branches, branch_misses };

  explicit performance_counter(event _event) {
#if defined(__linux__)
    auto attributes = perf_event_attr{};
    attributes.size = sizeof(attributes);
    attributes.type = PERF_TYPE_HARDWARE;
    switch (_event) {
      case event::instructions:
        attributes.config = PERF_COUNT_HW_INSTRUCTIONS;
        break;
      case event::cycles:
        attributes.config = PERF_COUNT_HW_CPU_CYCLES;
        break;
      case event::branches:
        attributes.config = PERF_COUNT_HW_BRANCH_INSTRUCTIONS;
        break;
      case event::branch_misses:
        attributes.config = PERF_COUNT_HW_BRANCH_MISSES;
        break;
    }
    attributes.disabled = 1;
    attributes.exclude_kernel = 1;
    attributes.exclude_hv = 1;
    descriptor_ = static_cast<int>(
        syscall(SYS_perf_event_open, &attributes, 0, -1, -1, 0));
#else
    static_cast<void>(_event);
#endif
  }

  performance_counter(const performance_counter&) = delete;
  auto operator=(const performance_counter&) -> performance_counter& = delete;

  performance_counter(performance_counter&& other) noexcept
      : descriptor_{std::exchange(other.descriptor_, -1)} {}

  auto operator=(performance_counter&& other) noexcept -> performance_counter& {
    std::swap(descriptor_, other.descriptor_);
    return *this;
  }

  ~performance_counter() {
#if defined(__linux__)
    if (available()) {
      close(descriptor_);
    }
#endif
  }

  [[nodiscard]] auto available() const -> bool { return descriptor_ >= 0; }

  /// Sets the counter to zero and starts it.
  void start() {
#if defined(__linux__)
    if (available()) {
      ioctl(descriptor_, PERF_EVENT_IOC_RESET, 0);
      ioctl(descriptor_, PERF_EVENT_IOC_ENABLE, 0);
    }
#endif
  }

  /// Stops the counter and returns its count, or nothing if it is
  /// unavailable or cannot be read.
  [[nodiscard]] auto stop() -> std::optional<std::uint64_t> {
#if defined(__linux__)
    if (available()) {
      ioctl(descriptor_, PERF_EVENT_IOC_DISABLE, 0);
      auto count = std::uint64_t{};
      if (read(descriptor_, &count, sizeof(count)) ==
          static_cast<ssize_t>(sizeof(count))) {
        return count;
      }
    }
#endif
    return std::nullopt;
  }

 private:
  int descriptor_ = -1;
};

namespace detail {
/// The address of the result a result_keeper holds while it is timed.
inline auto kept_result = std::atomic<const void*>{nullptr};
}  // namespace detail

/// Keeps the results of a function, so that the compiler computes them,
/// and writes nothing else while they are timed.  Construction publishes
/// the address of the storage for the result, keep() constructs each
/// result in that storage, destroying the one before, and destruction
/// withdraws the address.  A signal handler on this thread could read
/// the result through the published address after each signal fence, so
/// the compiler stores every result, and the fence itself is no
/// instruction.  The standard does not oblige a compiler to keep work
/// that nothing reads, but clang and GCC keep it this way as they do
/// with inline assembly.
///
/// This class alone decides how results are kept.  A different way
/// replaces it here, without changes to the sampler.
template <class R>
  requires std::is_object_v<R> && std::destructible<R>
class result_keeper {
 public:
  result_keeper() {
    detail::kept_result.store(&result_, std::memory_order_relaxed);
  }

  ~result_keeper() {
    detail::kept_result.store(nullptr, std::memory_order_relaxed);
  }

  result_keeper(const result_keeper&) = delete;
  result_keeper(result_keeper&&) = delete;
  auto operator=(const result_keeper&) -> result_keeper& = delete;
  auto operator=(result_keeper&&) -> result_keeper& = delete;

  /// Calls f and keeps its result.
  template <class F>
    requires std::invocable<F&> and std::same_as<std::invoke_result_t<F&>, R>
  void keep(F& f) {
    result_.emplace(call<F>{f});
    std::atomic_signal_fence(std::memory_order_seq_cst);
  }

 private:
  /// Converts to f's result, so that emplace constructs the result in
  /// place, without moving it.
  template <class F>
  struct call {
    F& f;
    explicit operator R() const { return std::invoke(f); }
  };

  std::optional<R> result_{};
};

/// Samples f as nanobench does.  On construction, the number of
/// iterations per sample doubles until one sample lasts at least
/// minimum_sample_time and clock_resolution_multiple clock resolutions,
/// which also warms up.  Each take() then times that many iterations, and
/// runs them again with the performance counters on, so that reading the
/// counters takes no part in the time.
///
/// f takes no arguments and returns an object, which a result_keeper
/// keeps.  The keeper is made before the clock starts and the counters
/// start, and destroyed after they stop.
template <class F>
  requires std::invocable<F&> && std::is_object_v<std::invoke_result_t<F&>> &&
           std::destructible<std::invoke_result_t<F&>>
class sampler {
 public:
  explicit sampler(F _function, const benchmark_options& _options = {})
      : f_(std::move(_function)) {
    const auto minimum_sample_time = std::max(
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            _options.minimum_sample_time),
        clock_resolution() * _options.clock_resolution_multiple);
    constexpr auto maximum_iterations =
        std::numeric_limits<std::size_t>::max() / 2;
    while (time() < minimum_sample_time and iterations_ <= maximum_iterations) {
      iterations_ *= 2;
    }
    any_counter_ = std::ranges::any_of(
        counters_, [](const auto& counter) { return counter.available(); });
  }

  /// The number of iterations in each sample.
  [[nodiscard]] auto iterations() const -> std::size_t { return iterations_; }

  /// Takes one sample and appends its time, and its counters if the
  /// computer provides any, to result.
  void take(measurement& result) {
    result.times.push_back(duration{time()} / iterations_);
    if (not any_counter_) {
      return;
    }
    auto keeper = result_keeper<result_type>{};
    for (auto& counter : counters_) {
      counter.start();
    }
    run(keeper);
    auto per_iteration = std::array<std::optional<double>, 4>{};
    for (auto i = std::size_t{0}; i != counters_.size(); ++i) {
      if (const auto count = counters_[i].stop()) {
        per_iteration[i] = static_cast<double>(*count) / iterations_;
      }
    }
    result.counters.push_back(counts{.instructions = per_iteration[0],
                                     .cycles = per_iteration[1],
                                     .branches = per_iteration[2],
                                     .branch_misses = per_iteration[3]});
  }

 private:
  using result_type = std::invoke_result_t<F&>;

  void run(result_keeper<result_type>& keeper) {
    for (auto i = std::size_t{0}; i != iterations_; ++i) {
      keeper.keep(f_);
    }
  }

  [[nodiscard]] auto time() -> std::chrono::steady_clock::duration {
    auto keeper = result_keeper<result_type>{};
    const auto t0 = std::chrono::steady_clock::now();
    run(keeper);
    return std::chrono::steady_clock::now() - t0;
  }

  F f_;
  std::size_t iterations_ = 1;
  std::array<performance_counter, 4> counters_{
      performance_counter{performance_counter::event::instructions},
      performance_counter{performance_counter::event::cycles},
      performance_counter{performance_counter::event::branches},
      performance_counter{performance_counter::event::branch_misses}};
  bool any_counter_ = false;
};

/// Measures f with a sampler: options.samples samples in a row.
template <class F>
  requires std::invocable<F&> && std::is_object_v<std::invoke_result_t<F&>> &&
           std::destructible<std::invoke_result_t<F&>>
[[nodiscard]] auto measure(F f, const benchmark_options& _options = {})
    -> measurement {
  auto f_sampler = sampler{std::move(f), _options};
  auto result = measurement{.iterations_per_sample = f_sampler.iterations()};
  result.times.reserve(_options.samples);
  for (auto i = std::size_t{0}; i != _options.samples; ++i) {
    f_sampler.take(result);
  }
  return result;
}

/// The smallest of values, which must not be empty.
template <class T>
[[nodiscard]] constexpr auto minimum(std::span<const T> values) -> T {
  assert(not values.empty());
  return std::ranges::min(values);
}

/// The median of values, which must not be empty: the middle value, or
/// the mean of the two middle values.
template <class T>
[[nodiscard]] constexpr auto median(std::span<const T> values) -> T {
  assert(not values.empty());
  auto sorted = std::vector<T>(values.begin(), values.end());
  std::ranges::sort(sorted);
  const auto middle = sorted.size() / 2;
  if (sorted.size() % 2 == 0) {
    return (sorted[middle - 1] + sorted[middle]) / 2;
  }
  return sorted[middle];
}

/// The median of the distances of values from their median; values must
/// not be empty.
template <class T>
[[nodiscard]] constexpr auto median_absolute_deviation(
    std::span<const T> values) -> T {
  const auto values_median = median(values);
  auto deviations = std::vector<T>{};
  deviations.reserve(values.size());
  for (const auto value : values) {
    deviations.push_back(value < values_median ? values_median - value
                                               : value - values_median);
  }
  return median(std::span<const T>{deviations});
}

/// One counter of every sample, or nothing if any sample lacks it.
[[nodiscard]] inline auto values_of(std::span<const counts> counters,
                                    std::optional<double> counts::* counter)
    -> std::optional<std::vector<double>> {
  if (counters.empty()) {
    return std::nullopt;
  }
  auto result = std::vector<double>{};
  for (const auto& sample : counters) {
    if (not(sample.*counter).has_value()) {
      return std::nullopt;
    }
    result.push_back(*(sample.*counter));
  }
  return result;
}

/// The minimum of one counter over the samples, or nothing if any sample
/// lacks it.
[[nodiscard]] inline auto minimum(std::span<const counts> counters,
                                  std::optional<double> counts::* counter)
    -> std::optional<double> {
  if (counters.empty()) {
    return std::nullopt;
  }
  auto result = std::numeric_limits<double>::infinity();
  for (const auto& sample : counters) {
    if (not(sample.*counter).has_value()) {
      return std::nullopt;
    }
    result = std::min(result, *(sample.*counter));
  }
  return result;
}

namespace complexity {

/// The complexity classes, in increasing order.
enum class growth {
  constant,
  logarithmic,
  linear,
  linearithmic,
  quadratic,
  polynomial
};

inline constexpr auto constant = growth::constant;
inline constexpr auto logarithmic = growth::logarithmic;
inline constexpr auto linear = growth::linear;
inline constexpr auto linearithmic = growth::linearithmic;
inline constexpr auto quadratic = growth::quadratic;
inline constexpr auto polynomial = growth::polynomial;

[[nodiscard]] constexpr auto to_string(growth _growth) -> std::string_view {
  switch (_growth) {
    case growth::constant:
      return "constant";
    case growth::logarithmic:
      return "logarithmic";
    case growth::linear:
      return "linear";
    case growth::linearithmic:
      return "linearithmic";
    case growth::quadratic:
      return "quadratic";
    case growth::polynomial:
      return "polynomial";
  }
  return "";
}

/// The value of a class at n; polynomial has the given degree.
[[nodiscard]] inline auto evaluate(growth _growth, double n,
                                   double degree = 3.0) -> double {
  switch (_growth) {
    case growth::constant:
      return 1.0;
    case growth::logarithmic:
      return std::log2(n);
    case growth::linear:
      return n;
    case growth::linearithmic:
      return n * std::log2(n);
    case growth::quadratic:
      return n * n;
    case growth::polynomial:
      return std::pow(n, degree);
  }
  return 0.0;
}

/// Growth as N to a positive degree, such as N^4 or N^1.5.
struct power {
  double degree{};

  [[nodiscard]] auto operator==(const power&) const -> bool = default;
};

/// A term of an expected complexity: one class for each size.  A power
/// gives a one-size term whose class is polynomial with that degree; in
/// a fit, polynomial without a power means N^3.  The polynomial classes
/// of one term share its degree.
struct term {
  std::vector<growth> classes{};
  std::optional<power> exponent{};

  term(std::initializer_list<growth> _classes) : classes(_classes) {}
  term(growth _growth) : classes{_growth} {}
  term(power _power) : classes{growth::polynomial}, exponent{_power} {
    assert(_power.degree > 0.0);
  }

  /// The degree polynomial stands for in this term.
  [[nodiscard]] auto degree() const -> double {
    return exponent ? exponent->degree : 3.0;
  }

  [[nodiscard]] auto operator==(const term&) const -> bool = default;
};

/// The smallest relative deviation from a fit that a test counts: the
/// noise a comparison of fits assumes at least, whatever the residuals
/// and the spread of the measurement.
inline constexpr auto minimum_relative_residual = 0.01;

/// The probability with which noise alone may make a term look
/// significant in one comparison.  A run of the theory tests makes about
/// a hundred comparisons, so that 0.05 would fail several by chance in
/// every run.
inline constexpr auto significance_level = 0.001;

/// The regularized incomplete beta function I_x(a, b), from its continued
/// fraction (DLMF 8.17.22), evaluated by the modified Lentz method, and
/// from I_x(a, b) = 1 - I_(1-x)(b, a) where that converges faster.
[[nodiscard]] inline auto incomplete_beta(double a, double b, double x)
    -> double {
  assert(a > 0.0 and b > 0.0 and x >= 0.0 and x <= 1.0);
  if (x == 0.0 or x == 1.0) {
    return x;
  }
  if (x > (a + 1.0) / (a + b + 2.0)) {
    return 1.0 - incomplete_beta(b, a, 1.0 - x);
  }
  const auto front =
      std::exp(std::lgamma(a + b) - std::lgamma(a) - std::lgamma(b) +
               a * std::log(x) + b * std::log1p(-x)) /
      a;
  // 1 / (1 + d1 / (1 + d2 / (1 + ...))), with
  // d(2m + 1) = -(a + m)(a + b + m)x / ((a + 2m)(a + 2m + 1)) and
  // d(2m) = m(b - m)x / ((a + 2m - 1)(a + 2m)).
  constexpr auto tiny = 1e-300;
  constexpr auto epsilon = 1e-15;
  auto f = tiny;
  auto c = f;
  auto d = 0.0;
  for (auto i = 0; i != 1000; ++i) {
    const auto m = static_cast<double>(i / 2);
    auto numerator = 1.0;
    if (i != 0) {
      numerator = i % 2 == 1
                      ? -(a + m) * (a + b + m) * x /
                            ((a + 2.0 * m) * (a + 2.0 * m + 1.0))
                      : m * (b - m) * x / ((a + 2.0 * m - 1.0) * (a + 2.0 * m));
    }
    d = 1.0 + numerator * d;
    d = std::abs(d) < tiny ? tiny : d;
    d = 1.0 / d;
    c = 1.0 + numerator / c;
    c = std::abs(c) < tiny ? tiny : c;
    const auto step = c * d;
    f *= step;
    if (std::abs(step - 1.0) < epsilon) {
      break;
    }
  }
  return front * f;
}

/// The probability that a variable with the F distribution of 1 and
/// freedom degrees of freedom exceeds value.
[[nodiscard]] inline auto f_tail(double value, double freedom) -> double {
  assert(value >= 0.0 and freedom > 0.0);
  return incomplete_beta(freedom / 2.0, 0.5, freedom / (freedom + value));
}

/// The probability that a variable with the F distribution of numerator
/// and denominator degrees of freedom exceeds value.
[[nodiscard]] inline auto f_tail(double value, double numerator,
                                 double denominator) -> double {
  assert(value >= 0.0 and numerator > 0.0 and denominator > 0.0);
  return incomplete_beta(denominator / 2.0, numerator / 2.0,
                         denominator / (denominator + numerator * value));
}

/// The regularized upper incomplete gamma function Q(a, x), from its
/// series where x < a + 1 and from its continued fraction, evaluated by
/// the modified Lentz method, elsewhere (DLMF 8.7.1 and 8.9.2).
[[nodiscard]] inline auto upper_incomplete_gamma(double a, double x) -> double {
  assert(a > 0.0 and x >= 0.0);
  if (x == 0.0) {
    return 1.0;
  }
  const auto front = std::exp(-x + a * std::log(x) - std::lgamma(a));
  constexpr auto epsilon = 1e-15;
  if (x < a + 1.0) {
    auto term = 1.0 / a;
    auto sum = term;
    for (auto n = 1; n != 1000; ++n) {
      term *= x / (a + n);
      sum += term;
      if (std::abs(term) < std::abs(sum) * epsilon) {
        break;
      }
    }
    return 1.0 - front * sum;
  }
  constexpr auto tiny = 1e-300;
  auto b = x + 1.0 - a;
  auto c = 1.0 / tiny;
  auto d = 1.0 / b;
  auto f = d;
  for (auto i = 1; i != 1000; ++i) {
    const auto numerator = -i * (i - a);
    b += 2.0;
    d = numerator * d + b;
    d = std::abs(d) < tiny ? tiny : d;
    c = b + numerator / c;
    c = std::abs(c) < tiny ? tiny : c;
    d = 1.0 / d;
    const auto step = c * d;
    f *= step;
    if (std::abs(step - 1.0) < epsilon) {
      break;
    }
  }
  return front * f;
}

/// A weighted least-squares fit of values as a sum of columns.
struct fit {
  std::vector<double> coefficients{};
  /// The root mean square of the residuals relative to the values.
  double relative_residual{};
  /// The sum of the squares of the relative residuals.
  double squares{};
  /// The number of values fitted and of independent columns used.
  std::size_t values{};
  std::size_t parameters{};
};

/// The smallest share of the fitted time at the largest sizes that a
/// term must contribute to count: a challenger with less does not break
/// the upper bound, and an expected term with less does not hold the
/// lower bound, however significant.
inline constexpr auto minimum_share = 0.10;

/// How a point's samples changed over a run, in the order taken: the z
/// of Mann and Kendall's test for a monotonic trend, with a continuity
/// correction and without one for ties, which only makes it smaller, and
/// the change over the run by the slope of Theil and Sen, the median of
/// the slopes between every two samples, relative to the median sample.
struct trend {
  double z{};
  double change{};
};

/// The trend of samples in the order taken, at least two of them.
[[nodiscard]] inline auto trend_of(std::span<const double> samples) -> trend {
  assert(samples.size() >= 2);
  auto score = 0.0;
  auto slopes = std::vector<double>{};
  for (auto i = std::size_t{0}; i != samples.size(); ++i) {
    for (auto j = i + 1; j != samples.size(); ++j) {
      if (samples[j] > samples[i]) {
        score += 1.0;
      } else if (samples[j] < samples[i]) {
        score -= 1.0;
      }
      slopes.push_back((samples[j] - samples[i]) / static_cast<double>(j - i));
    }
  }
  const auto count = static_cast<double>(samples.size());
  const auto variance = count * (count - 1.0) * (2.0 * count + 5.0) / 18.0;
  const auto corrected = score == 0.0 ? 0.0 : score - std::copysign(1.0, score);
  return trend{.z = corrected / std::sqrt(variance),
               .change = median(std::span<const double>{slopes}) *
                         (count - 1.0) / median(samples)};
}

/// How a point's samples in one stage of a run differ from those in the
/// stage before: the z of Mann and Whitney's test, counting ties as
/// half, and the change of the median relative to the median of both.
/// Both stages must have samples.
[[nodiscard]] inline auto shift_of(std::span<const double> before,
                                   std::span<const double> after) -> trend {
  assert(not before.empty() and not after.empty());
  auto score = 0.0;
  for (const auto a : before) {
    for (const auto b : after) {
      score += b > a ? 1.0 : b == a ? 0.5 : 0.0;
    }
  }
  const auto first = static_cast<double>(before.size());
  const auto second = static_cast<double>(after.size());
  const auto mean = first * second / 2.0;
  const auto variance = first * second * (first + second + 1.0) / 12.0;
  auto both = std::vector<double>(before.begin(), before.end());
  both.insert(both.end(), after.begin(), after.end());
  return trend{.z = (score - mean) / std::sqrt(variance),
               .change = (median(after) - median(before)) /
                         median(std::span<const double>{both})};
}

/// Whether a point's samples did not settle: they trend, or shift
/// between stages, significant at significance_level divided among the
/// compared trends and shifts of a test on both sides, and changed by
/// at least minimum_share.  A test of 513 points, each compared at
/// 0.001, would find a trend by chance in about every other run.  A
/// computer whose speed drifts a little over a long run makes trends
/// significant that change nothing that matters.
[[nodiscard]] inline auto unsettled(const trend& _trend, std::size_t compared)
    -> bool {
  assert(compared >= 1);
  return std::erfc(std::abs(_trend.z) / std::numbers::sqrt2) <
             significance_level / static_cast<double>(compared) and
         std::abs(_trend.change) >= minimum_share;
}

/// The relative noise of the values a check fits: a variance, at least
/// minimum_relative_residual squared, estimated with some degrees of
/// freedom, or known when they are infinite.
struct noise {
  double variance{};
  double freedom{std::numeric_limits<double>::infinity()};
};

/// The relative noise of the medians of samples, one list of samples
/// for each point, each with at least 2 samples.  The standard deviation
/// of the samples of a point is estimated as 1.4826 times their median
/// absolute deviation, and the variance of their median as pi/2 times
/// that variance over their number, as for normally distributed samples;
/// relative to the median, the variances are pooled with the number of
/// samples less one of each point as degrees of freedom.
[[nodiscard]] inline auto noise_of_medians(
    std::span<const std::vector<double>> samples) -> noise {
  constexpr auto deviation_per_mad = 1.4826;
  constexpr auto half_pi = 1.5707963267948966;
  auto weighted = 0.0;
  auto freedom = 0.0;
  for (const auto& point : samples) {
    assert(point.size() >= 2);
    const auto values = std::span<const double>{point};
    const auto count = static_cast<double>(point.size());
    const auto relative_deviation =
        deviation_per_mad * median_absolute_deviation(values) / median(values);
    weighted += (count - 1.0) * half_pi * relative_deviation *
                relative_deviation / count;
    freedom += count - 1.0;
  }
  return noise{.variance = weighted / freedom, .freedom = freedom};
}

/// The probability that noise alone makes larger, a fit with one more
/// column than smaller, improve on it by as much as it does in the
/// direction of a positive coefficient: one half of the tail of the
/// reduction of the squares over the noise variance, by the chi-squared
/// distribution of 1 degree of freedom for known noise and by the F
/// distribution of 1 and _noise.freedom degrees of freedom otherwise.
[[nodiscard]] inline auto improvement_probability(const fit& larger,
                                                  const fit& smaller,
                                                  const noise& _noise)
    -> double {
  const auto variance = std::max(
      _noise.variance, minimum_relative_residual * minimum_relative_residual);
  const auto value = (smaller.squares - larger.squares) / variance;
  if (value <= 0.0) {
    return 1.0;
  }
  if (std::isinf(_noise.freedom)) {
    return std::erfc(std::sqrt(value / 2.0)) / 2.0;
  }
  return f_tail(value, _noise.freedom) / 2.0;
}

/// The probability that noise alone makes a fit with terms more columns
/// reduce the squares by reduction or more, in any direction: the tail
/// of the reduction over the noise variance, by the chi-squared
/// distribution of terms degrees of freedom for known noise and by the
/// F distribution of terms and _noise.freedom degrees of freedom
/// otherwise.
[[nodiscard]] inline auto reduction_probability(double reduction,
                                                std::size_t terms,
                                                const noise& _noise) -> double {
  assert(terms >= 1);
  const auto variance = std::max(
      _noise.variance, minimum_relative_residual * minimum_relative_residual);
  const auto value = reduction / variance;
  if (value <= 0.0) {
    return 1.0;
  }
  const auto count = static_cast<double>(terms);
  if (std::isinf(_noise.freedom)) {
    return upper_incomplete_gamma(count / 2.0, value / 2.0);
  }
  return f_tail(value / count, count, _noise.freedom);
}

/// Fits values as a sum of the columns times coefficients, minimizing
/// the residuals relative to the values, by modified Gram-Schmidt.  A
/// column that depends on the earlier ones gets the coefficient 0.
[[nodiscard]] inline auto least_squares(
    const std::vector<std::vector<double>>& columns,
    std::span<const double> values) -> fit {
  const auto rows = values.size();
  const auto count = columns.size();
  auto q = std::vector<std::vector<double>>(count, std::vector<double>(rows));
  auto r = std::vector<std::vector<double>>(count, std::vector<double>(count));
  auto used = std::vector<bool>(count);
  auto y = std::vector<double>(rows, 1.0);

  for (auto j = std::size_t{0}; j != count; ++j) {
    auto norm = 0.0;
    for (auto i = std::size_t{0}; i != rows; ++i) {
      q[j][i] = columns[j][i] / values[i];
      norm = std::max(norm, std::abs(q[j][i]));
    }
    if (norm == 0.0) {
      continue;
    }
    for (auto k = std::size_t{0}; k != j; ++k) {
      if (not used[k]) {
        continue;
      }
      auto dot = 0.0;
      for (auto i = std::size_t{0}; i != rows; ++i) {
        dot += q[k][i] * q[j][i];
      }
      r[k][j] = dot;
      for (auto i = std::size_t{0}; i != rows; ++i) {
        q[j][i] -= dot * q[k][i];
      }
    }
    auto length = 0.0;
    for (auto i = std::size_t{0}; i != rows; ++i) {
      length += q[j][i] * q[j][i];
    }
    length = std::sqrt(length);
    // A column that is, within rounding, a combination of the earlier
    // ones adds nothing.
    constexpr auto dependent = 1e-9;
    auto scale = 0.0;
    for (auto i = std::size_t{0}; i != rows; ++i) {
      scale = std::max(scale, std::abs(columns[j][i] / values[i]));
    }
    if (length <= dependent * scale * std::sqrt(static_cast<double>(rows))) {
      continue;
    }
    for (auto i = std::size_t{0}; i != rows; ++i) {
      q[j][i] /= length;
    }
    r[j][j] = length;
    used[j] = true;
  }

  auto projections = std::vector<double>(count);
  for (auto j = std::size_t{0}; j != count; ++j) {
    if (not used[j]) {
      continue;
    }
    auto dot = 0.0;
    for (auto i = std::size_t{0}; i != rows; ++i) {
      dot += q[j][i] * y[i];
    }
    projections[j] = dot;
    for (auto i = std::size_t{0}; i != rows; ++i) {
      y[i] -= dot * q[j][i];
    }
  }

  auto result = fit{.coefficients = std::vector<double>(count)};
  for (auto j = count; j-- != 0;) {
    if (not used[j]) {
      continue;
    }
    auto sum = projections[j];
    for (auto k = j + 1; k != count; ++k) {
      if (used[k]) {
        sum -= r[j][k] * result.coefficients[k];
      }
    }
    result.coefficients[j] = sum / r[j][j];
  }

  auto squares = 0.0;
  for (const auto residual : y) {
    squares += residual * residual;
  }
  result.relative_residual = std::sqrt(squares / static_cast<double>(rows));
  result.squares = squares;
  result.values = rows;
  result.parameters = static_cast<std::size_t>(std::ranges::count(used, true));
  return result;
}

/// The slope of log value against log size over the larger half of the
/// sizes, at least 3, by ordinary least squares: the degree of growth
/// at large sizes, reported beside a one-size check.
[[nodiscard]] inline auto slope(std::span<const double> sizes,
                                std::span<const double> values) -> double {
  assert(sizes.size() == values.size() and sizes.size() >= 3);
  auto order = std::vector<std::size_t>(sizes.size());
  for (auto i = std::size_t{0}; i != order.size(); ++i) {
    order[i] = i;
  }
  std::ranges::sort(order, {}, [&sizes](std::size_t i) { return sizes[i]; });
  const auto count = std::max(std::size_t{3}, (sizes.size() + 1) / 2);
  const auto upper = std::span{order}.last(count);
  auto mean_x = 0.0;
  auto mean_y = 0.0;
  for (const auto i : upper) {
    mean_x += std::log(sizes[i]);
    mean_y += std::log(values[i]);
  }
  mean_x /= static_cast<double>(count);
  mean_y /= static_cast<double>(count);
  auto sxy = 0.0;
  auto sxx = 0.0;
  for (const auto i : upper) {
    const auto x = std::log(sizes[i]) - mean_x;
    sxy += x * (std::log(values[i]) - mean_y);
    sxx += x * x;
  }
  return sxy / sxx;
}

/// The degree of a class in a term: constant 0, linear 1, quadratic 2,
/// polynomial the term's degree.  Logarithmic and linearithmic lie just
/// above 0 and 1.
[[nodiscard]] inline auto degree_of(growth _growth, const term& _term)
    -> double {
  switch (_growth) {
    case growth::constant:
    case growth::logarithmic:
      return 0.0;
    case growth::linear:
    case growth::linearithmic:
      return 1.0;
    case growth::quadratic:
      return 2.0;
    case growth::polynomial:
      return _term.degree();
  }
  return 0.0;
}

/// A term with the class of size i replaced by a polynomial of a whole
/// degree, quadratic for 2.
[[nodiscard]] inline auto with_degree(term _term, std::size_t i, int degree)
    -> term {
  if (degree == 2) {
    _term.classes[i] = growth::quadratic;
    return _term;
  }
  _term.classes[i] = growth::polynomial;
  _term.exponent = power{static_cast<double>(degree)};
  return _term;
}

/// The term with the class of size i one step lower: its leading
/// lower-order term, or nothing below constant.  The classes, in order,
/// are 1, log N, N, N log N, N^2, N^3 and on, and a power N^p lies
/// between them by its degree.
[[nodiscard]] inline auto lower_neighbour(const term& _term, std::size_t i)
    -> std::optional<term> {
  auto result = _term;
  switch (_term.classes[i]) {
    case growth::constant:
      return std::nullopt;
    case growth::logarithmic:
      result.classes[i] = growth::constant;
      return result;
    case growth::linear:
      result.classes[i] = growth::logarithmic;
      return result;
    case growth::linearithmic:
      result.classes[i] = growth::linear;
      return result;
    case growth::quadratic:
      result.classes[i] = growth::linearithmic;
      return result;
    case growth::polynomial:
      break;
  }
  const auto degree = degree_of(growth::polynomial, _term);
  if (degree <= 1.0) {
    result.classes[i] = growth::logarithmic;
    return result;
  }
  if (degree <= 2.0) {
    result.classes[i] = growth::linearithmic;
    return result;
  }
  return with_degree(_term, i, static_cast<int>(std::ceil(degree)) - 1);
}

/// The term with the class of size i one step higher, on the same order
/// as lower_neighbour.
[[nodiscard]] inline auto upper_neighbour(const term& _term, std::size_t i)
    -> term {
  auto result = _term;
  switch (_term.classes[i]) {
    case growth::constant:
      result.classes[i] = growth::logarithmic;
      return result;
    case growth::logarithmic:
      result.classes[i] = growth::linear;
      return result;
    case growth::linear:
      result.classes[i] = growth::linearithmic;
      return result;
    case growth::linearithmic:
      result.classes[i] = growth::quadratic;
      return result;
    case growth::quadratic:
      return with_degree(_term, i, 3);
    case growth::polynomial:
      break;
  }
  const auto degree = degree_of(growth::polynomial, _term);
  if (degree < 1.0) {
    result.classes[i] = growth::linear;
    return result;
  }
  if (degree == 1.0) {
    result.classes[i] = growth::linearithmic;
    return result;
  }
  if (degree < 2.0) {
    result.classes[i] = growth::quadratic;
    return result;
  }
  return with_degree(_term, i, static_cast<int>(std::floor(degree)) + 1);
}

/// The value of a term at a point, one value for each size.
[[nodiscard]] inline auto value_at(const std::vector<double>& point,
                                   const term& _term) -> double {
  assert(point.size() == _term.classes.size());
  auto value = 1.0;
  for (auto i = std::size_t{0}; i != point.size(); ++i) {
    value *= evaluate(_term.classes[i], point[i], _term.degree());
  }
  return value;
}

/// The values of a term at points.
[[nodiscard]] inline auto column_of(
    const std::vector<std::vector<double>>& points, const term& _term)
    -> std::vector<double> {
  auto result = std::vector<double>{};
  for (const auto& point : points) {
    result.push_back(value_at(point, _term));
  }
  return result;
}

/// Whether a term is constant in every size.
[[nodiscard]] inline auto all_constant(const term& _term) -> bool {
  return std::ranges::all_of(_term.classes, [](growth _growth) {
    return _growth == growth::constant;
  });
}

/// The terms a check fits and compares for an expected complexity.
struct model {
  /// The expected terms, the terms they dominate, then a constant.
  std::vector<term> fitted{};
  /// The number of expected terms at the start of fitted.
  std::size_t expected{};
  /// The terms that break the upper bound if they count.
  std::vector<term> challengers{};
};

/// The model of expected terms in some number of sizes.  A term
/// dominates itself with some of its classes replaced by constant, as
/// the cost of entering an inner loop, and with the class of one size
/// one step lower, its leading lower-order term, such as N under N log N.
/// A challenger is an expected term with the class of one size one step
/// higher, or the product of all sizes.
[[nodiscard]] inline auto model_of(const std::vector<term>& expected,
                                   std::size_t dimensions) -> model {
  auto result = model{.fitted = expected, .expected = expected.size()};
  const auto fitted = [&result](const term& _term) {
    return std::ranges::find(result.fitted, _term) != result.fitted.end();
  };
  // Theta of a product allows the products of fewer of its factors, which
  // it dominates since every factor is at least 1.
  for (const auto& _term : expected) {
    assert(_term.classes.size() == dimensions);
    for (auto subset = std::size_t{1}; subset != (std::size_t{1} << dimensions);
         ++subset) {
      auto lower = _term;
      for (auto i = std::size_t{0}; i != dimensions; ++i) {
        if ((subset >> i) & 1) {
          lower.classes[i] = growth::constant;
        }
      }
      if (not all_constant(lower) and not fitted(lower)) {
        result.fitted.push_back(lower);
      }
    }
  }
  // Theta also allows lower-order terms in each size.
  for (const auto& _term : expected) {
    for (auto i = std::size_t{0}; i != dimensions; ++i) {
      const auto lower = lower_neighbour(_term, i);
      if (lower and not all_constant(*lower) and not fitted(*lower)) {
        result.fitted.push_back(*lower);
      }
    }
  }
  auto constant_term = term{growth::constant};
  constant_term.classes.assign(dimensions, growth::constant);
  result.fitted.push_back(constant_term);

  for (const auto& _term : expected) {
    for (auto i = std::size_t{0}; i != dimensions; ++i) {
      const auto higher = upper_neighbour(_term, i);
      if (not fitted(higher) and
          std::ranges::find(result.challengers, higher) ==
              result.challengers.end()) {
        result.challengers.push_back(higher);
      }
    }
  }
  if (dimensions >= 2) {
    auto product = term{growth::linear};
    product.classes.assign(dimensions, growth::linear);
    if (not fitted(product) and
        std::ranges::find(result.challengers, product) ==
            result.challengers.end()) {
      result.challengers.push_back(product);
    }
  }
  return result;
}

/// The level at which each of count comparisons of one check is
/// significant: significance_level divided among them.
[[nodiscard]] inline auto level_of(std::size_t count) -> double {
  return significance_level /
         static_cast<double>(std::max(count, std::size_t{1}));
}

/// The number of expected terms whose lower bound a check compares: all
/// but those constant in every size, which count as present.
[[nodiscard]] inline auto compared_terms(const model& _model) -> std::size_t {
  return static_cast<std::size_t>(std::ranges::count_if(
      _model.fitted.begin(),
      _model.fitted.begin() + static_cast<std::ptrdiff_t>(_model.expected),
      [](const term& _term) { return not all_constant(_term); }));
}

/// Whether values measured at points satisfy an expected complexity, a
/// sum of terms, as an upper bound and as a lower bound.
struct bounds {
  bool upper{};
  bool lower{};
  double relative_residual{};
  /// The challenger term that broke the upper bound, or else the one that
  /// fits best, if any, with its share and probability.
  std::optional<term> challenger{};
  double challenger_share{};
  double challenger_probability{1.0};
  /// The expected term that broke the lower bound, if any.
  std::optional<term> missing{};
};

/// Checks expected terms against values measured at points, each point
/// giving one value for each size, with one or several sizes alike, by
/// fitting the terms of model_of.  A term's share is its part of the
/// fitted value where every size is at its largest.  A term is
/// significant when improvement_probability, at level_of the number of
/// terms compared, says noise alone would rarely make it improve the fit
/// as much.  The upper bound holds when no challenger is significant with
/// a positive coefficient and minimum_share.  The lower bound holds when
/// every expected term is significant against the fit without it, with a
/// positive coefficient and minimum_share.  The points must outnumber the
/// fitted terms and a challenger.
[[nodiscard]] inline auto check(const std::vector<std::vector<double>>& points,
                                std::span<const double> values,
                                const std::vector<term>& expected,
                                const noise& _noise = {},
                                std::span<const std::vector<double>> extra = {})
    -> bounds {
  assert(not points.empty() and points.size() == values.size());
  const auto dimensions = points.front().size();
  const auto _model = model_of(expected, dimensions);

  auto columns = std::vector<std::vector<double>>{};
  for (const auto& _term : _model.fitted) {
    columns.push_back(column_of(points, _term));
  }
  const auto terms = columns.size();
  columns.insert(columns.end(), extra.begin(), extra.end());
  assert(columns.size() + 1 < points.size());
  const auto expected_fit = least_squares(columns, values);

  auto result = bounds{.upper = true,
                       .lower = true,
                       .relative_residual = expected_fit.relative_residual};

  // The point where every size is at its largest.
  auto largest = points.front();
  for (const auto& point : points) {
    for (auto i = std::size_t{0}; i != dimensions; ++i) {
      largest[i] = std::max(largest[i], point[i]);
    }
  }
  // The extra columns count at the measured point with the largest
  // product of sizes.
  const auto largest_index = static_cast<std::size_t>(
      std::ranges::max_element(points, {},
                               [](const std::vector<double>& point) {
                                 return std::accumulate(point.begin(),
                                                        point.end(), 1.0,
                                                        std::multiplies{});
                               }) -
      points.begin());
  // The share of coefficient j of a fit of the fitted terms, the extra
  // columns and then the challenger, if any.
  const auto share = [&](const fit& _fit, const std::optional<term>& challenger,
                         std::size_t j) {
    const auto value = [&](std::size_t k) {
      if (k < terms) {
        return value_at(largest, _model.fitted[k]);
      }
      if (k < terms + extra.size()) {
        return extra[k - terms][largest_index];
      }
      return value_at(largest, *challenger);
    };
    auto total = 0.0;
    for (auto k = std::size_t{0}; k != _fit.coefficients.size(); ++k) {
      total += _fit.coefficients[k] * value(k);
    }
    return _fit.coefficients[j] * value(j) / total;
  };

  const auto challenger_level = level_of(_model.challengers.size());
  auto best_squares = std::numeric_limits<double>::infinity();
  for (const auto& challenger : _model.challengers) {
    auto with_challenger = columns;
    with_challenger.push_back(column_of(points, challenger));
    const auto challenger_fit = least_squares(with_challenger, values);
    if (challenger_fit.coefficients.back() <= 0.0) {
      continue;
    }
    const auto challenger_share = share(challenger_fit, challenger,
                                        challenger_fit.coefficients.size() - 1);
    const auto probability =
        improvement_probability(challenger_fit, expected_fit, _noise);
    // The challenger reported is the one that fits best among those that
    // break the upper bound, or among all if none does.
    const auto breaks =
        probability < challenger_level and challenger_share >= minimum_share;
    const auto better = challenger_fit.squares < best_squares;
    if ((breaks and (result.upper or better)) or (result.upper and better)) {
      result.upper = result.upper and not breaks;
      result.challenger = challenger;
      result.challenger_share = challenger_share;
      result.challenger_probability = probability;
      best_squares = challenger_fit.squares;
    }
  }

  const auto expected_level = level_of(compared_terms(_model));
  for (auto j = std::size_t{0}; j != _model.expected; ++j) {
    if (all_constant(_model.fitted[j])) {
      continue;
    }
    auto without = columns;
    without.erase(without.begin() + static_cast<std::ptrdiff_t>(j));
    const auto without_fit = least_squares(without, values);
    if (expected_fit.coefficients[j] <= 0.0 or
        share(expected_fit, std::nullopt, j) < minimum_share or
        improvement_probability(expected_fit, without_fit, _noise) >=
            expected_level) {
      result.lower = false;
      result.missing = _model.fitted[j];
      break;
    }
  }

  return result;
}

/// The z with probability p that a standard normal variable exceeds it,
/// for p in (0, 1/2], by bisection on std::erfc.
[[nodiscard]] inline auto normal_quantile(double p) -> double {
  assert(p > 0.0 and p <= 0.5);
  auto low = 0.0;
  auto high = 40.0;
  for (auto i = 0; i != 200; ++i) {
    const auto middle = (low + high) / 2.0;
    if (std::erfc(middle / std::sqrt(2.0)) / 2.0 > p) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return (low + high) / 2.0;
}

/// The probability with which a check finds a term that counts, as
/// decidable requires it.
inline constexpr auto decision_power = 0.9;

/// Whether a check at points could decide its bounds, from the terms
/// alone, before anything is measured.  For the upper bound, the values
/// are the expected terms, each 1 at the largest point, plus a challenger
/// with minimum_share of the sum there, and the fit without the
/// challenger must find it.  For the lower bound, the values are the
/// expected terms alone, and the fit without each compared expected term
/// must find that term.  A term is found when the squares of the fit
/// without it, over the noise variance minimum_relative_residual
/// squared, reach the square of the sum of the normal quantiles of the
/// level and of 1 - decision_power: then a check finds it with
/// probability decision_power.
[[nodiscard]] inline auto decidable(
    const std::vector<std::vector<double>>& points,
    const std::vector<term>& expected,
    std::span<const std::vector<double>> extra = {}) -> bool {
  assert(not points.empty());
  const auto dimensions = points.front().size();
  const auto _model = model_of(expected, dimensions);
  if (_model.fitted.size() + extra.size() + 1 >= points.size()) {
    return false;
  }
  auto largest = points.front();
  for (const auto& point : points) {
    for (auto i = std::size_t{0}; i != dimensions; ++i) {
      largest[i] = std::max(largest[i], point[i]);
    }
  }
  const auto expected_terms = std::vector<term>(
      _model.fitted.begin(),
      _model.fitted.begin() + static_cast<std::ptrdiff_t>(_model.expected));
  // The values of the expected terms, each 1 at the largest point.
  auto expected_values = std::vector<double>(points.size());
  for (const auto& _term : expected_terms) {
    const auto scale = value_at(largest, _term);
    for (auto i = std::size_t{0}; i != points.size(); ++i) {
      expected_values[i] += value_at(points[i], _term) / scale;
    }
  }
  const auto noise_squares =
      minimum_relative_residual * minimum_relative_residual;
  const auto found = [&](const std::vector<term>& fitted,
                         std::span<const double> values, double level) {
    auto columns = std::vector<std::vector<double>>{};
    for (const auto& _term : fitted) {
      columns.push_back(column_of(points, _term));
    }
    columns.insert(columns.end(), extra.begin(), extra.end());
    const auto needed =
        normal_quantile(level) + normal_quantile(1.0 - decision_power);
    return least_squares(columns, values).squares / noise_squares >=
           needed * needed;
  };

  const auto challenger_level = level_of(_model.challengers.size());
  const auto total = static_cast<double>(expected_terms.size());
  for (const auto& challenger : _model.challengers) {
    const auto amount = minimum_share / (1.0 - minimum_share) * total /
                        value_at(largest, challenger);
    auto values = expected_values;
    for (auto i = std::size_t{0}; i != points.size(); ++i) {
      values[i] += amount * value_at(points[i], challenger);
    }
    if (not found(_model.fitted, values, challenger_level)) {
      return false;
    }
  }
  const auto expected_level = level_of(compared_terms(_model));
  for (auto j = std::size_t{0}; j != _model.expected; ++j) {
    if (all_constant(_model.fitted[j])) {
      continue;
    }
    auto others = _model.fitted;
    others.erase(others.begin() + static_cast<std::ptrdiff_t>(j));
    if (not found(others, expected_values, expected_level)) {
      return false;
    }
  }
  return true;
}

/// How a computation reaches its records, which decides the misses of a
/// level of memory past its breakpoint with least recently used
/// replacement: each record as likely, as in hashed lookups, repeated
/// scans, or searches that halve their range, as binary search, tree
/// search and quicksort.
enum class access_pattern { uniform, cyclic, halving };

[[nodiscard]] constexpr auto to_string(access_pattern _pattern)
    -> std::string_view {
  switch (_pattern) {
    case access_pattern::uniform:
      return "uniform";
    case access_pattern::cyclic:
      return "cyclic";
    case access_pattern::halving:
      return "halving";
  }
  return "";
}

/// A dynamic table that grows by a factor when full and copies its
/// records each time, as in Cormen, Leiserson, Rivest and Stein, section
/// 17.4, with the factors to choose among.
struct table_expansion {
  std::vector<double> factors{1.5, 2.0};
};

/// A periodic fluctuation of period 1 in the logarithm of N to a base,
/// as Flajolet and Golin found in mergesort, fitted by the sine and
/// cosine of each harmonic up to harmonics.
struct fourier_fluctuation {
  double base = 2.0;
  std::size_t harmonics = 1;
};

/// The model of the cost of a call: the expected terms, the first of
/// which leads, with the terms they dominate, any periodic fluctuations,
/// and the access pattern of its memory terms, one for each level of
/// memory, if any.  Trimming is the least share of the points beside a
/// breakpoint, below it, above it and between it and the next, as in
/// Bai and Perron, who tabulate 0.05 to 0.25.  Near the edge of the
/// sizes, a memory term covers almost every point and takes the place of
/// the expected terms.  The most estimated levels are the most a fit
/// chooses when the levels are not given: free hinges in a convex sum
/// could take up a challenger.
struct cost_model {
  std::vector<term> expected{};
  std::optional<table_expansion> expansion{};
  std::optional<fourier_fluctuation> fluctuation{};
  std::optional<access_pattern> access{};
  double trimming = 0.15;
  std::size_t most_estimated_levels = 3;
};

/// The records a table that grows from capacity 1 by factor, to at least
/// one more, copies in reaching n records: the sum of its capacities
/// below n.
[[nodiscard]] inline auto expansion_copies(double n, double factor) -> double {
  auto capacity = 1.0;
  auto copies = 0.0;
  while (capacity < n) {
    copies += capacity;
    capacity = std::max(capacity + 1.0, std::floor(capacity * factor));
  }
  return copies;
}

/// The misses of a call of n records past a level's breakpoint psi, in
/// units of the leading term's value at n: the leading term times 1 -
/// psi / n for uniform access, the leading term for cyclic access, and
/// the leading term over log2 n times log2(n / psi) for halving access.
/// Below psi there are none.
[[nodiscard]] inline auto misses(access_pattern _pattern, double n, double psi,
                                 double leading) -> double {
  if (n <= psi) {
    return 0.0;
  }
  switch (_pattern) {
    case access_pattern::uniform:
      return leading * (1.0 - psi / n);
    case access_pattern::cyclic:
      return leading;
    case access_pattern::halving:
      return leading / std::log2(n) * std::log2(n / psi);
  }
  return 0.0;
}

/// The F with probability p that a variable with the F distribution of
/// numerator and denominator degrees of freedom exceeds it, by bisection
/// on f_tail.
[[nodiscard]] inline auto f_quantile(double p, double numerator,
                                     double denominator) -> double {
  assert(p > 0.0 and p < 1.0);
  auto low = 0.0;
  auto high = 1.0;
  while (f_tail(high, numerator, denominator) > p) {
    high *= 2.0;
  }
  for (auto i = 0; i != 200; ++i) {
    const auto middle = (low + high) / 2.0;
    if (f_tail(middle, numerator, denominator) > p) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return (low + high) / 2.0;
}

/// The range in which a level's breakpoint may lie, in records: at most
/// the level's memory over the bytes of a record, since a structure
/// keeps at least its records.
struct breakpoint_bounds {
  double lower{};
  double upper{};
};

/// A level's breakpoint psi, the N at which it fills, with its interval,
/// or none when the fit puts it at a bound or with a negative
/// coefficient, and so does not identify it.
struct breakpoint {
  std::optional<double> psi{};
  double lower{};
  double upper{};
};

/// A fit of a cost model: the least squares fit at the breakpoints, the
/// breakpoint of each level fitted, the factor of the table expansion
/// chosen, the columns of the fluctuations and the memory terms, which a
/// check fits beside the expected terms, and the fitted value at each
/// size.
struct cost_fit {
  fit linear{};
  std::vector<breakpoint> breakpoints{};
  std::optional<double> growth_factor{};
  std::vector<std::vector<double>> extra_columns{};
  std::vector<double> fitted{};
};

/// Fits a cost model to values at one-size points, sizes in increasing
/// order.  The table expansion's factor is the one with the smaller
/// squares.  Each level's breakpoint is searched over the geometric
/// means of neighbouring sizes within its bounds, the profile, level by
/// level and then again with the others at theirs, where its term's
/// coefficient is at least 0, and with trimming of the points beside it.
/// A breakpoint whose best candidate is the first or last within its
/// bounds and trimming, or whose term does not improve the
/// fit significantly at level_of the number of candidates, is not
/// identified, and its term left out: a breakpoint exists only if its
/// term does, so that searching it finds an improvement by chance at
/// some candidate (Davies).  Its interval is the candidates whose
/// squares stay within those of the best times 1 + F / (n - p), F at
/// significance_level, as for nonlinear least squares (Bates and
/// Watts).  With no bounds, the fit adds levels between the smallest and
/// largest size one at a time, up to the model's most_estimated_levels, while every
/// level is identified, as in the sequential tests of Bai and Perron.
[[nodiscard]] inline auto fit_cost(const cost_model& _model,
                                   std::span<const double> sizes,
                                   std::span<const double> values,
                                   std::span<const breakpoint_bounds> bounds,
                                   const noise& _noise = {}) -> cost_fit {
  assert(not _model.expected.empty() and sizes.size() == values.size());
  const auto n = sizes.size();
  auto points = std::vector<std::vector<double>>{};
  for (const auto size : sizes) {
    points.push_back({size});
  }
  auto base = std::vector<std::vector<double>>{};
  for (const auto& _term : model_of(_model.expected, 1).fitted) {
    base.push_back(column_of(points, _term));
  }
  const auto leading = column_of(points, _model.expected.front());

  auto result = cost_fit{};
  auto extra = std::vector<std::vector<double>>{};
  if (_model.expansion) {
    auto best = std::numeric_limits<double>::infinity();
    auto best_column = std::vector<double>{};
    for (const auto factor : _model.expansion->factors) {
      auto column = std::vector<double>{};
      for (const auto size : sizes) {
        column.push_back(expansion_copies(size, factor));
      }
      auto columns = base;
      columns.push_back(column);
      if (const auto squares = least_squares(columns, values).squares;
          squares < best) {
        best = squares;
        best_column = column;
        result.growth_factor = factor;
      }
    }
    extra.push_back(best_column);
  }
  if (_model.fluctuation) {
    constexpr auto two_pi = 2.0 * std::numbers::pi;
    for (auto k = std::size_t{1}; k <= _model.fluctuation->harmonics; ++k) {
      auto sine = std::vector<double>{};
      auto cosine = std::vector<double>{};
      for (auto i = std::size_t{0}; i != n; ++i) {
        const auto phase = two_pi * static_cast<double>(k) *
                           std::log(sizes[i]) /
                           std::log(_model.fluctuation->base);
        sine.push_back(leading[i] * std::sin(phase));
        cosine.push_back(leading[i] * std::cos(phase));
      }
      extra.push_back(sine);
      extra.push_back(cosine);
    }
  }

  const auto columns_with = [&](std::span<const std::vector<double>> memory) {
    auto columns = base;
    columns.insert(columns.end(), extra.begin(), extra.end());
    columns.insert(columns.end(), memory.begin(), memory.end());
    return columns;
  };
  const auto memory_column = [&](double psi) {
    auto column = std::vector<double>{};
    for (auto i = std::size_t{0}; i != n; ++i) {
      column.push_back(misses(*_model.access, sizes[i], psi, leading[i]));
    }
    return column;
  };
  // The points beside a breakpoint, at least 1, and the points below a
  // breakpoint.
  const auto least = std::max(
      std::size_t{1}, static_cast<std::size_t>(
                          std::ceil(_model.trimming * static_cast<double>(n))));
  const auto below = [&](double psi) {
    return static_cast<std::size_t>(std::ranges::lower_bound(sizes, psi) -
                                    sizes.begin());
  };
  // The candidates within range with at least first and at most last
  // points below them.
  const auto candidates_within = [&](const breakpoint_bounds& range,
                                     std::size_t first, std::size_t last) {
    auto candidates = std::vector<double>{};
    for (auto i = std::max(first, std::size_t{1}); i < n and i <= last; ++i) {
      const auto candidate = std::sqrt(sizes[i - 1] * sizes[i]);
      if (candidate >= range.lower and candidate <= range.upper) {
        candidates.push_back(candidate);
      }
    }
    return candidates;
  };

  // The fit with the levels of bounds: the breakpoints, the squares and
  // the memory columns of those identified.
  struct levels_fit {
    std::vector<breakpoint> breakpoints{};
    std::vector<std::vector<double>> memory{};
    fit linear{};
  };
  const auto fit_levels = [&](std::span<const breakpoint_bounds> ranges,
                              std::vector<std::optional<double>> psis) {
    assert(psis.size() == ranges.size());
    const auto fit_at = [&](const std::vector<std::optional<double>>& at) {
      auto memory = std::vector<std::vector<double>>{};
      for (const auto& psi : at) {
        if (psi) {
          memory.push_back(memory_column(*psi));
        }
      }
      return least_squares(columns_with(memory), values);
    };
    const auto nonnegative = [&](const fit& _fit) {
      return std::ranges::all_of(
          std::span{_fit.coefficients}.last(
              static_cast<std::size_t>(std::ranges::count_if(
                  psis, [](const auto& psi) { return psi.has_value(); }))),
          [](double coefficient) { return coefficient >= 0.0; });
    };
    auto result_breakpoints = std::vector<breakpoint>(ranges.size());
    for (auto pass = 0; pass != 2; ++pass) {
      for (auto j = std::size_t{0}; j != ranges.size(); ++j) {
        // The breakpoints stay in order of their levels, with least
        // points beside each.
        auto first = least;
        auto last = n - std::min(n, least);
        for (auto earlier = j; earlier-- != 0;) {
          if (psis[earlier]) {
            first = std::max(first, below(*psis[earlier]) + least);
            break;
          }
        }
        for (auto later = j + 1; later < ranges.size(); ++later) {
          if (psis[later]) {
            const auto under = below(*psis[later]);
            last = std::min(last, under - std::min(under, least));
            break;
          }
        }
        const auto candidates = candidates_within(ranges[j], first, last);
        auto squares = std::vector<double>(
            candidates.size(), std::numeric_limits<double>::infinity());
        for (auto c = std::size_t{0}; c != candidates.size(); ++c) {
          psis[j] = candidates[c];
          if (const auto _fit = fit_at(psis); nonnegative(_fit)) {
            squares[c] = _fit.squares;
          }
        }
        psis[j].reset();
        result_breakpoints[j] = breakpoint{};
        if (candidates.empty()) {
          continue;
        }
        const auto best = static_cast<std::size_t>(
            std::ranges::min_element(squares) - squares.begin());
        if (not std::isfinite(squares[best]) or best == 0 or
            best + 1 == candidates.size()) {
          continue;
        }
        // A breakpoint searched over the candidates improves the fit by
        // chance at one of them, so its term counts only when it is
        // significant at the level divided among them.
        const auto without = fit_at(psis);
        psis[j] = candidates[best];
        const auto _fit = fit_at(psis);
        if (improvement_probability(_fit, without, _noise) >=
            level_of(candidates.size())) {
          psis[j].reset();
          continue;
        }
        const auto freedom =
            static_cast<double>(n) - static_cast<double>(_fit.parameters) - 1.0;
        const auto allowed =
            freedom < 1.0
                ? squares[best]
                : squares[best] *
                      (1.0 +
                       f_quantile(significance_level, 1.0, freedom) / freedom);
        auto low = best;
        while (low != 0 and squares[low - 1] <= allowed) {
          --low;
        }
        auto high = best;
        while (high + 1 != candidates.size() and squares[high + 1] <= allowed) {
          ++high;
        }
        result_breakpoints[j] = breakpoint{.psi = candidates[best],
                                           .lower = candidates[low],
                                           .upper = candidates[high]};
      }
    }
    auto memory = std::vector<std::vector<double>>{};
    for (const auto& psi : psis) {
      if (psi) {
        memory.push_back(memory_column(*psi));
      }
    }
    return levels_fit{.breakpoints = result_breakpoints,
                      .memory = memory,
                      .linear = least_squares(columns_with(memory), values)};
  };

  auto chosen = levels_fit{.linear = least_squares(columns_with({}), values)};
  if (_model.access and not bounds.empty()) {
    chosen =
        fit_levels(bounds, std::vector<std::optional<double>>(bounds.size()));
  } else if (_model.access) {
    // One more level at a time, while every level is identified: the
    // levels found stay, the next is searched over every candidate with
    // least points between it and each of them, and then all are fitted
    // again in order (Bai and Perron).
    auto found = std::vector<double>{};
    for (auto levels = std::size_t{1}; levels <= _model.most_estimated_levels;
         ++levels) {
      auto best_squares = std::numeric_limits<double>::infinity();
      auto best = std::optional<double>{};
      for (const auto candidate :
           candidates_within({.lower = sizes.front(), .upper = sizes.back()},
                             least, n - std::min(n, least))) {
        const auto under = below(candidate);
        if (std::ranges::any_of(found, [&](double psi) {
              const auto other = below(psi);
              return (under > other ? under - other : other - under) < least;
            })) {
          continue;
        }
        auto memory = std::vector<std::vector<double>>{};
        for (const auto psi : found) {
          memory.push_back(memory_column(psi));
        }
        memory.push_back(memory_column(candidate));
        const auto _fit = least_squares(columns_with(memory), values);
        if (std::ranges::all_of(
                std::span{_fit.coefficients}.last(memory.size()),
                [](double coefficient) { return coefficient >= 0.0; }) and
            _fit.squares < best_squares) {
          best_squares = _fit.squares;
          best = candidate;
        }
      }
      if (not best) {
        break;
      }
      auto initial = found;
      initial.push_back(*best);
      std::ranges::sort(initial);
      const auto ranges = std::vector<breakpoint_bounds>(
          levels, {.lower = sizes.front(), .upper = sizes.back()});
      auto candidate = fit_levels(ranges, std::vector<std::optional<double>>(
                                              initial.begin(), initial.end()));
      if (std::ranges::count_if(candidate.breakpoints,
                                [](const breakpoint& point) {
                                  return point.psi.has_value();
                                }) != static_cast<std::ptrdiff_t>(levels)) {
        break;
      }
      found.clear();
      for (const auto& point : candidate.breakpoints) {
        found.push_back(*point.psi);
      }
      chosen = std::move(candidate);
    }
  }
  const auto columns = columns_with(chosen.memory);
  result.fitted.assign(n, 0.0);
  for (auto k = std::size_t{0}; k != columns.size(); ++k) {
    for (auto i = std::size_t{0}; i != n; ++i) {
      result.fitted[i] += chosen.linear.coefficients[k] * columns[k][i];
    }
  }
  result.linear = chosen.linear;
  result.breakpoints = chosen.breakpoints;
  result.extra_columns = extra;
  result.extra_columns.insert(result.extra_columns.end(), chosen.memory.begin(),
                              chosen.memory.end());
  return result;
}

/// The segments of a one-size measurement, as in segmented regression:
/// ranges of sizes, between change points, over which the cost of a
/// unit of work, the value over the expected complexity, stays
/// constant, and the sizes whose values stand apart from their
/// segment.
struct segments {
  /// The index of the first point of each segment, the first 0.
  std::vector<std::size_t> starts{};
  /// The indices of the points left out as anomalies.
  std::vector<std::size_t> anomalies{};
  /// The value of its segment's fit at each point, or 0 in a segment
  /// too short to fit.
  std::vector<double> fitted{};
};

/// Finds the segments of values measured at one-size points in
/// increasing order.  A change point splits a range in two where
/// fitting the terms of model_of to each part apart reduces the squares
/// significantly, by reduction_probability at level_of the number of
/// places tried, and the two fits differ by at least minimum_share at
/// the change point.  The parts are split again until no change point
/// counts, and each part needs two points more than the fitted terms.
/// Then a point whose value differs from its segment's fit by at least
/// minimum_share, significantly at level_of the number of points, is an
/// anomaly, unless more than a quarter of its segment's points are.
/// Anomalies stay in the fits: they are only reported.
[[nodiscard]] inline auto segments_of(
    const std::vector<std::vector<double>>& points,
    std::span<const double> values, const std::vector<term>& expected,
    const noise& _noise = {}) -> segments {
  assert(not points.empty() and points.size() == values.size());
  assert(points.front().size() == 1);
  const auto _model = model_of(expected, 1);
  const auto fitted = _model.fitted.size();
  const auto shortest_segment = fitted + 2;

  const auto fit_of = [&](std::span<const std::size_t> indices) {
    auto part = std::vector<std::vector<double>>{};
    auto part_values = std::vector<double>{};
    for (const auto i : indices) {
      part.push_back(points[i]);
      part_values.push_back(values[i]);
    }
    auto columns = std::vector<std::vector<double>>{};
    for (const auto& _term : _model.fitted) {
      columns.push_back(column_of(part, _term));
    }
    return least_squares(columns, part_values);
  };
  const auto value_of = [&](const fit& _fit, double size) {
    auto result = 0.0;
    for (auto j = std::size_t{0}; j != fitted; ++j) {
      result += _fit.coefficients[j] * value_at({size}, _model.fitted[j]);
    }
    return result;
  };
  const auto deviation = std::sqrt(std::max(
      _noise.variance, minimum_relative_residual * minimum_relative_residual));
  const auto threshold = normal_quantile(level_of(points.size()) / 2.0);
  // The fit of the points in [begin, end).
  const auto range_fit_of = [&](std::size_t begin, std::size_t end) {
    auto indices = std::vector<std::size_t>(end - begin);
    std::iota(indices.begin(), indices.end(), begin);
    return fit_of(indices);
  };

  auto starts = std::vector<std::size_t>{0};
  // Ranges still to split, as [begin, end).
  auto ranges =
      std::vector<std::pair<std::size_t, std::size_t>>{{0, points.size()}};
  while (not ranges.empty()) {
    const auto [begin, end] = ranges.back();
    ranges.pop_back();
    if (end - begin < 2 * shortest_segment) {
      continue;
    }
    const auto whole = range_fit_of(begin, end);
    const auto tried = end - begin - 2 * shortest_segment + 1;
    auto best = std::optional<std::size_t>{};
    auto best_reduction = 0.0;
    for (auto split = begin + shortest_segment; split + shortest_segment <= end;
         ++split) {
      const auto left = range_fit_of(begin, split);
      const auto right = range_fit_of(split, end);
      // The change point lies between the last size of the left part and
      // the first of the right, at their geometric mean.
      const auto change_point =
          std::sqrt(points[split - 1].front() * points[split].front());
      const auto left_value = value_of(left, change_point);
      const auto right_value = value_of(right, change_point);
      const auto change = std::abs(right_value - left_value) /
                          std::min(std::abs(left_value), std::abs(right_value));
      const auto reduction = whole.squares - left.squares - right.squares;
      if (change >= minimum_share and reduction > best_reduction) {
        best = split;
        best_reduction = reduction;
      }
    }
    if (best and reduction_probability(best_reduction, fitted, _noise) <
                     level_of(tried)) {
      starts.push_back(*best);
      ranges.emplace_back(begin, *best);
      ranges.emplace_back(*best, end);
    }
  }
  std::ranges::sort(starts);

  auto result =
      segments{.starts = starts, .fitted = std::vector<double>(points.size())};
  for (auto k = std::size_t{0}; k != starts.size(); ++k) {
    const auto end = k + 1 == starts.size() ? points.size() : starts[k + 1];
    if (end - starts[k] >= shortest_segment) {
      const auto segment_fit = range_fit_of(starts[k], end);
      auto found = std::vector<std::size_t>{};
      for (auto i = starts[k]; i != end; ++i) {
        result.fitted[i] = value_of(segment_fit, points[i].front());
        const auto relative = (values[i] - result.fitted[i]) / result.fitted[i];
        if (std::abs(relative) >= minimum_share and
            std::abs(relative) / deviation > threshold) {
          found.push_back(i);
        }
      }
      if (4 * found.size() <= end - starts[k]) {
        result.anomalies.insert(result.anomalies.end(), found.begin(),
                                found.end());
      }
    }
  }
  return result;
}

[[nodiscard]] inline auto to_string(const term& _term) -> std::string {
  auto result = std::string{"{"};
  for (auto i = std::size_t{0}; i != _term.classes.size(); ++i) {
    if (i != 0) {
      result += ", ";
    }
    result += to_string(_term.classes[i]);
    if (_term.classes[i] == growth::polynomial) {
      auto degree = std::ostringstream{};
      degree << " " << _term.degree();
      result += degree.str();
    }
  }
  return result + "}";
}

}  // namespace complexity

/// The limits within which a scaling test chooses its input sizes, one
/// value for each input size of a computation but the test duration.
/// Each input size grows by next_size from its min_input_size,
/// default_min_input_size when none is given, up to its max_input_size,
/// while the predicted time of the test, building its data included,
/// stays within max_test_duration, and the bytes of its records within
/// the memory limit.  An input size is N, the number of records, as in
/// the external-memory model of Aggarwal and Vitter.
struct limits {
  std::vector<std::size_t> min_input_size{};
  std::vector<std::size_t> max_input_size{};
  std::chrono::nanoseconds max_test_duration = std::chrono::minutes{3};
  /// The bytes of one record of each input size, if the test gives
  /// them, so that segments are reported in bytes as well as N and the
  /// memory limit applies to the test.
  std::vector<std::size_t> record_bytes{};
};

/// The size a scaling test starts from when its limits give none.
inline constexpr auto default_min_input_size = std::size_t{16};

/// The sizes in an octave at size n are sizes_per_octave_scale over
/// log2 n, but at least fewest_sizes_per_octave: 16 at 16, 8 at 256 and
/// 4 from 65536.  Small sizes, which cost little, show effects of
/// small sizes and of where a size falls in its octave, such as binary
/// search, which on an Apple M1 Max took 4.3 ns at 29 to 32 elements
/// and 11 ns at 38 to 43.  A fixed ratio falls at the same places in
/// every octave: the square root of 2 at two.
inline constexpr auto sizes_per_octave_scale = 64.0;
inline constexpr auto fewest_sizes_per_octave = 4.0;

/// The size after n: n times 2 to the power of one over the sizes in an
/// octave at n, rounded up, and at least n + 1.  The margin keeps sizes
/// that are whole within rounding from rising by 1.
[[nodiscard]] inline auto next_size(std::size_t n) -> std::size_t {
  if (n < 2) {
    return n + 1;
  }
  const auto size = static_cast<double>(n);
  const auto per_octave = std::max(fewest_sizes_per_octave,
                                   sizes_per_octave_scale / std::log2(size));
  const auto next =
      std::ceil(size * std::exp2(1.0 / per_octave) * (1.0 - 1e-12));
  constexpr auto largest = std::numeric_limits<std::size_t>::max();
  if (next >= static_cast<double>(largest)) {
    return largest;
  }
  return std::max(n + 1, static_cast<std::size_t>(next));
}

/// The bytes that the records of a scaling test's points may take at
/// once, if limited: those --benchmark-max-memory-bytes gives.  Without
/// it, the max_input_size of the test is its limit.  The test system
/// chooses it, knowing the computer and how many tests it runs at once.
[[nodiscard]] inline auto memory_limit() -> std::optional<std::size_t> {
  if (detail::cfg::benchmark_max_memory_bytes == 0) {
    return std::nullopt;
  }
  return detail::cfg::benchmark_max_memory_bytes;
}

/// The time a scaling test may take: its max_test_duration, or the seconds
/// --benchmark-max-test-duration gives if fewer.
[[nodiscard]] inline auto time_limit(
    std::chrono::nanoseconds _max_test_duration) -> std::chrono::nanoseconds {
  if (detail::cfg::benchmark_max_test_duration == 0) {
    return _max_test_duration;
  }
  return std::min(_max_test_duration,
                  std::chrono::nanoseconds{std::chrono::seconds{
                      detail::cfg::benchmark_max_test_duration}});
}

/// The bytes of the records of a point, if the limits give the bytes of
/// a record of each input size: each N times its record_bytes, summed.
/// The memory of the computation besides its records, such as the
/// allocator's, the nodes' and the inputs', is not counted.
[[nodiscard]] inline auto record_memory(
    const std::vector<std::size_t>& _point,
    const std::vector<std::size_t>& _record_bytes) -> std::optional<double> {
  if (_record_bytes.empty()) {
    return std::nullopt;
  }
  auto bytes = 0.0;
  for (auto k = std::size_t{0};
       k != std::min(_point.size(), _record_bytes.size()); ++k) {
    bytes +=
        static_cast<double>(_point[k]) * static_cast<double>(_record_bytes[k]);
  }
  return bytes;
}

/// The numbers in a list such as 131072,16777216, if it is one.
[[nodiscard]] inline auto byte_counts(std::string_view _list)
    -> std::optional<std::vector<std::size_t>> {
  auto result = std::vector<std::size_t>{};
  while (not _list.empty()) {
    auto value = std::size_t{};
    const auto [end, error] =
        std::from_chars(_list.data(), _list.data() + _list.size(), value);
    if (error != std::errc{} or value == 0) {
      return std::nullopt;
    }
    result.push_back(value);
    _list.remove_prefix(static_cast<std::size_t>(end - _list.data()));
    if (not _list.empty()) {
      if (_list.front() != ',' or _list.size() == 1) {
        return std::nullopt;
      }
      _list.remove_prefix(1);
    }
  }
  return result;
}

/// A level of the memory hierarchy as the external-memory model of
/// Aggarwal and Vitter sees it: the size of its memory and of the block
/// it moves, in bytes.  A cache's block is its line, and a translation
/// lookaside buffer's a page, with its entries' pages as its memory.
struct memory_level {
  std::size_t memory_bytes{};
  std::size_t block_bytes{};
};

/// The levels --benchmark-cache-size-bytes and
/// --benchmark-cache-line-bytes give, one value in each list for each
/// level, the fastest first: none without them, and none if the lists
/// cannot be read or differ in length.  The test system gives them,
/// since standard C++ does not tell them.
[[nodiscard]] inline auto memory_levels()
    -> std::optional<std::vector<memory_level>> {
  const auto memories = byte_counts(detail::cfg::benchmark_cache_size_bytes);
  const auto blocks = byte_counts(detail::cfg::benchmark_cache_line_bytes);
  if (not memories or not blocks or memories->size() != blocks->size()) {
    return std::nullopt;
  }
  auto result = std::vector<memory_level>{};
  for (auto k = std::size_t{0}; k != memories->size(); ++k) {
    result.push_back(
        {.memory_bytes = (*memories)[k], .block_bytes = (*blocks)[k]});
  }
  return result;
}

/// Bytes in B, KiB, MiB or GiB, with one decimal below 10.
[[nodiscard]] inline auto bytes_text(double _bytes) -> std::string {
  auto unit = std::string_view{"B"};
  for (const auto next : {"KiB", "MiB", "GiB"}) {
    if (_bytes < 1024.0) {
      break;
    }
    _bytes /= 1024.0;
    unit = next;
  }
  auto text = std::ostringstream{};
  text.setf(std::ios::fixed);
  text.precision(_bytes < 10.0 ? 1 : 0);
  text << _bytes << ' ' << unit;
  return text.str();
}

/// The N of the change points before each segment but the first of a
/// one-size measurement at _sizes, each at the geometric mean of the
/// sizes on either side, as complexity::segments_of places them.
[[nodiscard]] inline auto change_points_of(std::span<const double> _sizes,
                                           std::span<const std::size_t> _starts)
    -> std::vector<double> {
  auto result = std::vector<double>{};
  for (auto k = std::size_t{1}; k < _starts.size(); ++k) {
    result.push_back(std::sqrt(_sizes[_starts[k] - 1] * _sizes[_starts[k]]));
  }
  return result;
}

/// M and B of a level in records of _record_bytes: the records its
/// memory holds and the records a block moves, at least 1.
struct memory_level_records {
  double M{};
  double B{};
};

[[nodiscard]] inline auto in_records(const memory_level& _level,
                                     std::size_t _record_bytes)
    -> memory_level_records {
  const auto record = static_cast<double>(_record_bytes);
  return {.M = static_cast<double>(_level.memory_bytes) / record,
          .B = std::max(1.0, static_cast<double>(_level.block_bytes) / record)};
}

/// The bounds, in records, of the breakpoint of a level for records of
/// record_bytes.  A structure keeps at least its records, so it fills
/// the level by M over record_bytes records.  The level holds M over B
/// blocks, and a record lies in at most record_bytes over B, rounded up,
/// plus 1 of them, so the level holds at least that many fewer records,
/// however the structure lays them out.  The lower bound takes a record
/// with what the structure keeps beside it to lie in no more blocks than
/// the record alone.
[[nodiscard]] inline auto breakpoint_bounds_of(const memory_level& _level,
                                               std::size_t _record_bytes)
    -> complexity::breakpoint_bounds {
  const auto memory = static_cast<double>(_level.memory_bytes);
  const auto block = static_cast<double>(_level.block_bytes);
  const auto record = static_cast<double>(_record_bytes);
  return {.lower = memory / (block * (std::ceil(record / block) + 1.0)),
          .upper = memory / record};
}

/// Inputs for scaling tests, made before anything is timed, named after
/// the models of average-case analysis whose theory a test checks.
namespace ub::inputs {

/// The seed of the inputs' random numbers: --rng-seed when given, and
/// otherwise one from the clock, the same for the whole run.  Scaling
/// tests report it, so that a run can be repeated.
[[nodiscard]] inline auto seed() -> std::uint64_t {
  static const auto from_clock = static_cast<std::uint64_t>(
      std::chrono::system_clock::now().time_since_epoch().count());
  return detail::cfg::rnd_seed != 0 ? detail::cfg::rnd_seed : from_clock;
}

/// A random number engine seeded with seed().  Inputs drawn from one
/// engine are independent of each other, and inputs drawn from two
/// engines are the same.
[[nodiscard]] inline auto random_engine() -> std::mt19937_64 {
  return std::mt19937_64{seed()};
}

/// The fewest inputs a test draws, so that the branch predictor cannot
/// learn their order: repeating one order of 16 to 1024 keys let
/// std::map::find take 2.5 to 6.5 ns on an Apple M1 Max, against 10.5 to
/// 33.5 ns over 2^20 searches, and rearranging the same order every call
/// let libstdc++'s std::ranges::sort take 0.66 ns per n log n step up to
/// n = 1024 and 2.35 ns from 4096.  The most inputs a test draws, so
/// that they take less memory than the data they are for.
inline constexpr auto minimum_inputs = std::size_t{1} << 20;
inline constexpr auto maximum_inputs = std::size_t{1} << 26;

/// The inputs for size n: n, but at least minimum_inputs and at most
/// maximum_inputs.
[[nodiscard]] constexpr auto input_count(std::size_t n) -> std::size_t {
  return std::clamp(n, minimum_inputs, maximum_inputs);
}

/// Inputs taken in turn and repeated, so that a timed call only reads
/// the next one.
template <class T>
class input_cycle {
 public:
  explicit input_cycle(std::vector<T> values) : values_(std::move(values)) {
    assert(not values_.empty());
  }

  auto next() -> const T& {
    const auto& value = values_[next_];
    next_ = (next_ + 1) % values_.size();
    return value;
  }

  [[nodiscard]] auto size() const -> std::size_t { return values_.size(); }

 private:
  std::vector<T> values_;
  std::size_t next_{};
};

/// Successful searches of the keys 0 to n - 1, each key equally likely
/// (Knuth, The Art of Computer Programming, volume 3, 6.2.1): every key
/// once in each pass, in a new random order for each pass, input_count(n)
/// of them.  Of more than maximum_inputs keys, the searches reach
/// maximum_inputs of them.
[[nodiscard]] inline auto successful_searches(std::size_t n,
                                              std::mt19937_64& engine)
    -> input_cycle<std::size_t> {
  assert(n >= 1);
  auto pass = std::vector<std::size_t>(n);
  std::iota(pass.begin(), pass.end(), std::size_t{0});
  const auto count = input_count(n);
  auto result = std::vector<std::size_t>{};
  result.reserve(count);
  while (result.size() != count) {
    std::ranges::shuffle(pass, engine);
    const auto taken = std::min(n, count - result.size());
    std::ranges::copy_n(pass.begin(), static_cast<std::ptrdiff_t>(taken),
                        std::back_inserter(result));
  }
  return input_cycle<std::size_t>{std::move(result)};
}

/// input_count(n) uniform deviates over every value of T (Knuth, The Art
/// of Computer Programming, volume 2, 3.4.1).
template <std::integral T>
[[nodiscard]] auto uniform_deviates(std::size_t n, std::mt19937_64& engine)
    -> input_cycle<T> {
  auto distribution = std::uniform_int_distribution<T>{
      std::numeric_limits<T>::min(), std::numeric_limits<T>::max()};
  auto result = std::vector<T>(input_count(n));
  std::ranges::generate(result, [&] { return distribution(engine); });
  return input_cycle<T>{std::move(result)};
}

/// The order statistics of n uniform deviates over every value of T: the
/// deviates, sorted.
template <std::integral T>
[[nodiscard]] auto uniform_order_statistics(std::size_t n,
                                            std::mt19937_64& engine)
    -> std::vector<T> {
  auto distribution = std::uniform_int_distribution<T>{
      std::numeric_limits<T>::min(), std::numeric_limits<T>::max()};
  auto result = std::vector<T>(n);
  std::ranges::generate(result, [&] { return distribution(engine); });
  std::ranges::sort(result);
  return result;
}

/// Random permutations of 0 to n - 1, each equally likely, the random
/// permutation model of average-case analysis (Sedgewick and Flajolet,
/// An Introduction to the Analysis of Algorithms, chapter 7): at least
/// minimum_inputs values in all, and at least one permutation.  next()
/// copies the next permutation into a buffer allocated beforehand, so
/// that a timed call only copies.
template <std::integral T = int>
class random_permutations {
 public:
  random_permutations(std::size_t n, std::mt19937_64& engine)
      : permutations_((minimum_inputs + n - 1) / n), work_(n) {
    assert(n >= 1);
    auto identity = std::vector<T>(n);
    std::iota(identity.begin(), identity.end(), T{0});
    for (auto& permutation : permutations_) {
      permutation = identity;
      std::ranges::shuffle(permutation, engine);
    }
  }

  auto next() -> std::vector<T>& {
    std::ranges::copy(permutations_[next_], work_.begin());
    next_ = (next_ + 1) % permutations_.size();
    return work_;
  }

  /// The permutations, each copied in turn.
  [[nodiscard]] auto size() const -> std::size_t {
    return permutations_.size();
  }

 private:
  std::vector<std::vector<T>> permutations_;
  std::vector<T> work_;
  std::size_t next_{};
};

/// A function to measure and the calls that bring it to a steady state
/// (Georges, Buytaert and Eeckhout, Statistically rigorous Java
/// performance evaluation, 2007), which a scaling test returns for each
/// point.  The test makes the calls, their results kept, before anything
/// is timed.  Only the test knows the inputs its function goes through,
/// so it states the calls: one pass over its inputs, or 0 for a function
/// without any.  Searches of every key once each reach the whole
/// container: without, samples of 1024 searches of 4194304 keys fell from
/// 1482 ns to 56 ns over the run on an Apple M1 Max.
template <class F>
struct steady_state {
  steady_state(F _function, std::size_t _calls)
      : function(std::move(_function)), calls(_calls) {}

  F function;
  std::size_t calls;
};

/// Whether T is a steady_state.
template <class T>
inline constexpr auto is_steady_state = false;

template <class F>
inline constexpr auto is_steady_state<steady_state<F>> = true;

}  // namespace ub::inputs

/// The file a test's measurements go to: its name with every character
/// other than a letter, a digit, '.', '_' or '-' replaced by '_', and
/// ".tsv".
[[nodiscard]] inline auto tsv_file_name(std::string_view name) -> std::string {
  auto result = std::string{name};
  for (auto& c : result) {
    const auto kept = (c >= 'a' and c <= 'z') or (c >= 'A' and c <= 'Z') or
                      (c >= '0' and c <= '9') or c == '.' or c == '_' or
                      c == '-';
    if (not kept) {
      c = '_';
    }
  }
  return result + ".tsv";
}

/// Writes the measurements of a test to tsv_file_name(name) in the
/// working directory as tab-separated values (text/tab-separated-values):
/// a header row, then one row per sample, each ending in '\n'.  Each
/// measurement was taken at the point with the same index, one value for
/// each size; a benchmark has one point without sizes.  Counters that
/// were unavailable are empty.
inline void write_tsv(std::string_view name,
                      std::span<const std::vector<std::size_t>> points,
                      std::span<const measurement> results) {
  assert(points.size() == results.size() and not points.empty());
  auto file = std::ofstream{tsv_file_name(name), std::ios::binary};
  file.precision(10);
  for (auto i = std::size_t{0}; i != points.front().size(); ++i) {
    file << "size_" << i + 1 << '\t';
  }
  file << "sample\titerations\ttime_ns\tinstructions\tcycles\tbranches\t"
          "branch_misses\n";
  const auto optional = [&file](std::optional<double> value) {
    if (value) {
      file << *value;
    }
  };
  for (auto p = std::size_t{0}; p != points.size(); ++p) {
    const auto& result = results[p];
    for (auto sample = std::size_t{0}; sample != result.times.size();
         ++sample) {
      for (const auto size : points[p]) {
        file << size << '\t';
      }
      file << sample + 1 << '\t' << result.iterations_per_sample << '\t'
           << result.times[sample].count() << '\t';
      const auto sample_counts =
          sample < result.counters.size() ? result.counters[sample] : counts{};
      optional(sample_counts.instructions);
      file << '\t';
      optional(sample_counts.cycles);
      file << '\t';
      optional(sample_counts.branches);
      file << '\t';
      optional(sample_counts.branch_misses);
      file << '\n';
    }
  }
}

/// Writes a test's measurements in the format --benchmark names, if it
/// names one.  tsv is the only format; any other fails the test.
inline void write_measurements(std::string_view name,
                               std::span<const std::vector<std::size_t>> points,
                               std::span<const measurement> results) {
  const auto& format = detail::cfg::benchmark_format;
  if (format.empty()) {
    return;
  }
  if (format == "tsv") {
    write_tsv(name, points, results);
    return;
  }
  expect(false) << "unknown benchmark format" << format
                << "(the only format is tsv)";
}

/// A benchmark to register: assigning f registers a test that measures f
/// and logs the result.
struct benchmark {
  std::string_view name{};
  std::vector<std::string_view> tag{};
  benchmark_options options{};

  template <class F>
    requires std::invocable<F&> && std::is_object_v<std::invoke_result_t<F&>> &&
             std::destructible<std::invoke_result_t<F&>>
  void operator=(F f) const {
    auto registered = detail::test{"benchmark", name};
    registered.tag = tag;
    registered = [f, test_name = name, test_options = options] {
      const auto result = measure(f, test_options);
      const auto times = std::span<const duration>{result.times};
      const auto result_median = median(times);
      const auto relative_deviation =
          median_absolute_deviation(times) / result_median;

      auto line = std::ostringstream{};
      line.setf(std::ios::fixed);
      line.precision(3);
      line << test_name << ": minimum " << minimum(times).count()
           << " ns, median " << result_median.count() << " ns";
      line.precision(1);
      line << ", deviation " << relative_deviation * 100 << "%";
      const auto counters = std::span<const counts>{result.counters};
      const auto report = [&line, counters](
                              std::string_view counter_name,
                              std::optional<double> counts::* counter) {
        if (const auto value = minimum(counters, counter)) {
          line << ", " << counter_name << ' ' << *value;
        }
      };
      report("instructions", &counts::instructions);
      report("cycles", &counts::cycles);
      report("branches", &counts::branches);
      report("branch misses", &counts::branch_misses);
      if (not minimum(counters, &counts::instructions)) {
        line << ", counters unavailable";
      }
      line << ", " << result.times.size() << " samples of "
           << result.iterations_per_sample << " iterations";
      if (relative_deviation >= unstable_deviation) {
        line << ", unstable";
      }
      log << line.str() + "\n";
      const auto no_sizes = std::vector<std::vector<std::size_t>>(1);
      write_measurements(test_name, no_sizes, std::span{&result, 1});
    };
  }
};

/// A bound that a scaling test checks.
enum class bound { omicron, omega, theta };

/// The name of a bound, which is also the type of the tests that check it.
[[nodiscard]] constexpr auto to_string(bound _bound) -> std::string_view {
  switch (_bound) {
    case bound::omicron:
      return "omicron";
    case bound::omega:
      return "omega";
    case bound::theta:
      return "theta";
  }
  return "";
}

/// A scaling test to register: assigning a function that takes one size
/// for each size of the limits and returns the function to measure
/// registers a test that chooses its sizes within the limits, measures
/// the function at them and checks that its times, and its instruction
/// counts where the computer provides them, satisfy the bound of the
/// expected complexity.  A test that reaches its limits before the check
/// could decide its bounds fails.
struct scaling {
  std::string_view name{};
  std::vector<std::string_view> tag{};
  bound kind{};
  ut::limits limits{};
  complexity::cost_model model{};
  benchmark_options options{};

  template <class F>
  void operator=(F f) const {
    assert(not limits.max_input_size.empty() and
           limits.max_input_size.size() <= 4);
    assert(limits.min_input_size.empty() or
           limits.min_input_size.size() == limits.max_input_size.size());
    auto registered = detail::test{to_string(kind), name};
    registered.tag = tag;
    registered = [f, self = *this] { self.run(f); };
  }

 private:
  template <class F, std::size_t... I>
  [[nodiscard]] static auto call(F& f, const std::vector<std::size_t>& point,
                                 std::index_sequence<I...>) {
    assert(point.size() == sizeof...(I));
    return f(point[I]...);
  }

  /// The points measured: each size over its list with the others at
  /// their smallest, and with the others at their largest.  With several
  /// sizes, also the diagonal: the k-th size of every list together, or
  /// its last size if it has fewer.  With the others fixed together, a
  /// product of sizes is a multiple of the products of fewer of them; the
  /// diagonal, where all grow at once, tells them apart.
  [[nodiscard]] static auto design_points(
      const std::vector<std::vector<std::size_t>>& sizes)
      -> std::vector<std::vector<std::size_t>> {
    auto result = std::vector<std::vector<std::size_t>>{};
    const auto add = [&result](const std::vector<std::size_t>& point) {
      if (std::ranges::find(result, point) == result.end()) {
        result.push_back(point);
      }
    };
    for (auto i = std::size_t{0}; i != sizes.size(); ++i) {
      for (const auto size : sizes[i]) {
        auto smallest = std::vector<std::size_t>{};
        auto largest = std::vector<std::size_t>{};
        for (const auto& list : sizes) {
          smallest.push_back(std::ranges::min(list));
          largest.push_back(std::ranges::max(list));
        }
        smallest[i] = size;
        largest[i] = size;
        add(smallest);
        if (sizes.size() >= 2) {
          add(largest);
        }
      }
    }
    if (sizes.size() >= 2) {
      const auto longest = std::ranges::max(
          sizes, {},
          [](const std::vector<std::size_t>& list) { return list.size(); });
      for (auto k = std::size_t{0}; k != longest.size(); ++k) {
        auto diagonal = std::vector<std::size_t>{};
        for (const auto& list : sizes) {
          diagonal.push_back(list[std::min(k, list.size() - 1)]);
        }
        add(diagonal);
      }
    }
    return result;
  }

  /// The lists of sizes after some steps: each size from its smallest,
  /// by next_size, up to its largest.
  [[nodiscard]] auto sizes_after(std::size_t steps) const
      -> std::vector<std::vector<std::size_t>> {
    auto result = std::vector<std::vector<std::size_t>>{};
    for (auto i = std::size_t{0}; i != limits.max_input_size.size(); ++i) {
      const auto smallest = limits.min_input_size.empty()
                                ? default_min_input_size
                                : limits.min_input_size[i];
      assert(smallest >= 1 and smallest <= limits.max_input_size[i]);
      auto& list = result.emplace_back();
      for (auto size = smallest;
           size <= limits.max_input_size[i] and list.size() <= steps;
           size = next_size(size)) {
        list.push_back(size);
        if (size == std::numeric_limits<std::size_t>::max()) {
          break;
        }
      }
    }
    return result;
  }

  [[nodiscard]] static auto real_points(
      const std::vector<std::vector<std::size_t>>& at)
      -> std::vector<std::vector<double>> {
    auto result = std::vector<std::vector<double>>{};
    for (const auto& point : at) {
      result.emplace_back(point.begin(), point.end());
    }
    return result;
  }

  [[nodiscard]] auto passes(const complexity::bounds& found) const -> bool {
    switch (kind) {
      case bound::omicron:
        return found.upper;
      case bound::omega:
        return found.lower;
      case bound::theta:
        return found.upper and found.lower;
    }
    return false;
  }

  /// Logs what a check found.
  static void report(const complexity::bounds& found,
                     std::ostringstream& line) {
    line << (found.upper ? "upper bound holds" : "upper bound fails") << ", "
         << (found.lower ? "lower bound holds" : "lower bound fails")
         << " (residual " << found.relative_residual * 100 << "%";
    if (found.challenger) {
      line << ", challenger " << complexity::to_string(*found.challenger)
           << " share " << found.challenger_share * 100 << "% p "
           << std::scientific << found.challenger_probability << std::fixed;
    }
    if (found.missing) {
      line << ", term " << complexity::to_string(*found.missing);
    }
    line << ")";
  }

  /// An N, with the bytes of its records where the limits give them.
  [[nodiscard]] auto size_text(std::size_t size) const -> std::string {
    auto text = std::to_string(size);
    if (not limits.record_bytes.empty()) {
      text += " (" +
              bytes_text(static_cast<double>(size) *
                         static_cast<double>(limits.record_bytes.front())) +
              ")";
    }
    return text;
  }

  /// Checks values measured at points, logs what was found and returns
  /// whether the bound holds.  With one size, the check fits the cost
  /// model beside the expected terms, its memory terms only where
  /// with_memory, since a level of memory changes the time of an
  /// instruction and not their number.  Each level's breakpoint lies
  /// below its memory over the bytes of a record, where the limits give
  /// them, and is free otherwise.
  [[nodiscard]] auto decide(std::string_view quantity,
                            const std::vector<std::vector<std::size_t>>& at,
                            const std::vector<std::vector<double>>& samples,
                            std::span<const double> values,
                            std::span<const memory_level> levels,
                            bool with_memory, std::ostringstream& line,
                            std::ostringstream& table) const -> bool {
    const auto _noise = complexity::noise_of_medians(samples);
    line << ", " << quantity << ' ';
    line.precision(2);
    const auto points = real_points(at);
    if (limits.max_input_size.size() != 1) {
      const auto found =
          complexity::check(points, values, model.expected, _noise);
      report(found, line);
      write_table(quantity, at, samples, values, {}, table);
      return passes(found);
    }

    auto sizes = std::vector<double>{};
    for (const auto& point : at) {
      sizes.push_back(static_cast<double>(point.front()));
    }
    auto cost = model;
    if (not with_memory) {
      cost.access.reset();
    }
    auto bounds = std::vector<complexity::breakpoint_bounds>{};
    if (cost.access and not limits.record_bytes.empty()) {
      for (const auto& level : levels) {
        auto range = breakpoint_bounds_of(level, limits.record_bytes.front());
        range.lower = std::max(range.lower, sizes.front());
        bounds.push_back(range);
      }
    }
    const auto found_cost =
        complexity::fit_cost(cost, sizes, values, bounds, _noise);
    if (not complexity::decidable(points, model.expected,
                                  found_cost.extra_columns)) {
      line << "cannot decide with the terms of the model";
      write_table(quantity, at, samples, values, found_cost.fitted, table);
      return false;
    }
    const auto found = complexity::check(points, values, model.expected, _noise,
                                         found_cost.extra_columns);
    report(found, line);
    if (found_cost.growth_factor) {
      line << ", table expansion by " << *found_cost.growth_factor;
    }
    if (cost.fluctuation) {
      line << ", fluctuation in log" << cost.fluctuation->base << " N";
    }
    // Each level's breakpoint, its interval and, where the level is
    // given, the bytes the structure keeps for each record.
    for (auto k = std::size_t{0}; k != found_cost.breakpoints.size(); ++k) {
      const auto& point = found_cost.breakpoints[k];
      line << (bounds.empty() ? ", level " : ", M") << k + 1;
      if (not point.psi) {
        line << " not identified";
        continue;
      }
      line << " breakpoint at N " << static_cast<std::uint64_t>(*point.psi)
           << " (" << static_cast<std::uint64_t>(point.lower) << " to "
           << static_cast<std::uint64_t>(point.upper) << ')';
      if (not bounds.empty()) {
        line << ", " << static_cast<double>(levels[k].memory_bytes) / *point.psi
             << " bytes per record";
      }
    }
    line << ", slope " << complexity::slope(sizes, values);
    write_table(quantity, at, samples, values, found_cost.fitted, table);
    return passes(found);
  }

  /// Writes a row for each point: its sizes, the samples, their minimum
  /// and median, and the deviation of the samples relative to the median,
  /// as 1.4826 median absolute deviations.  With fitted values, the row
  /// adds the point's fitted value and the residual relative to it.
  void write_table(std::string_view quantity,
                   const std::vector<std::vector<std::size_t>>& at,
                   const std::vector<std::vector<double>>& samples,
                   std::span<const double> values,
                   std::span<const double> fitted,
                   std::ostringstream& table) const {
    table << quantity << ":\n";
    table << (at.front().size() == 1 ? "size" : "sizes")
          << "\tsamples\tminimum\tmedian\tdeviation";
    if (not fitted.empty()) {
      table << "\tfitted\tresidual";
    }
    table << '\n';
    for (auto i = std::size_t{0}; i != at.size(); ++i) {
      for (auto j = std::size_t{0}; j != at[i].size(); ++j) {
        table << (j == 0 ? "" : " ")
              << (at[i].size() == 1 ? size_text(at[i][j])
                                    : std::to_string(at[i][j]));
      }
      const auto& point_samples = samples[i];
      auto deviations = std::vector<double>{};
      for (const auto sample : point_samples) {
        deviations.push_back(std::abs(sample - values[i]));
      }
      table.unsetf(std::ios::floatfield);
      table.precision(6);
      table << '\t' << point_samples.size() << '\t'
            << std::ranges::min(point_samples) << '\t' << values[i] << '\t';
      table.setf(std::ios::fixed);
      table.precision(1);
      table << 148.26 * median(std::span<const double>{deviations}) / values[i]
            << '%';
      if (not fitted.empty()) {
        table.unsetf(std::ios::floatfield);
        table.precision(6);
        table << '\t' << fitted[i] << '\t';
        table.setf(std::ios::fixed);
        table.precision(1);
        table << 100.0 * (values[i] / fitted[i] - 1.0) << '%';
      }
      table << '\n';
    }
  }

  template <class F>
  void run(F f) const {
    const auto build = [&f](const std::vector<std::size_t>& point) {
      if constexpr (std::invocable<F&, std::size_t>) {
        return call(f, point, std::make_index_sequence<1>{});
      } else if constexpr (std::invocable<F&, std::size_t, std::size_t>) {
        return call(f, point, std::make_index_sequence<2>{});
      } else if constexpr (std::invocable<F&, std::size_t, std::size_t,
                                          std::size_t>) {
        return call(f, point, std::make_index_sequence<3>{});
      } else {
        return call(f, point, std::make_index_sequence<4>{});
      }
    };
    static_assert(
        ub::inputs::is_steady_state<decltype(build(limits.max_input_size))>,
        "a scaling test returns ub::inputs::steady_state(function, calls), "
        "the function to measure and the calls that bring it to a steady "
        "state");
    // Each point's function is built and brought to its steady state.
    const auto prepare = [&build](const std::vector<std::size_t>& point) {
      auto built = build(point);
      auto keeper =
          result_keeper<std::invoke_result_t<decltype(built.function)&>>{};
      for (auto i = std::size_t{0}; i != built.calls; ++i) {
        keeper.keep(built.function);
      }
      return std::move(built.function);
    };
    using measured = decltype(prepare(limits.max_input_size));
    const auto levels = memory_levels();
    if (not levels) {
      const auto message =
          std::string{name} +
          ": --benchmark-cache-size-bytes and --benchmark-cache-line-bytes "
          "need one positive number of bytes for each level, separated by "
          "commas\n";
      log << message;
      expect(false) << message;
      return;
    }

    // The sizes grow to their max_input_size while the predicted time of
    // the test, building its data included, stays within its duration
    // and the records of its largest point within the memory limit.  The
    // largest point of each step is built and a call of it timed, its
    // result kept so that the call is not left out.  The time of a call
    // at every point of the next step is predicted from it by the
    // expected terms, and the time to build in proportion to the
    // product of the sizes.  The check then decides on every size
    // measured, if the sizes could decide it.
    struct calibration {
      duration call{};
      duration build{};
    };
    const auto memory = memory_limit();
    const auto fits = [&](const std::vector<std::size_t>& point, double held) {
      const auto bytes = record_memory(point, limits.record_bytes);
      return not memory or not bytes or
             held + *bytes <= static_cast<double>(*memory);
    };
    const auto product = [](const std::vector<std::size_t>& point) {
      auto result = 1.0;
      for (const auto size : point) {
        result *= static_cast<double>(size);
      }
      return result;
    };
    const auto calibrate = [&](const std::vector<std::size_t>& point) {
      const auto built_at = std::chrono::steady_clock::now();
      auto measured_function = prepare(point);
      auto result =
          calibration{.build = std::chrono::steady_clock::now() - built_at};
      auto keeper = result_keeper<std::invoke_result_t<measured&>>{};
      keeper.keep(measured_function);
      auto calls = 0.0;
      const auto start = std::chrono::steady_clock::now();
      auto elapsed = std::chrono::steady_clock::duration{};
      do {
        keeper.keep(measured_function);
        calls += 1.0;
        elapsed = std::chrono::steady_clock::now() - start;
      } while (elapsed < options.minimum_sample_time);
      result.call = duration{elapsed} / calls;
      return result;
    };
    auto first = std::vector<double>{};
    for (const auto& list : sizes_after(0)) {
      first.push_back(static_cast<double>(list.front()));
    }
    const auto growth = [&](const std::vector<std::size_t>& point) {
      const auto at_point = std::vector<double>(point.begin(), point.end());
      auto result = 0.0;
      for (const auto& _term : model.expected) {
        result += complexity::value_at(at_point, _term) /
                  complexity::value_at(first, _term);
      }
      return result;
    };
    // A point takes about samples samples, each timed and then counted,
    // and as much again to calibrate.  About half the points are sampled
    // in two stages.
    const auto time_of_point = [&](duration call) {
      return 1.5 * static_cast<double>(2 * options.samples + 2) *
             std::max(call, duration{options.minimum_sample_time});
    };
    const auto largest_of =
        [](const std::vector<std::vector<std::size_t>>& lists) {
          auto result = std::vector<std::size_t>{};
          for (const auto& list : lists) {
            result.push_back(list.back());
          }
          return result;
        };
    auto sizes = sizes_after(0);
    auto reference = largest_of(sizes);
    auto measured_reference = calibrate(reference);
    auto stopped_by = std::string_view{"max input size"};
    for (auto steps = std::size_t{1};; ++steps) {
      const auto next = sizes_after(steps);
      if (next == sizes) {
        break;
      }
      const auto scale = [&](const std::vector<std::size_t>& point) {
        return product(point) / product(reference);
      };
      if (not fits(largest_of(next), 0.0)) {
        stopped_by = "memory";
        break;
      }
      auto predicted = duration{};
      for (const auto& point : design_points(next)) {
        predicted += time_of_point(measured_reference.call *
                                   (growth(point) / growth(reference))) +
                     duration{measured_reference.build} * scale(point);
      }
      if (predicted > time_limit(limits.max_test_duration)) {
        stopped_by = "max test duration";
        break;
      }
      sizes = next;
      reference = largest_of(sizes);
      measured_reference = calibrate(reference);
    }
    const auto at = design_points(sizes);
    if (not complexity::decidable(real_points(at), model.expected)) {
      auto line = std::ostringstream{};
      line << name << ": cannot decide within the limits, up to";
      for (const auto& list : sizes) {
        line << ' ' << list.back();
      }
      line << ", stopped by the " << stopped_by;
      log << line.str() + "\n";
      expect(false) << line.str();
      return;
    }

    // The points are measured in stages, in order of the product of their
    // sizes.  A stage holds the points within a factor of 2 of its first
    // whose records together stay within the memory limit, and samples them
    // in rounds of one sample of every point, so that a slow period of
    // the computer slows every point a little rather than one point
    // entirely.  The next stage keeps the points of the top half of the
    // factor, which are sampled in both, and frees the others, so that
    // a stage that ran slower shows as a shift between them.
    auto order = std::vector<std::size_t>(at.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, {},
                             [&](std::size_t i) { return product(at[i]); });
    auto samplers = std::vector<std::optional<sampler<measured>>>(at.size());
    auto results = std::vector<measurement>(at.size());
    auto point_bytes = std::vector<double>(at.size());
    // The sample with which each stage of a point began.
    auto stage_starts = std::vector<std::vector<std::size_t>>(at.size());
    auto held = 0.0;
    const auto release = [&](std::size_t i) {
      samplers[i].reset();
      held -= point_bytes[i];
    };
    auto begin = std::size_t{0};
    auto next = std::size_t{0};
    while (next != order.size()) {
      const auto kept = next;
      while (next != order.size()) {
        const auto i = order[next];
        if (next != kept and product(at[i]) > 2.0 * product(at[order[begin]])) {
          break;
        }
        if (next != kept and not fits(at[i], held)) {
          break;
        }
        // Every stage measures at least one new point: the points kept go
        // first if it does not fit with them.
        while (begin != kept and not fits(at[i], held)) {
          release(order[begin]);
          ++begin;
        }
        samplers[i].emplace(prepare(at[i]), options);
        point_bytes[i] =
            record_memory(at[i], limits.record_bytes).value_or(0.0);
        held += point_bytes[i];
        results[i].iterations_per_sample = samplers[i]->iterations();
        ++next;
      }
      for (auto k = begin; k != next; ++k) {
        stage_starts[order[k]].push_back(results[order[k]].times.size());
      }
      // Each point's minimum in this stage when it last dropped by more
      // than settled_improvement, and the round it did.
      auto settled_minimum = std::vector<double>(
          at.size(), std::numeric_limits<double>::infinity());
      auto last_drop = std::vector<std::size_t>(at.size());
      for (auto round = std::size_t{0}; round != options.maximum_samples;
           ++round) {
        auto settled = true;
        for (auto k = begin; k != next; ++k) {
          const auto i = order[k];
          samplers[i]->take(results[i]);
          const auto time = results[i].times.back().count();
          if (time < settled_minimum[i] * (1.0 - options.settled_improvement)) {
            settled_minimum[i] = time;
            last_drop[i] = round;
          }
          settled = settled and round >= last_drop[i] + options.settled_rounds;
        }
        if (round + 1 >= options.samples and settled) {
          break;
        }
      }
      if (next == order.size()) {
        break;
      }
      const auto top = product(at[order[next - 1]]);
      while (begin != next and
             product(at[order[begin]]) < top / std::numbers::sqrt2) {
        release(order[begin]);
        ++begin;
      }
    }
    for (auto& point_sampler : samplers) {
      point_sampler.reset();
    }

    auto time_samples = std::vector<std::vector<double>>{};
    auto instruction_samples = std::vector<std::vector<double>>{};
    auto times = std::vector<double>{};
    auto instructions = std::vector<double>{};
    auto counted = true;
    for (const auto& result : results) {
      auto& point_times = time_samples.emplace_back();
      for (const auto time : result.times) {
        point_times.push_back(time.count());
      }
      times.push_back(median(std::span<const double>{point_times}));
      if (auto point_instructions =
              values_of(std::span<const counts>{result.counters},
                        &counts::instructions)) {
        instructions.push_back(
            median(std::span<const double>{*point_instructions}));
        instruction_samples.push_back(std::move(*point_instructions));
      } else {
        counted = false;
      }
    }
    write_measurements(name, at, results);

    auto line = std::ostringstream{};
    line.setf(std::ios::fixed);
    line << name << ": " << at.size() << " points, stopped by the "
         << stopped_by << ", seed " << ub::inputs::seed();
    // N, the record's bytes and each level's M and B in records, counted
    // from the fastest, so that a change point can be compared with M.
    if (not limits.record_bytes.empty()) {
      line << ", N " << at.front().front() << " to " << at.back().front()
           << " records of " << limits.record_bytes.front() << " bytes";
      for (auto k = std::size_t{0}; k != levels->size(); ++k) {
        const auto records =
            in_records((*levels)[k], limits.record_bytes.front());
        line << ", M" << k + 1 << ' ' << static_cast<std::uint64_t>(records.M)
             << " B" << k + 1 << ' ' << static_cast<std::uint64_t>(records.B);
      }
    }
    auto table = std::ostringstream{};
    auto passed =
        decide("times", at, time_samples, times, *levels, true, line, table);
    // A point whose times still change over the run measures no steady
    // state, such as lookups that have not yet reached every key.  Every
    // point's trend is compared, and its shifts between stages.
    auto compared = at.size();
    for (const auto& starts : stage_starts) {
      compared += starts.empty() ? 0 : starts.size() - 1;
    }
    for (auto i = std::size_t{0}; i != at.size(); ++i) {
      if (const auto _trend =
              complexity::trend_of(std::span<const double>{time_samples[i]});
          complexity::unsettled(_trend, compared)) {
        line << ", times at";
        for (const auto size : at[i]) {
          line << ' ' << size;
        }
        line << " did not settle, changing " << 100.0 * _trend.change
             << "% over the run (z " << _trend.z << ')';
        passed = false;
      }
      const auto& starts = stage_starts[i];
      for (auto k = std::size_t{1}; k < starts.size(); ++k) {
        const auto& point_times = time_samples[i];
        const auto stage_end =
            k + 1 < starts.size() ? starts[k + 1] : point_times.size();
        const auto before = std::span<const double>{point_times}.subspan(
            starts[k - 1], starts[k] - starts[k - 1]);
        const auto after = std::span<const double>{point_times}.subspan(
            starts[k], stage_end - starts[k]);
        if (const auto shift = complexity::shift_of(before, after);
            complexity::unsettled(shift, compared)) {
          line << ", times at";
          for (const auto size : at[i]) {
            line << ' ' << size;
          }
          line << " changed " << 100.0 * shift.change << "% between stages (z "
               << shift.z << ')';
          passed = false;
        }
      }
    }
    if (counted) {
      passed = decide("instructions", at, instruction_samples, instructions,
                      *levels, false, line, table) and
               passed;
    } else {
      line << ", counters unavailable";
    }
    // The table is printed when asked for with --success, and with the
    // failure, so that it reaches every reporter.
    log << line.str() + "\n";
    if (passed and detail::cfg::show_successful_tests) {
      log << table.str();
    }
    expect(passed) << line.str() + "\n" + table.str();
  }
};

namespace detail {
struct scaling_literal {
  std::string_view name{};
  bound kind{};

  template <class... Terms>
    requires(std::convertible_to<Terms, complexity::term> and ...)
  [[nodiscard]] auto operator()(ut::limits _limits, Terms... terms) const
      -> scaling {
    return scaling{.name = name,
                   .kind = kind,
                   .limits = std::move(_limits),
                   .model = {.expected = {complexity::term{terms}...}}};
  }

  [[nodiscard]] auto operator()(ut::limits _limits,
                                complexity::cost_model _model) const
      -> scaling {
    return scaling{.name = name,
                   .kind = kind,
                   .limits = std::move(_limits),
                   .model = std::move(_model)};
  }
};
}  // namespace detail

namespace literals {
/// `"name"_benchmark = f;` registers a benchmark of f.
[[nodiscard]] inline auto operator""_benchmark(const char* name,
                                               std::size_t size) -> benchmark {
  return benchmark{.name = std::string_view{name, size}};
}

/// `"name"_omicron(limits, terms...) = f;` registers a scaling test that
/// passes when the growth is at most the expected complexity.
[[nodiscard]] inline auto operator""_omicron(const char* name,
                                             std::size_t size) {
  return detail::scaling_literal{std::string_view{name, size}, bound::omicron};
}

/// `"name"_omega(limits, terms...) = f;` registers a scaling test that
/// passes when the growth is at least the expected complexity.
[[nodiscard]] inline auto operator""_omega(const char* name, std::size_t size) {
  return detail::scaling_literal{std::string_view{name, size}, bound::omega};
}

/// `"name"_theta(limits, terms...) = f;` registers a scaling test that
/// passes when the growth is exactly the expected complexity.
[[nodiscard]] inline auto operator""_theta(const char* name, std::size_t size) {
  return detail::scaling_literal{std::string_view{name, size}, bound::theta};
}
}  // namespace literals

using literals::operator""_benchmark;
using literals::operator""_omega;
using literals::operator""_omicron;
using literals::operator""_theta;

}  // namespace boost::inline ext::ut::inline v2_3_1
