//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// Tests of the theory of tools/ub_memory_levels, as ub-requirements.md
// states them under "Tests of the theory".  Simulated caches, written
// apart from the theory, take the addresses the tool loads, and their
// misses must match the miss shares of the theory within the deviation
// of the loads.  Times made from the model with known levels must give
// back each level within its interval, and levels in noise alone no
// more often than the significance level.  The expected values come
// from the theory and the parameters, never from the fits.
//
#include "ub_memory_levels.hpp"

#include <algorithm>
#include <array>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <tuple>
#include <vector>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace levels = ub_memory_levels;

namespace {
enum class replacement { least_recently_used, first_in_first_out, random };

constexpr auto replacements =
    std::array{replacement::least_recently_used,
               replacement::first_in_first_out, replacement::random};

/// A cache of sets of ways of blocks, whose set is the block's address
/// modulo the sets, and which replaces by its policy.
class simulated_cache {
 public:
  simulated_cache(std::size_t sets, std::size_t ways, std::size_t block_bytes,
                  replacement policy, std::uint64_t seed)
      : sets_(sets),
        ways_(ways),
        block_bytes_(block_bytes),
        policy_(policy),
        engine_(seed),
        blocks_(sets) {}

  /// Loads the byte at address, and returns whether it hit.
  auto load(std::uint64_t address) -> bool {
    const auto block = address / block_bytes_;
    auto& set = blocks_[block % sets_];
    if (const auto found = std::ranges::find(set, block); found != set.end()) {
      if (policy_ == replacement::least_recently_used) {
        set.erase(found);
        set.insert(set.begin(), block);
      }
      return true;
    }
    if (set.size() < ways_) {
      set.insert(set.begin(), block);
    } else if (policy_ == replacement::random) {
      set[std::uniform_int_distribution<std::size_t>{0, ways_ - 1}(engine_)] =
          block;
    } else {
      set.pop_back();
      set.insert(set.begin(), block);
    }
    return false;
  }

 private:
  std::size_t sets_;
  std::size_t ways_;
  std::size_t block_bytes_;
  replacement policy_;
  std::mt19937_64 engine_;
  std::vector<std::vector<std::uint64_t>> blocks_;
};

/// The frames of pages, each chosen at random when the page is first
/// translated, as an operating system that places pages arbitrarily.
class random_frames {
 public:
  random_frames(std::size_t page_bytes, std::uint64_t seed)
      : page_bytes_(page_bytes), engine_(seed) {}

  auto physical(std::uint64_t address) -> std::uint64_t {
    const auto page = address / page_bytes_;
    auto [frame, inserted] = frames_.try_emplace(page, 0);
    if (inserted) {
      frame->second = std::uniform_int_distribution<std::uint64_t>{
          0, std::uint64_t{1} << 40}(engine_);
    }
    return frame->second * page_bytes_ + address % page_bytes_;
  }

