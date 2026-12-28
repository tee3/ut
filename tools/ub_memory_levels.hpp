//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// The theory of tools/ub_memory_levels, as ub-requirements.md states it
// under "Measuring the levels": the addresses the measurement loads,
// the share of the loads that miss a level, and the fits of the line,
// the page and the levels.  The tool and its tests share it.
//
#pragma once

#include <algorithm>
#include <bit>
#include <boost/ut/ub.hpp>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace ub_memory_levels {
namespace complexity = boost::ut::complexity;

/// The two series of uniform loads: every line of the memory, or one
/// line of each page.
enum class series { line, page };

/// A cache, whose block is the line, or a TLB, whose block is the page.
enum class level_kind { cache, tlb };

/// The line and the page of a computer, each a power of 2 bytes.
struct geometry {
  std::size_t line_bytes{};
  std::size_t page_bytes{};

  /// G, the lines of a page, the positions within a page.
  [[nodiscard]] auto lines_per_page() const -> std::size_t {
    return page_bytes / line_bytes;
  }
};

/// A level of the memory: a cache of capacity lines whose sets lie in
/// colors groups, or a TLB of capacity entries.
struct level {
  level_kind kind{};
  double capacity{};
  std::size_t colors{1};
};

/// The bytes a level holds: its lines or its entries times its block.
[[nodiscard]] inline auto bytes_of(const level& _level,
                                   const geometry& _geometry) -> double {
  return _level.capacity * static_cast<double>(_level.kind == level_kind::cache
                                                   ? _geometry.line_bytes
                                                   : _geometry.page_bytes);
}

/// The high 64 bits of the 128-bit product of u and n, from their 32-bit
/// halves.
[[nodiscard]] constexpr auto high_product(std::uint64_t u, std::uint64_t n)
    -> std::uint64_t {
  constexpr auto half = std::uint64_t{0xffffffff};
  const auto low_low = (u & half) * (n & half);
  const auto high_low = (u >> 32) * (n & half);
  const auto low_high = (u & half) * (n >> 32);
  const auto high_high = (u >> 32) * (n >> 32);
  const auto middle = (low_low >> 32) + (high_low & half) + (low_high & half);
  return high_high + (high_low >> 32) + (low_high >> 32) + (middle >> 32);
}

/// An index below n from u, a 64-bit output of a random engine:
/// floor(u n / 2^64), the multiplication method of Lemire without its
/// rejection.  It takes the same time for every n, and each index has a
/// probability within n / 2^64 of 1 / n.
[[nodiscard]] constexpr auto index_of(std::uint64_t u, std::uint64_t n)
    -> std::uint64_t {
  return high_product(u, n);
}

/// The first addresses of pairs a stride apart over words of memory, in
/// words, number words less the stride, as the second must lie within
/// the memory too.
[[nodiscard]] constexpr auto pair_firsts(std::size_t words,
                                         std::size_t stride_words)
    -> std::size_t {
  return words - stride_words;
}

/// The share of the second loads of pairs a stride apart that lie in
/// another block than the first: min(1, s / B).
[[nodiscard]] inline auto stride_miss_share(double stride, double block)
    -> double {
  return std::min(1.0, stride / block);
}

/// The blocks a series loads over pages: every line of them for the
/// line series, one line of each for the page series.
[[nodiscard]] inline auto blocks_loaded(series _series, std::size_t pages,
                                        const geometry& _geometry)
    -> std::size_t {
  return _series == series::line ? pages * _geometry.lines_per_page() : pages;
}

/// The address of a block of a series as index times a stride plus
/// the index masked times the line: the stride is the line and the
/// mask 0 for the line series, and the stride is the page and the mask
/// G - 1 for the page series, line index modulo G of page index, so
/// that its lines spread evenly over the positions within a page.  Both
/// series take the same instructions, so the time of a load outside
/// the memory, t0, is one for both.  G is a power of 2.
struct addressing {
  std::size_t stride{};
  std::size_t mask{};
  std::size_t line_bytes{};
};

[[nodiscard]] inline auto addressing_of(series _series,
                                        const geometry& _geometry)
    -> addressing {
  assert(std::has_single_bit(_geometry.lines_per_page()));
  return _series == series::line
             ? addressing{.stride = _geometry.line_bytes,
                          .mask = 0,
                          .line_bytes = _geometry.line_bytes}
             : addressing{.stride = _geometry.page_bytes,
                          .mask = _geometry.lines_per_page() - 1,
                          .line_bytes = _geometry.line_bytes};
}

[[nodiscard]] constexpr auto address_of(const addressing& _addressing,
                                        std::size_t index) -> std::size_t {
  return index * _addressing.stride +
         (index & _addressing.mask) * _addressing.line_bytes;
}

/// The byte address of block index of a series.
[[nodiscard]] inline auto block_address(series _series, std::size_t index,
                                        const geometry& _geometry)
    -> std::size_t {
  return address_of(addressing_of(_series, _geometry), index);
}

