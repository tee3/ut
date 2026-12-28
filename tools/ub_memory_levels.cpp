//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// The memory levels of a computer, for --benchmark-cache-size-bytes and
// --benchmark-cache-line-bytes, measured as ub-requirements.md states
// under "Measuring the levels", with the theory of ub_memory_levels.hpp.
//
// The line and the page are the blocks of the least squares fit of the
// times of pairs of loads, x then x plus a stride, x uniform over the
// words of the memory, at strides from a word to 4 MiB.  The line must
// lie within std::hardware_constructive_interference_size and
// std::hardware_destructive_interference_size, and the page must be a
// multiple of it, by a power of 2.
//
// The levels are the least squares fit of the times of uniform loads,
// each waiting for the one before, over every line of the sizes, the
// line series, and over one line of each page, the page series.  The
// sizes run from 1 page to the largest, a number of them for each
// factor of 2, in random order with repeats, and one pass over the
// blocks of each comes before its timed loads.  Each repeat is timed in
// chunks, and its time is the least or the median of theirs.
//
// ub_memory_levels [--line-bytes <bytes>] [--page-bytes <bytes>]
//                  [--largest-bytes <bytes>] [--sizes-per-octave <n>]
//                  [--trimming <share>] [--repeats <n>] [--loads <n>]
//                  [--estimator least|median] [--chunks <n>]
//                  [--documented <kind>:cache:<bytes>[:shared]
//                  | <kind>:tlb:<entries>[:shared]]...
//                  [--core <kind>] [--exclusive]
//
// The options are parsed by ut's cfg, and ut's options are accepted
// too.  --help lists them.
//
// It writes to the standard error the time of each measurement and the
// levels found, each with its kind, the interval of its capacity and,
// for a cache, its colors, and with documented levels their comparison
// with the levels found.  It writes to the standard output the levels
// as the options of the scaling tests.  It exits with 1 when the line
// or the page is not identified or lies outside its bounds, when the
// series differ at one page, or when a comparison with the documented
// levels fails, and with 2 when the values of the options are wrong.
// An option cfg cannot parse ends the tool as cfg ends it.
//
#include "ub_memory_levels.hpp"

#include <algorithm>
#include <bit>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
namespace levels = ub_memory_levels;

/// The time of a pair of loads, x then x plus stride, over pairs pairs
/// in chunks, x the index_of one of pair_firsts, by the estimator from
/// the times of the chunks.  Each pair's first address adds the value
/// the second load before read, so that every load waits for the one
/// before.
auto time_of_pairs(std::span<const std::size_t> memory, std::size_t stride,
                   std::size_t pairs, std::size_t chunks,
                   levels::estimator _estimator, std::mt19937_64& engine)
    -> double {
  const auto stride_words = stride / sizeof(std::size_t);
  const auto firsts = levels::pair_firsts(memory.size(), stride_words);
  const auto per_chunk = pairs / chunks;
  auto value = std::size_t{0};
  auto chunk_times = std::vector<double>{};
  for (auto chunk = std::size_t{0}; chunk != chunks; ++chunk) {
    const auto start = std::chrono::steady_clock::now();
    for (auto i = std::size_t{0}; i != per_chunk; ++i) {
      const auto x = levels::index_of(engine(), firsts) + value;
      value = memory[x + stride_words + memory[x]];
    }
    const auto elapsed = std::chrono::duration<double, std::nano>{
        std::chrono::steady_clock::now() - start};
    chunk_times.push_back(elapsed.count() / static_cast<double>(per_chunk));
  }
  // The last value read keeps the loads from being left out.
  if (value == memory.size()) {
    std::cout << '\n';
  }
  return levels::repeat_time(chunk_times, _estimator);
}