 private:
  std::size_t page_bytes_;
  std::mt19937_64 engine_;
  std::map<std::uint64_t, std::uint64_t> frames_;
};

/// The share of loads uniform over the blocks of a series over pages
/// that miss a cache, after one pass over the blocks, each address
/// first mapped by translate.
auto measured_miss_share(
    simulated_cache& cache, levels::series which, std::size_t pages,
    const levels::geometry& _geometry, std::size_t loads,
    std::mt19937_64& engine,
    const std::function<std::uint64_t(std::uint64_t)>& translate) -> double {
  const auto blocks = levels::blocks_loaded(which, pages, _geometry);
  for (auto block = std::size_t{0}; block != blocks; ++block) {
    std::ignore =
        cache.load(translate(levels::block_address(which, block, _geometry)));
  }
  auto misses = std::size_t{0};
  for (auto i = std::size_t{0}; i != loads; ++i) {
    if (not cache.load(translate(levels::block_address(
            which, levels::index_of(engine(), blocks), _geometry)))) {
      ++misses;
    }
  }
  return static_cast<double>(misses) / static_cast<double>(loads);
}

/// Whether a share measured over trials lies within the binomial
/// deviation of an expected share, at the significance level divided
/// among comparisons.
auto binomially_near(double measured, double expected, std::size_t trials,
                     std::size_t comparisons) -> bool {
  const auto z =
      complexity::normal_quantile(complexity::level_of(comparisons) / 2.0);
  const auto deviation =
      std::sqrt(expected * (1.0 - expected) / static_cast<double>(trials));
  return std::abs(measured - expected) <= z * deviation;
}

auto identity(std::uint64_t address) -> std::uint64_t { return address; }

/// Times of the levels' costs over both series at the sizes of a
/// ladder, repeats of each, each times 1 plus normal noise of relative
/// deviation: t0, a cost for each level, and a descriptor cost for each
/// cache, in the order of levels::columns_of.
auto times_of(const std::vector<levels::level>& _levels,
              const std::vector<double>& costs,
              const std::vector<std::size_t>& ladder, std::size_t repeats,
              const levels::geometry& _geometry, double deviation,
              std::mt19937_64& engine) -> std::vector<levels::observation> {
  auto observations = std::vector<levels::observation>{};
  for (const auto which : {levels::series::line, levels::series::page}) {
    for (const auto pages : ladder) {
      for (auto repeat = std::size_t{0}; repeat != repeats; ++repeat) {
        observations.push_back({.which = which, .pages = pages});
      }
    }
  }
  const auto columns = levels::columns_of(_levels, observations, _geometry);
  auto noise = std::normal_distribution<double>{0.0, deviation};
  for (auto i = std::size_t{0}; i != observations.size(); ++i) {
    auto time = 0.0;
    for (auto k = std::size_t{0}; k != columns.size(); ++k) {
      time += costs.at(k) * columns[k][i];
    }
    observations[i].nanoseconds = time * (1.0 + noise(engine));
  }
  return observations;
}

/// The level of a fit of the same kind as a level and nearest to its
/// capacity, if any.  A cache and a TLB may hold the same bytes.
auto nearest(const levels::levels_fit& found, const levels::level& _level)
    -> std::optional<levels::level_estimate> {
  auto result = std::optional<levels::level_estimate>{};
  const auto distance = [&](const levels::level_estimate& estimate) {
    return std::abs(std::log(estimate.value.capacity / _level.capacity));
  };
  for (const auto& estimate : found.levels) {
    if (estimate.value.kind == _level.kind and
        (not result or distance(estimate) < distance(*result))) {
      result = estimate;
    }
  }
  return result;
}

/// Whether a capacity lies within an estimate's interval.
auto contains(const levels::level_estimate& estimate, double capacity) -> bool {
  return estimate.lower <= capacity and capacity <= estimate.upper;
}

constexpr auto deviation = 0.01;
}  // namespace