/// E (X - a)+ for X binomial with trials and probability p, the count
/// past a, summed from the first count past a to 40 standard deviations
/// and 40 counts past the mean, beyond which the binomial probabilities
/// are below the precision of a double.  Summing the excess, not E
/// min(X, a) = E X - E (X - a)+, keeps a small excess exact.
[[nodiscard]] inline auto expected_excess(std::size_t trials, double p,
                                          double a) -> double {
  const auto n = static_cast<double>(trials);
  if (a >= n) {
    return 0.0;
  }
  if (p >= 1.0) {
    return n - a;
  }
  constexpr auto deviations = 40.0;
  const auto mean = n * p;
  const auto first = std::floor(a) + 1.0;
  const auto last = std::min(
      n,
      std::ceil(mean + deviations * std::sqrt(mean * (1.0 - p)) + deviations));
  auto probability =
      std::exp(std::lgamma(n + 1.0) - std::lgamma(first + 1.0) -
               std::lgamma(n - first + 1.0) + first * std::log(p) +
               (n - first) * std::log1p(-p));
  auto result = 0.0;
  for (auto k = first; k <= last; k += 1.0) {
    result += (k - a) * probability;
    probability *= (n - k) / (k + 1.0) * p / (1.0 - p);
  }
  return result;
}

/// 1 - E h(N), the share of uniform loads over blocks that miss a cache
/// of capacity lines in colors groups of G sets each, the blocks spread
/// evenly over the G positions within a page: G K / N times E (X - a)+,
/// X binomial with N / G trials and probability 1 / K, a = C / (G K),
/// with the positions that hold one block more taken apart.
[[nodiscard]] inline auto cache_miss_share(double capacity, std::size_t colors,
                                           std::size_t positions,
                                           std::size_t blocks) -> double {
  if (blocks == 0) {
    return 0.0;
  }
  const auto ways = capacity / static_cast<double>(positions * colors);
  const auto p = 1.0 / static_cast<double>(colors);
  const auto trials = blocks / positions;
  const auto more = blocks % positions;
  const auto misses =
      static_cast<double>(colors) *
      (static_cast<double>(more) * expected_excess(trials + 1, p, ways) +
       static_cast<double>(positions - more) *
           expected_excess(trials, p, ways));
  return std::min(1.0, misses / static_cast<double>(blocks));
}

/// The share of the loads of a series over pages that miss a level: 1 -
/// min(1, E / x) for a TLB of E entries, and 1 - E h(N) for a cache over
/// the N blocks the series loads.
[[nodiscard]] inline auto miss_share(const level& _level, series _series,
                                     std::size_t pages,
                                     const geometry& _geometry) -> double {
  if (_level.kind == level_kind::tlb) {
    return 1.0 - std::min(1.0, _level.capacity / static_cast<double>(pages));
  }
  return cache_miss_share(_level.capacity, _level.colors,
                          _geometry.lines_per_page(),
                          blocks_loaded(_series, pages, _geometry));
}

/// The bytes of a page's descriptor in the page table on AArch64.
inline constexpr auto descriptor_bytes = std::size_t{8};

/// The share of the loads over pages, of either series, that miss the
/// largest TLB and then miss a cache with the page's descriptor: m_E(x)
/// times the cache's miss share over the 8 x / L lines of the
/// descriptors.
[[nodiscard]] inline auto descriptor_miss_share(const level& cache,
                                                const level& largest_tlb,
                                                std::size_t pages,
                                                const geometry& _geometry)
    -> double {
  const auto lines = (descriptor_bytes * pages + _geometry.line_bytes - 1) /
                     _geometry.line_bytes;
  return miss_share(largest_tlb, series::page, pages, _geometry) *
         cache_miss_share(cache.capacity, cache.colors,
                          _geometry.lines_per_page(), lines);
}

/// The x, in pages, at which a level fills in a series: E for a TLB, and
/// C / G in the line series and C in the page series for a cache of C
/// lines.
[[nodiscard]] inline auto place_of(const level& _level, series _series,
                                   const geometry& _geometry) -> double {
  return _level.kind == level_kind::cache and _series == series::line
             ? _level.capacity / static_cast<double>(_geometry.lines_per_page())
             : _level.capacity;
}

/// The pure error of values measured in groups, each value with the
/// index of its group: the variance of the values relative to the mean
/// of their group, pooled with the number of values less one of each
/// group as degrees of freedom.  Without repeats it is the noise no
/// measurement gives, which comparisons floor at the least they count.
[[nodiscard]] inline auto pure_error(std::span<const double> values,
                                     std::span<const std::size_t> groups)
    -> complexity::noise {
  auto members = std::map<std::size_t, std::vector<double>>{};
  for (auto i = std::size_t{0}; i != values.size(); ++i) {
    members[groups[i]].push_back(values[i]);
  }
  auto squares = 0.0;
  auto freedom = 0.0;
  for (const auto& [group, group_values] : members) {
    auto mean = 0.0;
    for (const auto value : group_values) {
      mean += value;
    }
    mean /= static_cast<double>(group_values.size());
    for (const auto value : group_values) {
      squares += (value - mean) * (value - mean) / (mean * mean);
    }
    freedom += static_cast<double>(group_values.size()) - 1.0;
  }
  if (freedom == 0.0) {
    return complexity::noise{};
  }
  return complexity::noise{.variance = squares / freedom, .freedom = freedom};
}