/// The time of a load of loads uniform over the blocks a series loads
/// over pages, in chunks after one pass over the blocks, by the
/// estimator from the times of the chunks.  Each block adds the value
/// the load before read, so that every load waits for the one before.
auto time_of_uniform_loads(std::span<const std::size_t> memory,
                           levels::series which, std::size_t pages,
                           const levels::geometry& _geometry, std::size_t loads,
                           std::size_t chunks, levels::estimator _estimator,
                           std::mt19937_64& engine) -> double {
  const auto blocks = levels::blocks_loaded(which, pages, _geometry);
  const auto addressing = levels::addressing_of(which, _geometry);
  const auto word_of = [&](std::size_t block) {
    return levels::address_of(addressing, block) / sizeof(std::size_t);
  };
  auto value = std::size_t{0};
  for (auto block = std::size_t{0}; block != blocks; ++block) {
    value += memory[word_of(block)];
  }
  const auto per_chunk = loads / chunks;
  auto chunk_times = std::vector<double>{};
  for (auto chunk = std::size_t{0}; chunk != chunks; ++chunk) {
    const auto start = std::chrono::steady_clock::now();
    for (auto i = std::size_t{0}; i != per_chunk; ++i) {
      value = memory[word_of(levels::index_of(engine(), blocks) + value)];
    }
    const auto elapsed = std::chrono::duration<double, std::nano>{
        std::chrono::steady_clock::now() - start};
    chunk_times.push_back(elapsed.count() / static_cast<double>(per_chunk));
  }
  // The last value read keeps the loads from being left out.
  if (value == memory.size()) {
    std::cout << '\n';
  }
  return levels::repeat_time(chunk_times, _estimator);
}

auto name_of(levels::series which) -> std::string_view {
  return which == levels::series::line ? "line" : "page";
}

auto name_of(levels::level_kind kind) -> std::string_view {
  return kind == levels::level_kind::cache ? "cache" : "TLB";
}
}  // namespace