int main(int argc, const char** argv) {
  using namespace ut;
  auto engine = std::mt19937_64{20261227};
  const auto small = levels::geometry{.line_bytes = 64, .page_bytes = 512};

  "expected excess"_test = [] {
    // Against the sum over every count, and the hinge at K = 1.
    for (const auto trials : {0u, 1u, 7u, 50u, 200u}) {
      for (const auto p : {1.0, 0.5, 0.125, 1.0 / 64.0}) {
        for (const auto a : {0.5, 1.0, 3.0, 4.5, 12.0, 300.0}) {
          auto probability = std::pow(1.0 - p, trials);
          auto sum = 0.0;
          for (auto k = 0u; k <= trials; ++k) {
            if (p == 1.0) {
              probability = k == trials ? 1.0 : 0.0;
            }
            sum += std::max(0.0, static_cast<double>(k) - a) * probability;
            if (p != 1.0) {
              probability *= static_cast<double>(trials - k) /
                             static_cast<double>(k + 1) * p / (1.0 - p);
            }
          }
          expect(std::abs(levels::expected_excess(trials, p, a) - sum) <=
                 1e-9 * std::max(1e-300, sum))
              << trials << p << a;
        }
      }
    }
    for (const auto pages : {1u, 3u, 8u, 31u, 32u, 33u, 500u}) {
      const auto blocks = pages * 8u;
      expect(std::abs(levels::cache_miss_share(256.0, 1, 8, blocks) -
                      (1.0 - std::min(1.0, 256.0 / blocks))) <= 1e-12)
          << pages;
    }
  };

  "index of"_test = [&] {
    // The high word of the product, at products known exactly, and
    // equal to the high word of a schoolbook product in 16-bit digits
    // at random ones.
    constexpr auto most = std::numeric_limits<std::uint64_t>::max();
    static_assert(levels::high_product(most, most) == most - 1);
    static_assert(levels::high_product(std::uint64_t{1} << 63, 10) == 5);
    static_assert(levels::high_product(most, std::uint64_t{1} << 20) ==
                  (std::uint64_t{1} << 20) - 1);
    static_assert(levels::high_product(0x123456789abcdef0, 1) == 0);
    static_assert(levels::index_of(most, 1000) == 999);
    static_assert(levels::index_of(0, 1000) == 0);
    for (auto i = 0; i != 10000; ++i) {
      const auto u = engine();
      const auto n = engine() >> (i % 64);
      auto digits = std::array<std::uint64_t, 8>{};
      for (auto j = 0; j != 4; ++j) {
        auto carry = std::uint64_t{0};
        for (auto k = 0; k != 4; ++k) {
          const auto sum =
              digits.at(j + k) +
              ((u >> (16 * j)) & 0xffff) * ((n >> (16 * k)) & 0xffff) + carry;
          digits.at(j + k) = sum & 0xffff;
          carry = sum >> 16;
        }
        digits.at(j + 4) += carry;
      }
      const auto high = digits.at(4) | (digits.at(5) << 16) |
                        (digits.at(6) << 32) | (digits.at(7) << 48);
      expect(levels::high_product(u, n) == high) << u << n;
    }
  };

  "pairs"_test = [&] {
    // The second load of a pair misses a cache of 64 lines of 64 bytes
    // when it lies in another line than the first, min(1, s / 64), and
    // that line is not cached, 1 - 64 / 2^21 under uniform first loads.
    constexpr auto words = std::size_t{1} << 24;
    constexpr auto pairs = std::size_t{20000};
    constexpr auto line = 64.0;
    const auto strides = std::vector<std::size_t>{8, 16, 32, 64, 128, 512};
    const auto comparisons = strides.size() * replacements.size();
    for (const auto policy : replacements) {
      auto cache = simulated_cache{1, 64, 64, policy, 1};
      for (const auto stride : strides) {
        const auto firsts = levels::pair_firsts(words, stride / 8);
        auto misses = std::size_t{0};
        for (auto i = std::size_t{0}; i != pairs; ++i) {
          const auto x = levels::index_of(engine(), firsts) * 8;
          std::ignore = cache.load(x);
          if (not cache.load(x + stride)) {
            ++misses;
          }
        }
        const auto expected =
            levels::stride_miss_share(static_cast<double>(stride), line) *
            (1.0 - 64.0 / static_cast<double>(words * 8 / 64));
        expect(binomially_near(static_cast<double>(misses) / pairs, expected,
                               pairs, comparisons))
            << stride << static_cast<double>(misses) / pairs << expected;
      }
    }
  };

  "uniform loads, fully associative"_test = [&] {
    // 1 - min(1, C / N) for C = 256 lines, whatever the replacement.
    constexpr auto loads = std::size_t{20000};
    const auto sizes = std::vector<std::size_t>{4, 8, 32, 33, 64, 128, 512};
    const auto comparisons = sizes.size() * replacements.size();
    for (const auto policy : replacements) {
      for (const auto pages : sizes) {
        auto cache = simulated_cache{1, 256, 64, policy, 2};
        const auto measured = measured_miss_share(
            cache, levels::series::line, pages, small, loads, engine, identity);
        const auto blocks = static_cast<double>(
            levels::blocks_loaded(levels::series::line, pages, small));
        const auto expected = 1.0 - std::min(1.0, 256.0 / blocks);
        expect(binomially_near(measured, expected, loads, comparisons))
            << pages << measured << expected;
      }
    }
  };

  "set-associative within the page"_test = [&] {
    // 8 sets of 32 ways of 64-byte lines, 512 bytes, the page: K = 1,
    // so the theory's E h(N) in both series.
    constexpr auto loads = std::size_t{20000};
    const auto sizes = std::vector<std::size_t>{8, 32, 40, 64, 256};
    const auto comparisons = 2 * sizes.size() * replacements.size();
    const auto cache_level =
        levels::level{.kind = levels::level_kind::cache, .capacity = 256.0};
    for (const auto policy : replacements) {
      for (const auto which : {levels::series::line, levels::series::page}) {
        for (const auto pages : sizes) {
          auto cache = simulated_cache{8, 32, 64, policy, 3};
          const auto measured = measured_miss_share(cache, which, pages, small,
                                                    loads, engine, identity);
          const auto expected =
              levels::miss_share(cache_level, which, pages, small);
          expect(binomially_near(measured, expected, loads, comparisons))
              << pages << measured << expected;
        }
      }
    }
  };

  "colored pages"_test = [&] {
    // 64 sets of 4 ways of 64-byte lines over pages of 512 bytes, so
    // K = 8 colors, C = 256 lines, the frames of the pages at random.
    // The mean miss share of placements must match the theory's E h(N)
    // within the t deviation of the placements.
    constexpr auto loads = std::size_t{4000};
    constexpr auto placements = std::size_t{40};
    const auto line_sizes = std::vector<std::size_t>{8, 16, 24, 32, 48, 64};
    const auto page_sizes = std::vector<std::size_t>{64, 128, 256, 512};
    const auto comparisons =
        (line_sizes.size() + page_sizes.size()) * replacements.size();
    const auto t = std::sqrt(
        complexity::f_quantile(complexity::level_of(comparisons), 1.0,
                               static_cast<double>(placements) - 1.0));
    const auto cache_level = levels::level{
        .kind = levels::level_kind::cache, .capacity = 256.0, .colors = 8};
    for (const auto policy : replacements) {
      for (const auto which : {levels::series::line, levels::series::page}) {
        for (const auto pages :
             which == levels::series::line ? line_sizes : page_sizes) {
          auto shares = std::vector<double>{};
          for (auto placement = std::size_t{0}; placement != placements;
               ++placement) {
            auto cache = simulated_cache{64, 4, 64, policy, placement};
            auto frames = random_frames{512, 1000 + placement};
            shares.push_back(
                measured_miss_share(cache, which, pages, small, loads, engine,
                                    [&](std::uint64_t address) {
                                      return frames.physical(address);
                                    }));
          }
          auto mean = 0.0;
          for (const auto share : shares) {
            mean += share;
          }
          mean /= static_cast<double>(placements);
          auto variance = 0.0;
          for (const auto share : shares) {
            variance += (share - mean) * (share - mean);
          }
          variance /= static_cast<double>(placements) - 1.0;
          const auto expected =
              levels::miss_share(cache_level, which, pages, small);
          expect(std::abs(mean - expected) <=
                 t * std::sqrt(variance / static_cast<double>(placements)))
              << pages << mean << expected;
        }
      }
    }
  };

  "TLB"_test = [&] {
    // A TLB of 32 entries, a fully associative cache of pages: 1 -
    // min(1, E / x) in both series.
    constexpr auto loads = std::size_t{20000};
    const auto sizes = std::vector<std::size_t>{8, 32, 40, 64, 512};
    const auto comparisons = 2 * sizes.size() * replacements.size();
    const auto tlb =
        levels::level{.kind = levels::level_kind::tlb, .capacity = 32.0};
    for (const auto policy : replacements) {
      for (const auto which : {levels::series::line, levels::series::page}) {
        for (const auto pages : sizes) {
          auto cache = simulated_cache{1, 32, 512, policy, 4};
          const auto measured = measured_miss_share(cache, which, pages, small,
                                                    loads, engine, identity);
          const auto expected = levels::miss_share(tlb, which, pages, small);
          expect(binomially_near(measured, expected, loads, comparisons))
              << pages << measured << expected;
        }
      }
    }
  };

  "line and page from times"_test = [&] {
    // t(s) = 10 + 50 min(1, s / 128) + 20 min(1, s / 16384), 3 repeats.
    auto strides = std::vector<std::size_t>{};
    auto times = std::vector<double>{};
    auto noise = std::normal_distribution<double>{0.0, deviation};
    for (auto stride = std::size_t{8}; stride <= (std::size_t{1} << 22);
         stride *= 2) {
      for (auto repeat = 0; repeat != 3; ++repeat) {
        const auto s = static_cast<double>(stride);
        strides.push_back(stride);
        times.push_back((10.0 + 50.0 * levels::stride_miss_share(s, 128.0) +
                         20.0 * levels::stride_miss_share(s, 16384.0)) *
                        (1.0 + noise(engine)));
      }
    }
    const auto found = levels::fit_blocks(strides, times, {}, {});
    expect(found.line.identified and found.page.identified);
    expect(found.line.lower <= 128u and 128u <= found.line.upper)
        << found.line.bytes;
    expect(found.page.lower <= 16384u and 16384u <= found.page.upper)
        << found.page.bytes;
  };

  // Lines of 64 bytes, pages of 1024, sizes of 1 to 2^14 pages, 4 for
  // each factor of 2, 3 repeats.
  const auto model = levels::geometry{.line_bytes = 64, .page_bytes = 1024};
  constexpr auto sizes_per_octave = std::size_t{4};
  const auto ladder = levels::ladder_of(std::size_t{1} << 14, sizes_per_octave);

  "levels from times"_test = [&] {
    // A cache of 512 lines with K = 1, a TLB of 24 entries, a cache of
    // 8192 lines in 64 colors of 8 ways, and a TLB of 1024 entries, with
    // the descriptor costs of both caches.
    const auto truth = std::vector<levels::level>{
        {.kind = levels::level_kind::cache, .capacity = 512.0},
        {.kind = levels::level_kind::tlb, .capacity = 24.0},
        {.kind = levels::level_kind::cache, .capacity = 8192.0, .colors = 64},
        {.kind = levels::level_kind::tlb, .capacity = 1024.0}};
    const auto costs =
        std::vector<double>{2.0, 8.0, 5.0, 60.0, 20.0, 10.0, 10.0};
    const auto observations =
        times_of(truth, costs, ladder, 3, model, deviation, engine);
    const auto found = levels::fit_levels(observations, model, 0.05);
    expect(found.levels.size() == truth.size()) << found.levels.size();
    for (const auto& _level : truth) {
      const auto estimate = nearest(found, _level);
      expect(estimate.has_value() and estimate->value.kind == _level.kind and
             estimate->value.colors == _level.colors and
             contains(*estimate, _level.capacity))
          << levels::bytes_of(_level, model)
          << (estimate ? estimate->value.capacity : 0.0)
          << (estimate ? estimate->lower : 0.0)
          << (estimate ? estimate->upper : 0.0);
    }
  };

  "a cache and a TLB at one place in the line series"_test = [&] {
    // A cache of 4096 lines fills at 256 pages in the line series, as a
    // TLB of 256 entries does, and at 4096 pages in the page series.
    const auto truth = std::vector<levels::level>{
        {.kind = levels::level_kind::tlb, .capacity = 256.0},
        {.kind = levels::level_kind::cache, .capacity = 4096.0}};
    const auto costs = std::vector<double>{2.0, 20.0, 40.0, 10.0};
    const auto observations =
        times_of(truth, costs, ladder, 3, model, deviation, engine);
    const auto found = levels::fit_levels(observations, model, 0.05);
    expect(found.levels.size() == truth.size()) << found.levels.size();
    for (const auto& _level : truth) {
      const auto estimate = nearest(found, _level);
      expect(estimate.has_value() and estimate->value.kind == _level.kind and
             contains(*estimate, _level.capacity))
          << levels::bytes_of(_level, model)
          << (estimate ? estimate->value.capacity : 0.0)
          << (estimate ? estimate->lower : 0.0)
          << (estimate ? estimate->upper : 0.0);
    }
  };

  "addresses"_test = [&] {
    // Line index of the line series, and line index modulo G of page
    // index of the page series, by their definitions.
    for (auto i = 0; i != 10000; ++i) {
      const auto index = static_cast<std::size_t>(engine() >> 40);
      expect(levels::block_address(levels::series::line, index, model) ==
             index * model.line_bytes);
      expect(levels::block_address(levels::series::page, index, model) ==
             index * model.page_bytes +
                 index % model.lines_per_page() * model.line_bytes)
          << index;
    }
  };

  "one t0"_test = [&] {
    // Times with one t0 differ at one page at the significance level,
    // 0.001, about 0.1 times in 100 runs, and more than 2 with
    // probability below 0.0002.  Times whose t0 is 1.5 times larger in
    // the page series, as a division in the address of a load makes it,
    // differ in every run.
    auto differ = 0;
    auto differ_apart = 0;
    constexpr auto runs = 100;
    for (auto run = 0; run != runs; ++run) {
      auto observations =
          times_of({}, {6.0}, ladder, 3, model, deviation, engine);
      if (levels::one_page_probability(observations) <
          levels::complexity::significance_level) {
        ++differ;
      }
      for (auto& point : observations) {
        if (point.which == levels::series::page) {
          point.nanoseconds *= 1.5;
        }
      }
      if (levels::one_page_probability(observations) <
          levels::complexity::significance_level) {
        ++differ_apart;
      }
    }
    expect(differ <= 2_i) << differ << "of" << runs;
    expect(differ_apart == runs) << differ_apart << "of" << runs;
  };

  "repeat time"_test = [&] {
    // The least and the median by their definitions.
    using levels::estimator;
    expect(levels::repeat_time({3.0, 1.0, 2.0}, estimator::least) == 1.0_d);
    expect(levels::repeat_time({3.0, 1.0, 2.0}, estimator::median) == 2.0_d);
    expect(levels::repeat_time({4.0, 1.0, 3.0, 2.0}, estimator::median) ==
           2.5_d);
    expect(levels::repeat_time({5.0}, estimator::median) == 5.0_d);

    // Chunks of binomial misses: the least lies below the mean by less
    // than the expected largest of k standard normal deviates bounds,
    // sqrt(2 ln k) deviations, and the median by less than its own
    // deviation, sqrt(pi / 2 / k) deviations, over the trials.  Fewer
    // than half of the chunks delayed by any time leave the median
    // among the undelayed chunks.
    constexpr auto chunks = 16;
    constexpr auto per_chunk = 4096;
    constexpr auto share = 0.25;
    constexpr auto trials = 2000;
    const auto deviation_of_share =
        std::sqrt(share * (1.0 - share) / per_chunk);
    auto misses = std::binomial_distribution<int>{per_chunk, share};
    auto least_sum = 0.0;
    auto median_sum = 0.0;
    auto median_among = 0;
    for (auto trial = 0; trial != trials; ++trial) {
      auto times = std::vector<double>{};
      for (auto chunk = 0; chunk != chunks; ++chunk) {
        times.push_back(static_cast<double>(misses(engine)) / per_chunk);
      }
      least_sum += levels::repeat_time(times, estimator::least);
      median_sum += levels::repeat_time(times, estimator::median);
      auto delayed = times;
      for (auto chunk = 0; chunk != chunks / 2 - 1; ++chunk) {
        delayed[static_cast<std::size_t>(chunk)] += 1000.0;
      }
      const auto median = levels::repeat_time(delayed, estimator::median);
      const auto undelayed = std::span{delayed}.subspan(chunks / 2 - 1);
      if (std::ranges::min(undelayed) <= median and
          median <= std::ranges::max(undelayed)) {
        ++median_among;
      }
    }
    const auto least_bias = (share - least_sum / trials) / deviation_of_share;
    const auto median_bias = (share - median_sum / trials) / deviation_of_share;
    expect(least_bias > 0.0_d and
           least_bias < std::sqrt(2.0 * std::log(chunks)))
        << least_bias;
    expect(std::abs(median_bias) <
           4.0 * std::sqrt(1.5707963267948966 / chunks / trials))
        << median_bias;
    expect(median_among == trials) << median_among;
  };

  "documented levels"_test = [] {
    const auto l1d = levels::documented_of("performance:cache:131072");
    expect(fatal(l1d.has_value()));
    expect(l1d->core == "performance" and
           l1d->kind == levels::level_kind::cache and l1d->size == 131072u and
           not l1d->shared);
    const auto l2 = levels::documented_of("efficiency:cache:4194304:shared");
    expect(fatal(l2.has_value()));
    expect(l2->shared and l2->size == 4194304u);
    const auto tlb = levels::documented_of("performance:tlb:3072");
    expect(fatal(tlb.has_value()));
    expect(tlb->kind == levels::level_kind::tlb and tlb->size == 3072u);
    for (const auto text :
         {"", "performance", "performance:cache", ":cache:64",
          "performance:disk:64", "performance:cache:0", "performance:cache:64x",
          "performance:cache:64:private", "performance:cache:64:shared:more"}) {
      expect(not levels::documented_of(text).has_value()) << text;
    }
  };

  "comparison"_test = [] {
    // The M1 Max levels, lines of 128 bytes and pages of 16384 bytes.
    const auto geometry =
        levels::geometry{.line_bytes = 128, .page_bytes = 16384};
    const auto documented = std::vector<levels::documented_level>{
        *levels::documented_of("performance:cache:131072"),
        *levels::documented_of("performance:cache:12582912:shared"),
        *levels::documented_of("efficiency:cache:65536"),
        *levels::documented_of("efficiency:cache:4194304:shared")};
    const auto cache = [](double capacity, double lower, double upper) {
      return levels::level_estimate{
          .value = {.kind = levels::level_kind::cache, .capacity = capacity},
          .lower = lower,
          .upper = upper};
    };
    const auto tlb = levels::level_estimate{
        .value = {.kind = levels::level_kind::tlb, .capacity = 160.0},
        .lower = 100.0,
        .upper = 200.0};
    const auto l1d = cache(1000.0, 900.0, 1100.0);
    const auto none = std::optional<std::string>{};

    // The performance kind from the L1d, the shared L2 below its size
    // passes, a level beyond the documented ones is not checked, and a
    // TLB not documented is beyond them too.
    const auto below = std::vector{l1d, tlb, cache(80000.0, 75000.0, 85000.0),
                                   cache(300000.0, 280000.0, 320000.0)};
    const auto passed =
        levels::compare(below, documented, geometry, none, false);
    expect(passed.core == std::optional<std::string>{"performance"});
    expect(passed.passed);
    expect(passed.levels.size() == 2u and passed.beyond.size() == 2u);

    // With no other program running the shared L2 below its size fails.
    expect(not levels::compare(below, documented, geometry, none, true).passed);

    // A shared L2 wholly above its size fails.
    const auto above = std::vector{l1d, cache(150000.0, 140000.0, 160000.0)};
    expect(
        not levels::compare(above, documented, geometry, none, false).passed);

    // A private L1d outside its interval, here the efficiency kind's,
    // fails when that kind is given.
    const auto given = std::optional<std::string>{"efficiency"};
    expect(
        not levels::compare(below, documented, geometry, given, false).passed);

    // A documented level without a level found fails.
    const auto missing = std::vector{l1d};
    const auto lacking =
        levels::compare(missing, documented, geometry, none, false);
    expect(not lacking.passed);
    expect(lacking.levels.size() == 2u and not lacking.levels[1].found);

    // No kind of core when the smallest cache matches neither, or both.
    const auto neither = std::vector{cache(2600.0, 1700.0, 3200.0)};
    expect(not levels::compare(neither, documented, geometry, none, false)
                   .core.has_value());
    const auto both = std::vector{cache(700.0, 400.0, 1200.0)};
    expect(not levels::compare(both, documented, geometry, none, false)
                   .core.has_value());
  };

  "levels in noise"_test = [&] {
    // Constant times with noise alone: a level is found at the
    // significance level, 0.001, about 0.1 times in 100 runs, and more
    // than 2 with probability below 0.0002.
    auto found_levels = 0;
    constexpr auto runs = 100;
    for (auto run = 0; run != runs; ++run) {
      const auto observations =
          times_of({}, {10.0}, ladder, 3, model, deviation, engine);
      if (not levels::fit_levels(observations, model, 0.05).levels.empty()) {
        ++found_levels;
      }
    }
    ut::log << "levels found in noise: " << found_levels << " of " << runs
            << '\n';
    expect(found_levels <= 2_i) << found_levels << "of" << runs;
  };

  return cfg<override>.run({.argc = argc, .argv = argv});
}