/// A block estimated among candidates, with its interval, or given.
struct block_estimate {
  std::size_t bytes{};
  std::size_t lower{};
  std::size_t upper{};
  bool identified{};
};

/// The line and the page fitted to the times of pairs.
struct blocks_fit {
  block_estimate line{};
  block_estimate page{};
  complexity::fit linear{};
};

/// Fits t(s) = t0 + c min(1, s / L) + d min(1, s / P) to the times of
/// pairs at strides, each time with its stride, over every L < P among
/// the distinct strides, L above the smallest and P below the largest,
/// where c and d are at least 0, or at the line or the page given.  The
/// pair of the least squares is the estimate.  Each block counts only
/// when its term reduces the squares significantly against the fit
/// without it, at the significance level divided among its candidates,
/// and its interval is the candidates whose least squares over the other
/// stay within those of the best times 1 + F / (n - p), F at the
/// significance level, as for nonlinear least squares (Bates and Watts).
[[nodiscard]] inline auto fit_blocks(std::span<const std::size_t> strides,
                                     std::span<const double> times,
                                     std::optional<std::size_t> given_line,
                                     std::optional<std::size_t> given_page)
    -> blocks_fit {
  auto distinct = std::vector<std::size_t>(strides.begin(), strides.end());
  std::ranges::sort(distinct);
  distinct.erase(std::ranges::unique(distinct).begin(), distinct.end());
  auto groups = std::vector<std::size_t>{};
  for (const auto stride : strides) {
    groups.push_back(static_cast<std::size_t>(
        std::ranges::lower_bound(distinct, stride) - distinct.begin()));
  }
  const auto noise = pure_error(times, groups);
  const auto column_of = [&](std::optional<std::size_t> block) {
    auto column = std::vector<double>{};
    for (const auto stride : strides) {
      column.push_back(block ? stride_miss_share(static_cast<double>(stride),
                                                 static_cast<double>(*block))
                             : 1.0);
    }
    return column;
  };
  const auto fit_of =
      [&](std::optional<std::size_t> line,
          std::optional<std::size_t> page) -> std::optional<complexity::fit> {
    auto columns = std::vector<std::vector<double>>{column_of({})};
    if (line) {
      columns.push_back(column_of(line));
    }
    if (page) {
      columns.push_back(column_of(page));
    }
    auto result = complexity::least_squares(columns, times);
    if (std::ranges::any_of(std::span{result.coefficients}.subspan(1),
                            [](double c) { return c < 0.0; })) {
      return std::nullopt;
    }
    return result;
  };
  const auto inner =
      distinct.size() < 3
          ? std::vector<std::size_t>{}
          : std::vector<std::size_t>(distinct.begin() + 1, distinct.end() - 1);
  const auto lines = given_line ? std::vector<std::size_t>{*given_line} : inner;
  const auto pages = given_page ? std::vector<std::size_t>{*given_page} : inner;
  constexpr auto infinite = std::numeric_limits<double>::infinity();
  auto squares = std::map<std::pair<std::size_t, std::size_t>, double>{};
  auto best = std::pair<std::size_t, std::size_t>{};
  auto best_fit = std::optional<complexity::fit>{};
  for (const auto line : lines) {
    for (const auto page : pages) {
      if (page <= line) {
        continue;
      }
      const auto _fit = fit_of(line, page);
      squares[{line, page}] = _fit ? _fit->squares : infinite;
      if (_fit and (not best_fit or _fit->squares < best_fit->squares)) {
        best = {line, page};
        best_fit = _fit;
      }
    }
  }
  auto result = blocks_fit{};
  if (not best_fit) {
    return result;
  }
  result.linear = *best_fit;
  const auto freedom = static_cast<double>(times.size()) -
                       static_cast<double>(best_fit->parameters) - 2.0;
  const auto allowed =
      freedom < 1.0
          ? best_fit->squares
          : best_fit->squares *
                (1.0 + complexity::f_quantile(complexity::significance_level,
                                              1.0, freedom) /
                           freedom);
  // The estimate of one block: its least squares over the other block
  // at each candidate, its significance and its interval.
  const auto estimate = [&](const std::vector<std::size_t>& candidates,
                            std::size_t chosen, bool is_line,
                            bool given) -> block_estimate {
    auto profile = std::vector<double>{};
    for (const auto candidate : candidates) {
      auto least = infinite;
      for (const auto& [key, value] : squares) {
        if ((is_line ? key.first : key.second) == candidate) {
          least = std::min(least, value);
        }
      }
      profile.push_back(least);
    }
    const auto at = static_cast<std::size_t>(
        std::ranges::find(candidates, chosen) - candidates.begin());
    auto low = at;
    while (low != 0 and profile[low - 1] <= allowed) {
      --low;
    }
    auto high = at;
    while (high + 1 != candidates.size() and profile[high + 1] <= allowed) {
      ++high;
    }
    const auto without =
        is_line ? fit_of({}, best.second) : fit_of(best.first, {});
    const auto identified =
        given or
        (without and complexity::reduction_probability(
                         without->squares - best_fit->squares, 1, noise) <
                         complexity::level_of(candidates.size()));
    return block_estimate{.bytes = chosen,
                          .lower = candidates[low],
                          .upper = candidates[high],
                          .identified = identified};
  };
  result.line = estimate(lines, best.first, true, given_line.has_value());
  result.page = estimate(pages, best.second, false, given_page.has_value());
  return result;
}