int main(int argc, const char** argv) {
  using cfg = boost::ut::detail::cfg;
  auto line_bytes = std::size_t{0};
  auto page_bytes = std::size_t{0};
  auto largest = std::size_t{1} << 30;
  auto sizes_per_octave = std::size_t{4};
  auto trimming = 0.05;
  auto repeats = std::size_t{3};
  auto loads = std::size_t{1} << 22;
  auto estimator_name = std::string{"least"};
  auto given_chunk_count = std::size_t{0};
  auto documented_texts = std::vector<std::string>{};
  auto core_name = std::string{};
  auto exclusive = false;
  cfg::program_options = {
      // clang-format off
      {"--line-bytes", "<bytes>", std::ref(line_bytes), "the line, measured if not given"},
      {"--page-bytes", "<bytes>", std::ref(page_bytes), "the page, measured if not given"},
      {"--largest-bytes", "<bytes>", std::ref(largest), "the largest size (defaults to 2^30)"},
      {"--sizes-per-octave", "<n>", std::ref(sizes_per_octave), "the sizes for each factor of 2 (defaults to 4)"},
      {"--trimming", "<share>", std::ref(trimming), "the least share of the sizes beside each level, above 0 and at most 1/2 (defaults to 0.05)"},
      {"--repeats", "<n>", std::ref(repeats), "the measurements of each size, at least 2 (defaults to 3)"},
      {"--loads", "<n>", std::ref(loads), "the timed loads at each size (defaults to 2^22)"},
      {"--estimator", "<least|median>", std::ref(estimator_name), "the time of a repeat from its chunks (defaults to least)"},
      {"--chunks", "<n>", std::ref(given_chunk_count), "the chunks of each repeat (defaults to 4 for least, 16 for median)"},
      {"--documented", "<kind>:cache:<bytes>[:shared]|<kind>:tlb:<entries>[:shared]", std::ref(documented_texts), "a documented level, repeated for each"},
      {"--core", "<kind>", std::ref(core_name), "the kind of core the system guarantees"},
      {"--exclusive", "", std::ref(exclusive), "the system guarantees that no other program runs"}  // clang-format on
  };
  cfg::parse(argc, argv);

  const auto given_line =
      line_bytes != 0 ? std::optional{line_bytes} : std::nullopt;
  const auto given_page =
      page_bytes != 0 ? std::optional{page_bytes} : std::nullopt;
  const auto _estimator = estimator_name == "median" ? levels::estimator::median
                                                     : levels::estimator::least;
  const auto chunks = given_chunk_count != 0
                          ? given_chunk_count
                          : (_estimator == levels::estimator::least ? 4 : 16);
  auto documented = std::vector<levels::documented_level>{};
  auto wrong = std::string{};
  for (const auto& text : documented_texts) {
    if (const auto level = levels::documented_of(text)) {
      documented.push_back(*level);
    } else {
      wrong = "the documented level " + text + " is not one";
    }
  }
  const auto given_core =
      std::empty(core_name) ? std::nullopt : std::optional{core_name};
  if (not std::empty(cfg::query_pattern)) {
    wrong = "the arguments " + cfg::query_pattern + " are not options";
  } else if (largest == 0 or sizes_per_octave == 0 or loads == 0) {
    wrong = "the largest bytes, the sizes per octave and the loads are above 0";
  } else if (not(trimming > 0.0 and trimming <= 0.5)) {
    wrong = "the trimming lies above 0 and at most 1/2";
  } else if (repeats < 2) {
    wrong = "the repeats are at least 2";
  } else if (estimator_name != "least" and estimator_name != "median") {
    wrong = "the estimator is least or median";
  } else if (chunks > loads) {
    wrong = "the chunks are at most the loads";
  } else if (given_core and
             std::ranges::none_of(documented, [&](const auto& level) {
               return level.core == *given_core;
             })) {
    wrong = "no level is documented for the core " + *given_core;
  }
  if (not std::empty(wrong)) {
    std::cerr << "ub_memory_levels: " << wrong << ", see --help\n";
    return 2;
  }

  // The memory, aligned to the largest stride, the largest page the tool
  // allows.
  constexpr auto largest_page = std::size_t{1} << 22;
  if (largest < 4 * largest_page) {
    std::cerr << "ub_memory_levels: the largest bytes must be at least "
              << 4 * largest_page << '\n';
    return 2;
  }
  auto storage =
      std::vector<std::size_t>((largest + largest_page) / sizeof(std::size_t));
  auto* start = static_cast<void*>(storage.data());
  auto space = storage.size() * sizeof(std::size_t);
  std::align(largest_page, largest, start, space);
  const auto memory = std::span<const std::size_t>{
      static_cast<std::size_t*>(start), largest / sizeof(std::size_t)};
  auto engine = std::mt19937_64{20261227};
  std::cerr.setf(std::ios::fixed);
  std::cerr.precision(2);

  // The pairs at strides from a word to the largest page, in random
  // order with repeats.
  auto strides = std::vector<std::size_t>{};
  for (auto stride = sizeof(std::size_t); stride <= largest_page; stride *= 2) {
    for (auto repeat = std::size_t{0}; repeat != repeats; ++repeat) {
      strides.push_back(stride);
    }
  }
  std::ranges::shuffle(strides, engine);
  auto pair_times = std::vector<double>{};
  std::cerr << "stride\tpair ns\n";
  for (const auto stride : strides) {
    pair_times.push_back(
        time_of_pairs(memory, stride, loads, chunks, _estimator, engine));
    std::cerr << stride << '\t' << pair_times.back() << std::endl;
  }
  const auto blocks =
      levels::fit_blocks(strides, pair_times, given_line, given_page);
  std::cerr << "line " << blocks.line.bytes << " (" << blocks.line.lower
            << " to " << blocks.line.upper << ") bytes, page "
            << blocks.page.bytes << " (" << blocks.page.lower << " to "
            << blocks.page.upper << ") bytes\n";
  if (not blocks.line.identified or not blocks.page.identified) {
    std::cerr << "ub_memory_levels: the "
              << (blocks.line.identified ? "page" : "line")
              << " is not identified\n";
    return 1;
  }
  const auto _geometry = levels::geometry{.line_bytes = blocks.line.bytes,
                                          .page_bytes = blocks.page.bytes};
#if defined(__cpp_lib_hardware_interference_size)
  if (_geometry.line_bytes < std::hardware_constructive_interference_size or
      _geometry.line_bytes > std::hardware_destructive_interference_size) {
    std::cerr << "ub_memory_levels: the line, " << _geometry.line_bytes
              << (given_line ? " bytes given" : " bytes measured")
              << ", lies outside the bounds of the standard library, "
              << std::hardware_constructive_interference_size << " to "
              << std::hardware_destructive_interference_size << " bytes\n";
    return given_line ? 2 : 1;
  }
#endif
  if (_geometry.page_bytes % _geometry.line_bytes != 0) {
    std::cerr << "ub_memory_levels: the page, " << _geometry.page_bytes
              << " bytes, is not a multiple of the line, "
              << _geometry.line_bytes << " bytes\n";
    return given_page or given_line ? 2 : 1;
  }
  if (not std::has_single_bit(_geometry.lines_per_page())) {
    std::cerr << "ub_memory_levels: the lines of a page, "
              << _geometry.lines_per_page() << ", are not a power of 2\n";
    return given_page or given_line ? 2 : 1;
  }

  // The sizes, in pages, from 1 page to the largest, sizes_per_octave
  // for each factor of 2, for both series, in random order with repeats.
  const auto ladder =
      levels::ladder_of(largest / _geometry.page_bytes, sizes_per_octave);
  auto plan = std::vector<levels::observation>{};
  for (const auto which : {levels::series::line, levels::series::page}) {
    for (const auto pages : ladder) {
      for (auto repeat = std::size_t{0}; repeat != repeats; ++repeat) {
        plan.push_back({.which = which, .pages = pages});
      }
    }
  }
  std::ranges::shuffle(plan, engine);
  std::cerr << "series\tpages\tload ns\n";
  for (auto& point : plan) {
    point.nanoseconds =
        time_of_uniform_loads(memory, point.which, point.pages, _geometry,
                              loads, chunks, _estimator, engine);
    std::cerr << name_of(point.which) << '\t' << point.pages << '\t'
              << point.nanoseconds << std::endl;
  }

  // At one page both series hit every level, and the sum of costs
  // gives both one t0.
  if (const auto probability = levels::one_page_probability(plan);
      probability < levels::complexity::significance_level) {
    std::cerr << "ub_memory_levels: the series differ at one page, with "
                 "probability "
              << probability << " under one t0\n";
    return 1;
  }
  const auto found = levels::fit_levels(plan, _geometry, trimming);
  std::cerr << "kind\tcapacity\tlower\tupper\tcolors\tbytes\n";
  for (const auto& estimate : found.levels) {
    std::cerr << name_of(estimate.value.kind) << '\t' << estimate.value.capacity
              << '\t' << estimate.lower << '\t' << estimate.upper << '\t'
              << estimate.value.colors << '\t'
              << levels::bytes_of(estimate.value, _geometry) << '\n';
  }

  // The options of the scaling tests, the levels in order of their
  // bytes.
  std::cout << "--benchmark-cache-size-bytes ";
  for (auto k = std::size_t{0}; k != found.levels.size(); ++k) {
    std::cout << (k == 0 ? "" : ",")
              << std::llround(
                     levels::bytes_of(found.levels[k].value, _geometry));
  }
  std::cout << " --benchmark-cache-line-bytes ";
  for (auto k = std::size_t{0}; k != found.levels.size(); ++k) {
    std::cout << (k == 0 ? "" : ",")
              << (found.levels[k].value.kind == levels::level_kind::cache
                      ? _geometry.line_bytes
                      : _geometry.page_bytes);
  }
  std::cout << '\n';

  // The comparison with the documented levels.
  if (std::empty(documented)) {
    return 0;
  }
  const auto compared = levels::compare(found.levels, documented, _geometry,
                                        given_core, exclusive);
  if (not compared.core) {
    std::cerr << "ub_memory_levels: no single kind of core has its smallest "
                 "documented cache in the interval of the smallest cache "
                 "found\n";
    return 1;
  }
  std::cerr << "core " << *compared.core << (given_core ? ", given" : "")
            << (exclusive ? ", exclusive" : "") << '\n'
            << "documented\tsize\tshared\tfound\tlower\tupper\tresult\n";
  for (const auto& item : compared.levels) {
    std::cerr << name_of(item.documented.kind) << '\t'
              << levels::capacity_of(item.documented, _geometry) << '\t'
              << (item.documented.shared ? "shared" : "private") << '\t';
    if (item.found) {
      std::cerr << item.found->value.capacity << '\t' << item.found->lower
                << '\t' << item.found->upper;
    } else {
      std::cerr << "none\t\t";
    }
    std::cerr << '\t' << (item.passed ? "pass" : "fail") << '\n';
  }
  for (const auto& estimate : compared.beyond) {
    std::cerr << name_of(estimate.value.kind) << '\t' << "not documented\t\t"
              << estimate.value.capacity << '\t' << estimate.lower << '\t'
              << estimate.upper << "\tnot checked\n";
  }
  return compared.passed ? 0 : 1;
}
