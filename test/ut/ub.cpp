//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// First, tests of the statistics and the fitting on values whose class is
// known exactly.  Then scaling tests of computations whose complexity
// theory gives, simple loops and then the standard library: if the
// measurements identify these classes, they work, and a test fails if
// they do not.
//
// The innermost loop bodies take a step, a constant block of work, so
// that the count of steps decides the time rather than the loops' own
// control.  With one multiply-add inside, the time a loop halving N added
// per halving varied from 2.6 to 8.1 ns unoptimized on an Apple M1 Max;
// with 16 it was 1.4 ns per multiply-add throughout.  A volatile counter
// does not do either: a 2-deep loop of volatile increments took 0.6 ns
// per iteration at N = 256 and 1.4 ns at the other sizes.
//
// Run with --benchmark tsv to write each test's measurements.
//
#include <algorithm>
#include <array>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <map>
#include <memory>
#include <numbers>
#include <numeric>
#include <random>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;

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

/// 16 dependent multiply-adds, a constant block of work that no compiler
/// can replace by a formula and whose cost does not depend on memory.
auto step(std::size_t hash, std::size_t value) -> std::size_t {
  for (auto i = std::size_t{0}; i != 16; ++i) {
    hash = hash * 31 + (value ^ i);
  }
  return hash;
}

auto shuffled(std::size_t n) -> std::vector<int> {
  auto values = std::vector<int>(n);
  std::iota(values.begin(), values.end(), 0);
  auto engine = std::mt19937{};
  std::ranges::shuffle(values, engine);
  return values;
}

/// A sequence made before anything is timed, taken in order and
/// repeated, so that a timed call only reads the next value.
template <class T>
class repeated {
 public:
  explicit repeated(std::vector<T> values) : values_(std::move(values)) {
    assert(not values_.empty());
  }

  auto next() -> const T& {
    const auto& value = values_[next_];
    next_ = (next_ + 1) % values_.size();
    return value;
  }

 private:
  std::vector<T> values_;
  std::size_t next_{};
};

/// The fewest values a sequence of lookups holds, 2^20, so that the
/// branch predictor cannot learn their order: repeating one order of
/// 16 to 1024 keys let std::map::find take 2.5 to 6.5 ns on an Apple M1
/// Max, against 10.5 to 33.5 ns over 2^20 lookups.
constexpr auto lookups = std::size_t{1} << 20;

/// The most keys a sequence of lookups holds, 2^26, 512 MiB.  Of more
/// keys than this, the lookups reach this many.
constexpr auto most_lookups = std::size_t{1} << 26;

/// The keys of 0 to n - 1 in a new random order for each pass over
/// them, n of them, but at least lookups and at most most_lookups.
auto shuffled_keys(std::size_t n) -> std::vector<std::size_t> {
  auto pass = std::vector<std::size_t>(n);
  std::iota(pass.begin(), pass.end(), std::size_t{0});
  auto engine = std::mt19937_64{};
  const auto count = std::clamp(n, lookups, most_lookups);
  auto result = std::vector<std::size_t>{};
  result.reserve(count);
  while (result.size() != count) {
    std::ranges::shuffle(pass, engine);
    const auto taken = std::min(n, count - result.size());
    std::ranges::copy_n(pass.begin(), static_cast<std::ptrdiff_t>(taken),
                        std::back_inserter(result));
  }
  return result;
}

/// lookup after calling it calls times, its results kept, before
/// anything is timed.  Lookups of every key once each reach the whole
/// container: without, samples of 1024 lookups of 4194304 keys fell from
/// 1482 ns to 56 ns over the run on an Apple M1 Max.
template <class F>
auto warmed_up(F lookup, std::size_t calls) -> F {
  auto keeper = ut::result_keeper<std::invoke_result_t<F&>>{};
  for (auto i = std::size_t{0}; i != calls; ++i) {
    keeper.keep(lookup);
  }
  return lookup;
}