/// The sizes, in pages, from 1 page to most_pages, the distinct pages
/// nearest 2^(k / sizes_per_octave).
[[nodiscard]] inline auto ladder_of(std::size_t most_pages,
                                    std::size_t sizes_per_octave)
    -> std::vector<std::size_t> {
  auto ladder = std::vector<std::size_t>{};
  for (auto k = std::size_t{0};; ++k) {
    const auto pages = static_cast<std::size_t>(std::llround(std::exp2(
        static_cast<double>(k) / static_cast<double>(sizes_per_octave))));
    if (pages > most_pages) {
      return ladder;
    }
    if (ladder.empty() or pages != ladder.back()) {
      ladder.push_back(pages);
    }
  }
}

/// The time of one load of a series over pages, measured.
struct observation {
  series which{};
  std::size_t pages{};
  double nanoseconds{};
};

/// The pure error of observations, each series at each size a group.
[[nodiscard]] inline auto noise_of(std::span<const observation> observations)
    -> complexity::noise {
  auto values = std::vector<double>{};
  auto groups = std::vector<std::size_t>{};
  for (const auto& point : observations) {
    values.push_back(point.nanoseconds);
    groups.push_back(2 * point.pages + (point.which == series::page ? 1 : 0));
  }
  return pure_error(values, groups);
}

/// The probability that noise alone makes the times of the two series
/// at one page differ by as much as they do.  At one page both series
/// hit every level, so the sum of costs gives both the time t0, and a
/// probability below the significance level rejects one t0.
[[nodiscard]] inline auto one_page_probability(
    std::span<const observation> observations) -> double {
  auto values = std::vector<double>{};
  auto page = std::vector<double>{};
  for (const auto& point : observations) {
    if (point.pages == 1) {
      values.push_back(point.nanoseconds);
      page.push_back(point.which == series::page ? 1.0 : 0.0);
    }
  }
  const auto ones = std::vector<double>(values.size(), 1.0);
  const auto one = complexity::least_squares({ones}, values);
  const auto two = complexity::least_squares({ones, page}, values);
  return complexity::reduction_probability(one.squares - two.squares, 1,
                                           noise_of(observations));
}

/// A level found with the interval of its capacity.
struct level_estimate {
  level value{};
  double lower{};
  double upper{};
};

/// The levels fitted to the times of both series, in order of their
/// bytes, and the least squares fit at them.
struct levels_fit {
  std::vector<level_estimate> levels{};
  complexity::fit linear{};
};

/// The columns of the levels for the observations: a constant, one t0
/// for both series, the miss share of each level, one cost for both
/// series, and, with a TLB, the descriptor miss share of each cache
/// over the largest TLB.
[[nodiscard]] inline auto columns_of(std::span<const level> levels,
                                     std::span<const observation> observations,
                                     const geometry& _geometry)
    -> std::vector<std::vector<double>> {
  auto columns = std::vector<std::vector<double>>{
      std::vector<double>(observations.size(), 1.0)};
  for (const auto& _level : levels) {
    auto column = std::vector<double>{};
    for (const auto& point : observations) {
      column.push_back(miss_share(_level, point.which, point.pages, _geometry));
    }
    columns.push_back(std::move(column));
  }
  auto largest_tlb = std::optional<level>{};
  for (const auto& _level : levels) {
    if (_level.kind == level_kind::tlb and
        (not largest_tlb or _level.capacity > largest_tlb->capacity)) {
      largest_tlb = _level;
    }
  }
  if (largest_tlb) {
    for (const auto& _level : levels) {
      if (_level.kind != level_kind::cache) {
        continue;
      }
      auto column = std::vector<double>{};
      for (const auto& point : observations) {
        column.push_back(descriptor_miss_share(_level, *largest_tlb,
                                               point.pages, _geometry));
      }
      columns.push_back(std::move(column));
    }
  }
  return columns;
}

