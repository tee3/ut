//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// The memory levels of a computer, for --benchmark-cache-size-bytes and
// --benchmark-cache-line-bytes: the time of a dependent load over a
// working set, chased in a random cycle, as Saavedra and Smith measured
// caches and TLBs.  The line chase touches every line of the set, so
// its steps are the levels whose blocks are lines.  The page chase
// touches one line of each page, a different line of each page so that
// the lines spread over the sets of a cache, so its steps past the
// first step of the line chase are the levels whose blocks are pages.
//
// ub_memory_levels <line bytes> <page bytes> [<largest bytes>]
//
// writes to the standard error a row for each working set from 4096
// bytes to the largest, 2^30 by default, 4 for each factor of 2: the
// bytes, the time of a load of the line chase, the pages and the time
// of a load of the page chase.  A level ends where the time steps up,
// and the standard output gets the levels as the options of the
// scaling tests, --benchmark-cache-size-bytes and
// --benchmark-cache-line-bytes.
//
#include <algorithm>
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <limits>
#include <numeric>
#include <random>
#include <string_view>
#include <system_error>
#include <vector>

namespace {
/// A number of bytes from text, or 0 if the text is not a positive
/// number.
auto bytes_of(std::string_view text) -> std::size_t {
  auto result = std::size_t{0};
  const auto [end, error] =
      std::from_chars(text.data(), text.data() + text.size(), result);
  return error == std::errc{} and end == text.data() + text.size() ? result : 0;
}

/// The least time of a load of a chase through nodes, one in each block
/// of block_bytes at the line line_step lines into it, the line step
/// times the node's index modulo the lines of a block.
auto chase(std::vector<std::size_t>& memory, std::size_t nodes,
           std::size_t block_bytes, std::size_t line_bytes,
           std::size_t line_step, std::mt19937_64& engine) -> double {
  const auto lines = block_bytes / line_bytes;
  const auto position = [&](std::size_t node) {
    return (node * block_bytes + (node * line_step % lines) * line_bytes) /
           sizeof(std::size_t);
  };
  // A random cycle through every node (Sattolo).
  auto order = std::vector<std::size_t>(nodes);
  std::iota(order.begin(), order.end(), std::size_t{0});
  for (auto i = nodes - 1; i != 0; --i) {
    std::swap(
        order[i],
        order[std::uniform_int_distribution<std::size_t>{0, i - 1}(engine)]);
  }
  for (auto k = std::size_t{0}; k != nodes; ++k) {
    memory[position(order[k])] = position(order[(k + 1) % nodes]);
  }
  const auto loads = std::max(std::size_t{1} << 22, 4 * nodes);
  auto at = position(order.front());
  for (auto i = std::size_t{0}; i != nodes; ++i) {
    at = memory[at];
  }
  auto least = std::numeric_limits<double>::infinity();
  for (auto repeat = 0; repeat != 5; ++repeat) {
    const auto start = std::chrono::steady_clock::now();
    for (auto i = std::size_t{0}; i != loads; ++i) {
      at = memory[at];
    }
    const auto elapsed = std::chrono::duration<double, std::nano>{
        std::chrono::steady_clock::now() - start};
    least = std::min(least, elapsed.count() / static_cast<double>(loads));
  }
  // The last node reached keeps the loads from being left out.
  if (at == memory.size()) {
    std::cout << '\n';
  }
  return least;
}

/// The capacities, in nodes, of the levels of a chase: where the time of
/// a load steps up, the largest number of nodes measured below the step.
/// A chase that repeats one cycle misses every load past a level, so
/// each level is a cyclic memory term of a constant cost.  Of nodes
/// measured more than once, the first measurement counts.
auto levels_of(const std::vector<double>& nodes,
               const std::vector<double>& times) -> std::vector<double> {
  auto sizes = std::vector<double>{};
  auto values = std::vector<double>{};
  for (auto i = std::size_t{0}; i != nodes.size(); ++i) {
    if (sizes.empty() or nodes[i] > sizes.back()) {
      sizes.push_back(nodes[i]);
      values.push_back(times[i]);
    }
  }
  const auto found = boost::ut::complexity::fit_cost(
      {.expected = {boost::ut::complexity::constant},
       .access = boost::ut::complexity::access_pattern::cyclic},
      sizes, values, {});
  auto result = std::vector<double>{};
  for (const auto& point : found.breakpoints) {
    if (point.psi) {
      result.push_back(
          *std::ranges::prev(std::ranges::lower_bound(sizes, *point.psi)));
    }
  }
  return result;
}
}  // namespace