/// count random values, uniform over all 64-bit values.
auto random_values(std::size_t count, std::mt19937_64& engine)
    -> std::vector<std::uint64_t> {
  auto result = std::vector<std::uint64_t>(count);
  std::ranges::generate(result, engine);
  return result;
}

/// Random orderings of 0 to n - 1, made before anything is timed, for
/// measuring average cases.  next() copies the next ordering into a
/// buffer allocated beforehand, so that a timed call only copies.  There
/// are enough orderings for 2^20 elements, and at least 16, so that the
/// branch predictor cannot learn them: rearranging the same order every
/// call let libstdc++'s std::ranges::sort take 0.66 ns per n log n step
/// up to n = 1024 and 2.35 ns from 4096 on an Apple M1 Max.
class random_orderings {
 public:
  explicit random_orderings(std::size_t n)
      : orderings_(std::max(std::size_t{16}, (std::size_t{1} << 20) / n),
                   shuffled(n)),
        work_(n) {
    auto engine = std::mt19937{};
    for (auto& ordering : orderings_) {
      std::ranges::shuffle(ordering, engine);
    }
  }

  auto next() -> std::vector<int>& {
    std::ranges::copy(orderings_[next_], work_.begin());
    next_ = (next_ + 1) % orderings_.size();
    return work_;
  }

 private:
  std::vector<std::vector<int>> orderings_;
  std::vector<int> work_;
  std::size_t next_{};
};

ut::suite<"theory"> theory = [] {
  using namespace ut;

  "loop 1 deep"_theta(limits{.largest = {std::size_t{1} << 40}},
                      complexity::linear) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        hash = step(hash, i);
      }
      return hash;
    };
  };

  "loop 2 deep"_theta(limits{.largest = {std::size_t{1} << 20}},
                      complexity::quadratic) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j != n; ++j) {
          hash = step(hash, j);
        }
      }
      return hash;
    };
  };

  "loop 3 deep"_theta(limits{.smallest = {4}, .largest = {4096}},
                      complexity::power{3}) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j != n; ++j) {
          for (auto k = std::size_t{0}; k != n; ++k) {
            hash = step(hash, k);
          }
        }
      }
      return hash;
    };
  };

  "loop 4 deep"_theta(limits{.smallest = {3}, .largest = {1024}},
                      complexity::power{4}) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j != n; ++j) {
          for (auto k = std::size_t{0}; k != n; ++k) {
            for (auto l = std::size_t{0}; l != n; ++l) {
              hash = step(hash, l);
            }
          }
        }
      }
      return hash;
    };
  };

  "loop 5 deep"_theta(limits{.smallest = {2}, .largest = {512}},
                      complexity::power{5}) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j != n; ++j) {
          for (auto k = std::size_t{0}; k != n; ++k) {
            for (auto l = std::size_t{0}; l != n; ++l) {
              for (auto m = std::size_t{0}; m != n; ++m) {
                hash = step(hash, m);
              }
            }
          }
        }
      }
      return hash;
    };
  };

  "halving loop"_theta(limits{.largest = {std::size_t{1} << 62}},
                       complexity::logarithmic) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = n; i > 1; i /= 2) {
        hash = step(hash, i);
      }
      return hash;
    };
  };

  "square root loop"_theta(limits{.largest = {std::size_t{1} << 62}},
                           complexity::power{0.5}) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto j = std::size_t{0}; j * j < n; ++j) {
        hash = step(hash, j);
      }
      return hash;
    };
  };

  "triangular loop"_theta(limits{.largest = {std::size_t{1} << 20}},
                          complexity::quadratic) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j != i; ++j) {
          hash = step(hash, j);
        }
      }
      return hash;
    };
  };

  "halving loop in a loop"_theta(limits{.largest = {std::size_t{1} << 40}},
                                 complexity::linearithmic) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = n; j > 1; j /= 2) {
          hash = step(hash, j);
        }
      }
      return hash;
    };
  };

  // n/1 + n/2 + ... + n/n steps, n times the harmonic number, about
  // n ln n.
  "harmonic loop"_theta(limits{.largest = {std::size_t{1} << 40}},
                        complexity::linearithmic) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{1}; i <= n; ++i) {
        for (auto j = std::size_t{0}; j < n; j += i) {
          hash = step(hash, j);
        }
      }
      return hash;
    };
  };

  "square root loop in a loop"_theta(
      limits{.largest = {std::size_t{1} << 40}},
      complexity::power{1.5}) = [](std::size_t n) {
    return [n] {
      auto hash = std::size_t{0};
      for (auto i = std::size_t{0}; i != n; ++i) {
        for (auto j = std::size_t{0}; j * j < n; ++j) {
          hash = step(hash, j);
        }
      }
      return hash;
    };
  };

  "loops over 4 sizes"_theta(
      limits{.smallest = {2, 2, 2, 2}, .largest = {1024, 1024, 1024, 1024}},
      complexity::term{complexity::linear, complexity::linear,
                       complexity::linear, complexity::linear}) =
      [](std::size_t n0, std::size_t n1, std::size_t n2, std::size_t n3) {
        return [n0, n1, n2, n3] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n0; ++i) {
            for (auto j = std::size_t{0}; j != n1; ++j) {
              for (auto k = std::size_t{0}; k != n2; ++k) {
                for (auto l = std::size_t{0}; l != n3; ++l) {
                  hash = step(hash, l);
                }
              }
            }
          }
          return hash;
        };
      };

  "loops over 2 sizes, halving a third"_theta(
      limits{.smallest = {4, 4, 16}, .largest = {4096, 4096, 1 << 26}},
      complexity::term{complexity::linear, complexity::linear,
                       complexity::logarithmic}) =
      [](std::size_t n0, std::size_t n1, std::size_t n2) {
        return [n0, n1, n2] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n0; ++i) {
            for (auto j = std::size_t{0}; j != n1; ++j) {
              for (auto k = n2; k > 1; k /= 2) {
                hash = step(hash, k);
              }
            }
          }
          return hash;
        };
      };
};