/// Fits levels to the times of both series, as ub-requirements.md
/// states under "Caches and TLBs together" and "The number of levels".
/// The capacities searched are the geometric means of neighbouring sizes
/// as places in a series.  Levels are added one at a time, each of
/// either kind with K = 1, the candidate of the least squares where the
/// costs are at least 0, while it reduces the squares significantly at
/// the significance level divided among the candidates searched, up to
/// 1 / trimming - 1 levels, and each is searched again with the others
/// at theirs.  Then each cache's K > 1, a power of 2 with at least one
/// way, counts when it reduces the squares significantly at the level
/// divided among the candidates of capacity and K.  Each level's
/// interval is the capacities of its kind and K, with the others at
/// theirs, whose squares stay within those of the best times 1 + F /
/// (n - p).
[[nodiscard]] inline auto fit_levels(std::span<const observation> observations,
                                     const geometry& _geometry, double trimming)
    -> levels_fit {
  auto ladder = std::vector<std::size_t>{};
  auto values = std::vector<double>{};
  for (const auto& point : observations) {
    ladder.push_back(point.pages);
    values.push_back(point.nanoseconds);
  }
  std::ranges::sort(ladder);
  ladder.erase(std::ranges::unique(ladder).begin(), ladder.end());
  const auto noise = noise_of(observations);
  const auto sizes = ladder.size();
  const auto least = std::max(
      std::size_t{1}, static_cast<std::size_t>(
                          std::ceil(trimming * static_cast<double>(sizes))));
  const auto most = static_cast<std::size_t>(std::floor(1.0 / trimming)) - 1;
  const auto positions = static_cast<double>(_geometry.lines_per_page());
  const auto below = [&](double x) {
    return static_cast<std::size_t>(
        std::ranges::lower_bound(
            ladder, x, [](double a, double b) { return a < b; },
            [](std::size_t s) { return static_cast<double>(s); }) -
        ladder.begin());
  };
  auto places = std::vector<double>{};
  for (auto i = std::size_t{1}; i < sizes; ++i) {
    places.push_back(std::sqrt(static_cast<double>(ladder[i - 1]) *
                               static_cast<double>(ladder[i])));
  }
  // The capacities of each kind: a TLB's entries at each place, and a
  // cache's lines at each place in the line series and in the page
  // series.
  auto tlb_capacities = places;
  auto cache_capacities = places;
  for (const auto x : places) {
    cache_capacities.push_back(x * positions);
  }
  std::ranges::sort(cache_capacities);
  cache_capacities.erase(std::ranges::unique(cache_capacities).begin(),
                         cache_capacities.end());

  // Whether a level has, in at least one series, least sizes below and
  // above its place and between it and the place of every other level.
  const auto trimmed = [&](const level& candidate,
                           std::span<const level> others) {
    for (const auto which : {series::line, series::page}) {
      const auto under = below(place_of(candidate, which, _geometry));
      if (under < least or sizes - under < least) {
        continue;
      }
      if (std::ranges::all_of(others, [&](const level& other) {
            const auto other_under = below(place_of(other, which, _geometry));
            return (under > other_under ? under - other_under
                                        : other_under - under) >= least;
          })) {
        return true;
      }
    }
    return false;
  };
  // The least squares with every cost at least 0, or none when a level's
  // cost is negative.  The descriptor costs follow from the levels, so
  // they are constrained rather than searched: the constrained least
  // squares is the least of the fits over the subsets of the descriptor
  // columns whose costs are all at least 0, a left-out column a column
  // of zeros with the cost 0.
  const auto fit_of =
      [&](std::span<const level> levels) -> std::optional<complexity::fit> {
    const auto all = columns_of(levels, observations, _geometry);
    const auto kept = 1 + levels.size();
    const auto descriptors = all.size() - kept;
    auto result = std::optional<complexity::fit>{};
    for (auto subset = std::size_t{0}; subset != std::size_t{1} << descriptors;
         ++subset) {
      auto columns = all;
      for (auto k = std::size_t{0}; k != descriptors; ++k) {
        if ((subset >> k & 1) == 0) {
          std::ranges::fill(columns[kept + k], 0.0);
        }
      }
      const auto _fit = complexity::least_squares(columns, values);
      if (std::ranges::all_of(std::span{_fit.coefficients}.subspan(1),
                              [](double c) { return c >= 0.0; }) and
          (not result or _fit.squares < result->squares)) {
        result = _fit;
      }
    }
    return result;
  };
  // The squares of levels with position j at candidate, or none where
  // the candidate is not trimmed among the others or a cost negative.
  const auto squares_at = [&](std::vector<level> levels, std::size_t j,
                              const level& candidate) -> std::optional<double> {
    auto others = levels;
    others.erase(others.begin() + static_cast<std::ptrdiff_t>(j));
    if (not trimmed(candidate, others)) {
      return std::nullopt;
    }
    levels[j] = candidate;
    const auto _fit = fit_of(levels);
    return _fit ? std::optional<double>{_fit->squares} : std::nullopt;
  };
  // The capacities searched for a level of a kind.
  const auto capacities_of =
      [&](level_kind kind) -> const std::vector<double>& {
    return kind == level_kind::tlb ? tlb_capacities : cache_capacities;
  };
  // A capacity is a parameter of the fit, so the squares are minimized
  // over it, by golden section search on its logarithm, between the
  // capacities searched beside the best of them, to a relative
  // precision of 10^-6.
  constexpr auto precision = 1e-6;
  const auto minimized = [&](const std::vector<level>& levels, std::size_t j,
                             level best) {
    const auto& capacities = capacities_of(best.kind);
    const auto at = static_cast<std::size_t>(
        std::ranges::find(capacities, best.capacity) - capacities.begin());
    auto low = std::log(at == 0 ? best.capacity : capacities[at - 1]);
    auto high = std::log(at + 1 == capacities.size() ? best.capacity
                                                     : capacities[at + 1]);
    const auto squares = [&](double logarithm) {
      auto candidate = best;
      candidate.capacity = std::exp(logarithm);
      return squares_at(levels, j, candidate)
          .value_or(std::numeric_limits<double>::infinity());
    };
    const auto ratio = (std::sqrt(5.0) - 1.0) / 2.0;
    auto left = high - ratio * (high - low);
    auto right = low + ratio * (high - low);
    auto left_squares = squares(left);
    auto right_squares = squares(right);
    while (high - low > precision) {
      if (left_squares <= right_squares) {
        high = right;
        right = left;
        right_squares = left_squares;
        left = high - ratio * (high - low);
        left_squares = squares(left);
      } else {
        low = left;
        left = right;
        left_squares = right_squares;
        right = low + ratio * (high - low);
        right_squares = squares(right);
      }
    }
    auto candidate = best;
    candidate.capacity = std::exp((low + high) / 2.0);
    const auto at_candidate = squares_at(levels, j, candidate);
    const auto at_best = squares_at(levels, j, best);
    return at_candidate and (not at_best or *at_candidate <= *at_best)
               ? candidate
               : best;
  };
  // The best candidate for position j of levels, the others at theirs,
  // and the number of candidates searched.  The kind and K are discrete
  // and the capacity continuous, so the best capacity searched of each
  // kind and K is minimized, and the least of those is the best.
  struct search {
    std::optional<level> best{};
    std::optional<complexity::fit> best_fit{};
    std::size_t searched{};
  };
  const auto search_at = [&](std::vector<level> levels, std::size_t j,
                             const std::vector<level>& candidates) {
    auto others = levels;
    others.erase(others.begin() + static_cast<std::ptrdiff_t>(j));
    auto result = search{};
    // The best capacity searched of each kind and K, with its squares.
    auto families = std::map<std::pair<level_kind, std::size_t>,
                             std::pair<level, double>>{};
    for (const auto& candidate : candidates) {
      if (not trimmed(candidate, others)) {
        continue;
      }
      ++result.searched;
      levels[j] = candidate;
      if (const auto _fit = fit_of(levels)) {
        const auto key = std::pair{candidate.kind, candidate.colors};
        if (const auto family = families.find(key);
            family == families.end() or _fit->squares < family->second.second) {
          families.insert_or_assign(key, std::pair{candidate, _fit->squares});
        }
      }
    }
    for (const auto& [key, family] : families) {
      levels[j] = minimized(levels, j, family.first);
      if (const auto _fit = fit_of(levels);
          _fit and
          (not result.best_fit or _fit->squares < result.best_fit->squares)) {
        result.best = levels[j];
        result.best_fit = _fit;
      }
    }
    return result;
  };
  auto uncolored = std::vector<level>{};
  for (const auto capacity : tlb_capacities) {
    uncolored.push_back({.kind = level_kind::tlb, .capacity = capacity});
  }
  for (const auto capacity : cache_capacities) {
    uncolored.push_back({.kind = level_kind::cache, .capacity = capacity});
  }
  // The caches with K > 1, a power of 2, and at least one way.
  auto colored = std::vector<level>{};
  for (const auto capacity : cache_capacities) {
    for (auto colors = std::size_t{2};
         capacity / (positions * static_cast<double>(colors)) >= 1.0;
         colors *= 2) {
      colored.push_back(
          {.kind = level_kind::cache, .capacity = capacity, .colors = colors});
    }
  }

  // One more level at a time, of either kind with K = 1, while it is
  // significant.  A cache's K > 1 is then a nested addition to it, and
  // every level is searched again with the others at theirs, among the
  // levels of K = 1 or of K > 1 as it has.
  auto found = std::vector<level>{};
  auto current = fit_of(found);
  while (found.size() < most) {
    auto levels = found;
    levels.push_back({});
    const auto next = search_at(levels, levels.size() - 1, uncolored);
    if (not next.best or
        complexity::reduction_probability(
            current->squares - next.best_fit->squares,
            std::max(std::size_t{1},
                     next.best_fit->parameters - current->parameters),
            noise) >= complexity::level_of(next.searched)) {
      break;
    }
    found.push_back(*next.best);
    current = next.best_fit;
    if (found.back().kind == level_kind::cache) {
      const auto with_colors = search_at(found, found.size() - 1, colored);
      if (with_colors.best and
          complexity::reduction_probability(
              current->squares - with_colors.best_fit->squares, 1, noise) <
              complexity::level_of(with_colors.searched)) {
        found.back() = *with_colors.best;
      }
    }
    for (auto pass = 0; pass != 2; ++pass) {
      for (auto j = std::size_t{0}; j != found.size(); ++j) {
        if (const auto again =
                search_at(found, j, found[j].colors == 1 ? uncolored : colored);
            again.best) {
          found[j] = *again.best;
        }
      }
    }
    current = fit_of(found);
  }

  auto result = levels_fit{};
  if (not current) {
    return result;
  }
  result.linear = *current;
  const auto freedom = static_cast<double>(observations.size()) -
                       static_cast<double>(current->parameters) -
                       static_cast<double>(found.size());
  const auto allowed =
      freedom < 1.0
          ? current->squares
          : current->squares *
                (1.0 + complexity::f_quantile(complexity::significance_level,
                                              1.0, freedom) /
                           freedom);
  for (auto j = std::size_t{0}; j != found.size(); ++j) {
    // The bound on one side: the capacities searched outward from the
    // best until the squares exceed those allowed, and then the
    // capacity where they do, by bisection on its logarithm.
    const auto inside = [&](double capacity) {
      auto candidate = found[j];
      candidate.capacity = capacity;
      const auto squares = squares_at(found, j, candidate);
      return squares and *squares <= allowed;
    };
    const auto bound = [&](bool upward) {
      const auto& capacities = capacities_of(found[j].kind);
      auto last = found[j].capacity;
      auto outside = std::optional<double>{};
      for (auto k = std::size_t{0}; k != capacities.size(); ++k) {
        const auto capacity =
            capacities[upward ? k : capacities.size() - 1 - k];
        if (upward ? capacity <= last : capacity >= last) {
          continue;
        }
        if (not inside(capacity)) {
          outside = capacity;
          break;
        }
        last = capacity;
      }
      if (not outside) {
        return last;
      }
      auto in = std::log(last);
      auto out = std::log(*outside);
      while (std::abs(out - in) > precision) {
        const auto middle = (in + out) / 2.0;
        (inside(std::exp(middle)) ? in : out) = middle;
      }
      return std::exp(in);
    };
    result.levels.push_back(
        {.value = found[j], .lower = bound(false), .upper = bound(true)});
  }
  std::ranges::sort(result.levels, {}, [&](const level_estimate& estimate) {
    return bytes_of(estimate.value, _geometry);
  });
  return result;
}