int main(int argc, const char** argv) {
  const auto arguments = std::vector<std::string_view>(argv + 1, argv + argc);
  if (arguments.size() < 2 or arguments.size() > 3) {
    std::cerr << "usage: ub_memory_levels <line bytes> <page bytes> "
                 "[<largest bytes>]\n";
    return 2;
  }
  const auto line_bytes = bytes_of(arguments[0]);
  const auto page_bytes = bytes_of(arguments[1]);
  const auto largest =
      arguments.size() == 3 ? bytes_of(arguments[2]) : std::size_t{1} << 30;
  if (line_bytes < sizeof(std::size_t) or page_bytes % line_bytes != 0 or
      page_bytes == 0 or largest < page_bytes) {
    std::cerr << "ub_memory_levels: the line bytes must be at least "
              << sizeof(std::size_t)
              << ", the page bytes a multiple of them, and the largest bytes "
                 "at least a page\n";
    return 2;
  }

  auto engine = std::mt19937_64{20261225};
  auto memory = std::vector<std::size_t>(largest / sizeof(std::size_t));
  auto lines = std::vector<double>{};
  auto line_times = std::vector<double>{};
  auto pages = std::vector<double>{};
  auto page_times = std::vector<double>{};
  std::cerr << "bytes\tline ns\tpages\tpage ns\n";
  std::cerr.setf(std::ios::fixed);
  std::cerr.precision(2);
  for (auto k = 12 * 4;; ++k) {
    const auto bytes = static_cast<std::size_t>(std::round(std::exp2(k / 4.0)));
    if (bytes > largest) {
      break;
    }
    const auto line_nodes = std::max(bytes / line_bytes, std::size_t{2});
    const auto page_nodes = std::max(bytes / page_bytes, std::size_t{2});
    lines.push_back(static_cast<double>(line_nodes));
    line_times.push_back(
        chase(memory, line_nodes, line_bytes, line_bytes, 0, engine));
    pages.push_back(static_cast<double>(page_nodes));
    page_times.push_back(
        chase(memory, page_nodes, page_bytes, line_bytes, 1, engine));
    std::cerr << bytes << '\t' << line_times.back() << '\t' << page_nodes
              << '\t' << page_times.back() << std::endl;
  }

  // Each level's bytes and the bytes of its blocks.  A step of the page
  // chase at the lines of a level of the line chase is that level, and
  // every other is a level of pages.
  struct level {
    double memory_bytes{};
    std::size_t block_bytes{};
  };
  auto levels = std::vector<level>{};
  const auto cache_levels = levels_of(lines, line_times);
  for (const auto capacity : cache_levels) {
    levels.push_back(
        {.memory_bytes = capacity * static_cast<double>(line_bytes),
         .block_bytes = line_bytes});
  }
  constexpr auto step = 1.189207115002721;  // 2^(1/4), the ratio of sizes
  for (const auto capacity : levels_of(pages, page_times)) {
    const auto as_lines = capacity * static_cast<double>(line_bytes);
    if (std::ranges::none_of(cache_levels, [&](double cache) {
          const auto bytes = cache * static_cast<double>(line_bytes);
          return as_lines <= bytes * step * step and
                 as_lines >= bytes / (step * step);
        })) {
      levels.push_back(
          {.memory_bytes = capacity * static_cast<double>(page_bytes),
           .block_bytes = page_bytes});
    }
  }
  std::ranges::sort(levels, {}, &level::memory_bytes);

  // The options of the scaling tests, the levels from the fastest.
  std::cout << "--benchmark-cache-size-bytes ";
  for (auto k = std::size_t{0}; k != levels.size(); ++k) {
    std::cout << (k == 0 ? "" : ",")
              << static_cast<std::uint64_t>(levels[k].memory_bytes);
  }
  std::cout << " --benchmark-cache-line-bytes ";
  for (auto k = std::size_t{0}; k != levels.size(); ++k) {
    std::cout << (k == 0 ? "" : ",") << levels[k].block_bytes;
  }
  std::cout << '\n';
}