ut::suite<"standard library"> standard_library = [] {
  using namespace ut;

  "vector push_back"_theta(
      limits{.largest = {1 << 24}, .element_bytes = {sizeof(std::size_t)}},
      complexity::linear) = [](std::size_t n) {
    return [n] {
      volatile auto source = std::size_t{1};
      auto values = std::vector<std::size_t>{};
      for (auto i = std::size_t{0}; i != n; ++i) {
        values.push_back(std::size_t{source});
      }
      return values.size() + values.back();
    };
  };

  // Into memory allocated beforehand, every push_back takes the same
  // time: clear keeps the capacity, so no call allocates.
  "vector push_back, reserved"_theta(
      limits{.largest = {1 << 24}, .element_bytes = {sizeof(std::size_t)}},
      complexity::linear) = [](std::size_t n) {
    auto values = std::vector<std::size_t>{};
    values.reserve(n);
    return [n, values]() mutable {
      volatile auto source = std::size_t{1};
      values.clear();
      for (auto i = std::size_t{0}; i != n; ++i) {
        values.push_back(std::size_t{source});
      }
      return values.size() + values.back();
    };
  };

  "deque push_back"_theta(
      limits{.largest = {1 << 24}, .element_bytes = {sizeof(std::size_t)}},
      complexity::linear) = [](std::size_t n) {
    return [n] {
      volatile auto source = std::size_t{1};
      auto values = std::deque<std::size_t>{};
      for (auto i = std::size_t{0}; i != n; ++i) {
        values.push_back(std::size_t{source});
      }
      return values.size() + values.back();
    };
  };

  // The lookups keep their data within a 128 KB first-level data cache,
  // where every element costs the same.  Beyond it, on an Apple M1 Max,
  // the cost of each level of a search grew with the size: lower_bound to
  // 65536 elements left a residual of 17 % to log N.
  // Random sorted data and random values to search for, any of which
  // may fall between the data.
  "lower_bound"_theta(
      limits{.largest = {1 << 22}, .element_bytes = {sizeof(std::uint64_t)}},
      complexity::logarithmic) = [](std::size_t n) {
    auto engine = std::mt19937_64{};
    auto values = random_values(n, engine);
    std::ranges::sort(values);
    return [values,
            searched = repeated{random_values(lookups, engine)}]() mutable {
      return std::ranges::distance(
          values.begin(), std::ranges::lower_bound(values, searched.next()));
    };
  };

  // Every key of the map, looked up in random order, after one pass
  // over every key.  The bytes given are those of the values: each node
  // takes more.
  "map find"_theta(
      limits{
          .largest = {1 << 22},
          .element_bytes = {sizeof(std::pair<const std::size_t, std::size_t>)}},
      complexity::logarithmic) = [](std::size_t n) {
    auto values = std::map<std::size_t, std::size_t>{};
    for (auto i = std::size_t{0}; i != n; ++i) {
      values.emplace(i, i);
    }
    return warmed_up(
        [values = std::move(values),
         keys = repeated{shuffled_keys(n)}]() mutable {
          return values.find(keys.next())->second;
        },
        n);
  };

  // Every key of the table, looked up in random order, after one pass
  // over every key.  The bytes given are those of the values: each node
  // and bucket takes more.
  "unordered_map find"_theta(
      limits{
          .largest = {1 << 22},
          .element_bytes = {sizeof(std::pair<const std::size_t, std::size_t>)}},
      complexity::constant) = [](std::size_t n) {
    auto values = std::unordered_map<std::size_t, std::size_t>{};
    for (auto i = std::size_t{0}; i != n; ++i) {
      values.emplace(i, i);
    }
    return warmed_up(
        [values = std::move(values),
         keys = repeated{shuffled_keys(n)}]() mutable {
          return values.find(keys.next())->second;
        },
        n);
  };

  "make_heap"_theta(
      limits{.largest = {1 << 24}, .element_bytes = {sizeof(int)}},
      complexity::linear) = [](std::size_t n) {
    return [orderings = random_orderings(n)]() mutable {
      auto& heap = orderings.next();
      std::ranges::make_heap(heap);
      return heap.front();
    };
  };

  "sort"_theta(limits{.largest = {1 << 24}, .element_bytes = {sizeof(int)}},
               complexity::linearithmic) = [](std::size_t n) {
    return [orderings = random_orderings(n)]() mutable {
      auto& sorted = orderings.next();
      std::ranges::sort(sorted);
      return sorted[sorted.size() / 2];
    };
  };

  "qsort"_theta(limits{.largest = {1 << 24}, .element_bytes = {sizeof(int)}},
                complexity::linearithmic) = [](std::size_t n) {
    return [orderings = random_orderings(n)]() mutable {
      auto& sorted = orderings.next();
      std::qsort(sorted.data(), sorted.size(), sizeof(int),
                 [](const void* a, const void* b) {
                   const auto x = *static_cast<const int*>(a);
                   const auto y = *static_cast<const int*>(b);
                   return (x > y) - (x < y);
                 });
      return sorted[sorted.size() / 2];
    };
  };

  // Beyond the last-level cache, memory bandwidth gives every element the
  // same cost, so the time is linear, with a small constant.  Within and
  // between the caches it is not, so the sizes start at 32 MB, beyond the
  // caches of most computers, though not a 96 MB L3.  Every point sums the
  // start of one 1 GB buffer.  Telling N from N log N needs sizes over a
  // factor of about 3000 at a ratio of the square root of 2, and 32 MB to
  // 1 GB is a factor of 32, so the test cannot decide.  Deciding it would
  // take more memory than a test should, so it runs only on request.
  tag("long") / "accumulate"_theta(limits{.smallest = {1 << 23},
                                          .largest = {1 << 28},
                                          .element_bytes = {sizeof(int)}},
                                   complexity::linear) =
      [values = std::make_shared<const std::vector<int>>(std::size_t{1} << 28,
                                                         1)](std::size_t n) {
        return [values, n] {
          return std::accumulate(
              values->begin(), values->begin() + static_cast<std::ptrdiff_t>(n),
              0);
        };
      };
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
    expect(not complexity::unsettled(slow));
    const auto large = rising(0.02);
    const auto fast = complexity::trend_of(std::span<const double>{large});
    expect(std::abs(fast.change - 0.2 / 1.1) < 1e-12);
    expect(complexity::unsettled(fast));
    const auto falling = std::vector<double>(large.rbegin(), large.rend());
    const auto down = complexity::trend_of(std::span<const double>{falling});
    expect(std::abs(down.z + 54.0 / std::sqrt(165.0)) < 1e-12);
    expect(complexity::unsettled(down));
    const auto level = std::vector<double>(11, 1.0);
    const auto flat = complexity::trend_of(std::span<const double>{level});
    expect(flat.z == 0.0 and flat.change == 0.0);
    expect(not complexity::unsettled(flat));
  };

  "levels"_test = [] {
    // N log N at sizes 16 to 2^20 a square root of 2 apart, costing 60%
    // more per unit of work from 2^12 on: one step, before 4096.
    auto sizes = std::vector<double>{};
    for (auto size = 16.0; size <= 1048576.0; size *= std::numbers::sqrt2) {
      sizes.push_back(std::round(size));
    }
    const auto points = points_of(sizes);
    auto level = std::vector<double>{};
    auto stepped = std::vector<double>{};
    for (const auto n : sizes) {
      level.push_back(n * std::log2(n) + 8.0 * n);
      stepped.push_back(level.back() * (n >= 4096.0 ? 1.6 : 1.0));
    }
    const auto one =
        complexity::levels_of(points, level, {complexity::linearithmic});
    expect(one.starts == std::vector<std::size_t>{0});
    expect(one.anomalies.empty());
    const auto two =
        complexity::levels_of(points, stepped, {complexity::linearithmic});
    const auto step = static_cast<std::size_t>(
        std::ranges::distance(sizes.begin(), std::ranges::find(sizes, 4096.0)));
    expect(two.starts == std::vector<std::size_t>{0, step});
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
        complexity::levels_of(points_of(sizes), values, {complexity::linear});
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
        limits{.smallest = {64}, .largest = {1 << 20}},
        complexity::constant) = [&prepared](std::size_t n) {
      prepared.push_back(n);
      return [n] { return n; };
    };
    // Each size is prepared once to time a call as the sizes grow, and
    // then once more to be measured: m sizes take 2 m.  The sizes are 64
    // times powers of the square root of 2, rounded up, to the largest,
    // 64 times 2^14.
    constexpr auto start = std::array<std::size_t, 12>{
        64, 91, 128, 182, 256, 363, 512, 725, 1024, 1449, 2048, 2897};
    expect(prepared.size() == 58_ul);
    const auto measured = std::vector<std::size_t>(
        prepared.end() - std::ptrdiff_t{29}, prepared.end());
    expect(std::ranges::equal(std::span{measured}.first(start.size()), start));
    expect(std::ranges::is_sorted(measured));
    expect(measured.back() == std::size_t{1} << 20);
  };

  "scaling two sizes"_test = [] {
    auto prepared = std::vector<std::vector<std::size_t>>{};
    "constant work, two sizes"_omicron(
        limits{.smallest = {16, 4}, .largest = {1 << 20, 1 << 20}},
        complexity::term{complexity::constant, complexity::constant}) =
        [&prepared](std::size_t n, std::size_t m) {
          prepared.push_back({n, m});
          return [n, m] { return n + m; };
        };
    expect(not prepared.empty());
    expect(std::ranges::all_of(prepared, [](const auto& point) {
      return point[0] >= 16 and point[1] >= 4;
    }));
  };

  "scaling skip"_test = [] {
    auto prepared = std::size_t{0};
    skip / "skipped"_theta(limits{.largest = {1024}},
                           complexity::linear) = [&prepared](std::size_t n) {
      ++prepared;
      return [n] { return n; };
    };
    expect(prepared == 0_ul);
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