/// The estimator of the time of a repeat from the times of its chunks:
/// the least, as Chen and Revels take it, or the median.
enum class estimator { least, median };

/// The time of a repeat from the times of its chunks by an estimator,
/// the median of an even count the mean of the two middle times.
[[nodiscard]] inline auto repeat_time(std::vector<double> chunk_times,
                                      estimator _estimator) -> double {
  assert(not std::empty(chunk_times));
  if (_estimator == estimator::least) {
    return std::ranges::min(chunk_times);
  }
  std::ranges::sort(chunk_times);
  const auto middle = chunk_times.size() / 2;
  return chunk_times.size() % 2 != 0
             ? chunk_times[middle]
             : (chunk_times[middle - 1] + chunk_times[middle]) / 2.0;
}

/// A level the computer documents: of a kind of core, a cache of bytes
/// or a TLB of entries, private to a core or shared.
struct documented_level {
  std::string core{};
  level_kind kind{};
  std::size_t size{};
  bool shared{};
};

/// A documented level from text, KIND:cache:BYTES or KIND:tlb:ENTRIES
/// with :shared after a shared one, or nothing if the text is not one.
[[nodiscard]] inline auto documented_of(std::string_view text)
    -> std::optional<documented_level> {
  auto fields = std::vector<std::string_view>{};
  for (auto rest = text;;) {
    const auto colon = rest.find(':');
    fields.push_back(rest.substr(0, colon));
    if (colon == std::string_view::npos) {
      break;
    }
    rest.remove_prefix(colon + 1);
  }
  if (fields.size() < 3 or fields.size() > 4 or std::empty(fields[0]) or
      (fields[1] != "cache" and fields[1] != "tlb") or
      (fields.size() == 4 and fields[3] != "shared")) {
    return {};
  }
  auto size = std::size_t{0};
  const auto [end, error] = std::from_chars(
      fields[2].data(), fields[2].data() + fields[2].size(), size);
  if (error != std::errc{} or end != fields[2].data() + fields[2].size() or
      size == 0) {
    return {};
  }
  return documented_level{
      .core = std::string{fields[0]},
      .kind = fields[1] == "cache" ? level_kind::cache : level_kind::tlb,
      .size = size,
      .shared = fields.size() == 4};
}

