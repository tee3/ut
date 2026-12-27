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
// writes a row for each working set from 4096 bytes to the largest,
// 2^30 by default, 4 for each factor of 2: the bytes, the time of a load
// of the line chase, the pages and the time of a load of the page
// chase.  A level ends where the time steps up.
//
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iostream>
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
  std::cout << "bytes\tline ns\tpages\tpage ns\n";
  std::cout.setf(std::ios::fixed);
  std::cout.precision(2);
  for (auto k = 12 * 4;; ++k) {
    const auto bytes = static_cast<std::size_t>(std::round(std::exp2(k / 4.0)));
    if (bytes > largest) {
      break;
    }
    const auto lines = std::max(bytes / line_bytes, std::size_t{2});
    const auto pages = std::max(bytes / page_bytes, std::size_t{2});
    const auto line_time =
        chase(memory, lines, line_bytes, line_bytes, 0, engine);
    const auto page_time =
        chase(memory, pages, page_bytes, line_bytes, 1, engine);
    std::cout << bytes << '\t' << line_time << '\t' << pages << '\t'
              << page_time << std::endl;
  }
}