/// A documented level with the level found that pairs with it, if any,
/// and whether the comparison passed.
struct comparison {
  documented_level documented{};
  std::optional<level_estimate> found{};
  bool passed{};
};

/// The comparison of the levels found with the documented levels of a
/// kind of core, the levels found beyond the documented ones, and
/// whether every comparison passed.  Without a kind of core identified
/// the comparison fails.
struct comparisons {
  std::optional<std::string> core{};
  std::vector<comparison> levels{};
  std::vector<level_estimate> beyond{};
  bool passed{};
};

/// The documented size of a level in the units of its capacity, lines
/// for a cache and entries for a TLB.
[[nodiscard]] inline auto capacity_of(const documented_level& documented,
                                      const geometry& _geometry) -> double {
  return documented.kind == level_kind::cache
             ? static_cast<double>(documented.size) /
                   static_cast<double>(_geometry.line_bytes)
             : static_cast<double>(documented.size);
}

/// The levels found compared with the documented levels.  The kind of
/// core is the one given, or else the one whose smallest documented
/// cache lies in the interval of the smallest cache found.  The levels
/// of each kind, caches and TLBs, pair in order of their sizes with the
/// documented ones of the kind of core.  A private level passes when
/// its documented size lies in the interval found, and a shared one
/// when the interval does not lie wholly above it, unless no other
/// program runs.
[[nodiscard]] inline auto compare(std::span<const level_estimate> found,
                                  std::span<const documented_level> documented,
                                  const geometry& _geometry,
                                  const std::optional<std::string>& given_core,
                                  bool exclusive) -> comparisons {
  auto result = comparisons{};
  const auto of_kind = [](auto levels, level_kind kind) {
    auto chosen = std::vector<std::ranges::range_value_t<decltype(levels)>>{};
    for (const auto& item : levels) {
      if (item.kind == kind) {
        chosen.push_back(item);
      }
    }
    return chosen;
  };
  auto found_caches = std::vector<level_estimate>{};
  auto found_tlbs = std::vector<level_estimate>{};
  for (const auto& estimate : found) {
    (estimate.value.kind == level_kind::cache ? found_caches : found_tlbs)
        .push_back(estimate);
  }
  const auto by_capacity = [](const level_estimate& a,
                              const level_estimate& b) {
    return a.value.capacity < b.value.capacity;
  };
  std::ranges::sort(found_caches, by_capacity);
  std::ranges::sort(found_tlbs, by_capacity);
  if (given_core) {
    result.core = given_core;
  } else {
    auto cores = std::vector<std::string>{};
    for (const auto& level : documented) {
      if (std::ranges::find(cores, level.core) == cores.end()) {
        cores.push_back(level.core);
      }
    }
    auto matching = std::vector<std::string>{};
    for (const auto& core : cores) {
      auto smallest = std::optional<double>{};
      for (const auto& level : documented) {
        if (level.core == core and level.kind == level_kind::cache) {
          const auto size = capacity_of(level, _geometry);
          smallest = smallest ? std::min(*smallest, size) : size;
        }
      }
      if (smallest and not std::empty(found_caches) and
          found_caches.front().lower <= *smallest and
          *smallest <= found_caches.front().upper) {
        matching.push_back(core);
      }
    }
    if (matching.size() == 1) {
      result.core = matching.front();
    }
  }
  if (not result.core) {
    return result;
  }
  result.passed = true;
  for (const auto kind : {level_kind::cache, level_kind::tlb}) {
    auto ours = std::vector<documented_level>{};
    for (const auto& level : of_kind(documented, kind)) {
      if (level.core == *result.core) {
        ours.push_back(level);
      }
    }
    std::ranges::sort(ours, {}, &documented_level::size);
    const auto& found_of_kind =
        kind == level_kind::cache ? found_caches : found_tlbs;
    for (auto i = std::size_t{0}; i != ours.size(); ++i) {
      auto item = comparison{.documented = ours[i]};
      if (i < found_of_kind.size()) {
        const auto& estimate = found_of_kind[i];
        const auto size = capacity_of(ours[i], _geometry);
        item.found = estimate;
        item.passed =
            estimate.lower <= size and
            (size <= estimate.upper or (ours[i].shared and not exclusive));
      }
      result.passed = result.passed and item.passed;
      result.levels.push_back(item);
    }
    for (auto i = ours.size(); i < found_of_kind.size(); ++i) {
      result.beyond.push_back(found_of_kind[i]);
    }
  }
  return result;
}

}  // namespace ub_memory_levels
