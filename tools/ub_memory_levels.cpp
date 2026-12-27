//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// The memory levels of a computer, for --benchmark-cache-size-bytes and
// --benchmark-cache-line-bytes, measured by dependent loads, as Saavedra
// and Smith measured caches and TLBs.
//
// The line and the page are measured with pairs of loads, x then x plus
// a stride, at random pairs over a buffer.  Spread over more memory than
// the caches hold, the second load of a pair hits its line while the
// stride stays within it, so the line is the stride at which the time
// of a pair steps up most.  With few enough pairs that their lines stay
// in a cache but their pages are more than a TLB holds, the second load
// finds its page while the stride stays within it, so the page is the
// stride at which the time steps up most past the line.  The line must
// lie within the bounds the standard library gives, at least
// std::hardware_constructive_interference_size and at most
// std::hardware_destructive_interference_size, and the page must be a
// multiple of it.
//
// The levels are measured by chasing a random cycle over a working set.
// The line chase touches every line of the set, so its steps are the
// levels whose blocks are lines.  The page chase touches one line of
// each page, a different line of each page so that the lines spread
// over the sets of a cache, so its steps past the levels of lines are
// the levels whose blocks are pages.
//
// ub_memory_levels [--line-bytes <bytes>] [--page-bytes <bytes>]
//                  [--largest-bytes <bytes>]
//
// measures the line and the page unless given, and the working sets from
// 4096 bytes to the largest, 2^30 by default, 4 for each factor of 2.
// It writes to the standard error the time of a pair at each stride, and
// a row for each working set: its bytes, the time of a load of the line
// chase, its pages and the time of a load of the page chase.  It writes
// to the standard output the levels as the options of the scaling tests.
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
#include <memory>
#include <new>
#include <numeric>
#include <optional>
#include <random>
#include <span>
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

/// The least time of a load of each pass, of 5, over a chain of loads
/// through memory, each load reading the position of the next.
auto time_of_chain(std::span<std::size_t> memory, std::size_t first,
                   std::size_t loads) -> double {
  auto at = first;
  for (auto i = std::size_t{0}; i != loads; ++i) {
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
  // The last position reached keeps the loads from being left out.
  if (at == memory.size()) {
    std::cout << '\n';
  }
  return least;
}

/// Links the positions, in words, in a random cycle (Sattolo) and
/// returns the first.
auto link_in_random_cycle(std::span<std::size_t> memory,
                          std::vector<std::size_t> positions,
                          std::mt19937_64& engine) -> std::size_t {
  for (auto i = positions.size() - 1; i != 0; --i) {
    std::swap(positions[i],
              positions[std::uniform_int_distribution<std::size_t>{
                  0, i - 1}(engine)]);
  }
  for (auto k = std::size_t{0}; k != positions.size(); ++k) {
    memory[positions[k]] = positions[(k + 1) % positions.size()];
  }
  return positions.front();
}

/// The least time of a pair of loads, x then x plus stride, at pairs
/// distinct random x, each a multiple of twice the stride plus a
/// multiple of offset less than the stride, or no more when offset is 0.
/// The pairs are linked in a random cycle.
auto time_of_pair(std::span<std::size_t> memory, std::size_t stride,
                  std::size_t offset, std::size_t pairs,
                  std::mt19937_64& engine) -> double {
  constexpr auto word = sizeof(std::size_t);
  const auto bases = memory.size() * word / (2 * stride);
  const auto offsets = offset == 0 ? std::size_t{1} : stride / offset;
  const auto count = std::min(pairs, bases * offsets);
  auto taken = std::vector<bool>(bases * offsets);
  auto firsts = std::vector<std::size_t>{};
  auto choose = std::uniform_int_distribution<std::size_t>{0, taken.size() - 1};
  while (firsts.size() != count) {
    const auto k = choose(engine);
    if (not taken[k]) {
      taken[k] = true;
      firsts.push_back(k / offsets * 2 * stride + k % offsets * offset);
    }
  }
  // Each pair's first load leads to its second, and its second to the
  // first of the next pair.
  for (auto i = firsts.size() - 1; i != 0; --i) {
    std::swap(
        firsts[i],
        firsts[std::uniform_int_distribution<std::size_t>{0, i - 1}(engine)]);
  }
  for (auto k = std::size_t{0}; k != count; ++k) {
    const auto x = firsts[k] / word;
    memory[x] = (firsts[k] + stride) / word;
    memory[(firsts[k] + stride) / word] = firsts[(k + 1) % count] / word;
  }
  return 2.0 * time_of_chain(memory, firsts.front() / word,
                             std::max(std::size_t{1} << 22, 4 * count));
}

/// The stride, of strides that each double the one before, at which the
/// time of a pair steps up most from the stride before.
auto largest_step(std::span<const std::size_t> strides,
                  std::span<const double> times) -> std::size_t {
  auto best = std::size_t{1};
  for (auto i = std::size_t{1}; i != strides.size(); ++i) {
    if (times[i] / times[i - 1] > times[best] / times[best - 1]) {
      best = i;
    }
  }
  return strides[best];
}

/// The least time of a load of a chase through nodes, one in each block
/// of block_bytes, at the line of the block that is the node's index
/// times line_step modulo the lines of a block.
auto time_of_chase(std::span<std::size_t> memory, std::size_t nodes,
                   std::size_t block_bytes, std::size_t line_bytes,
                   std::size_t line_step, std::mt19937_64& engine) -> double {
  const auto lines = block_bytes / line_bytes;
  auto positions = std::vector<std::size_t>(nodes);
  for (auto node = std::size_t{0}; node != nodes; ++node) {
    positions[node] =
        (node * block_bytes + node * line_step % lines * line_bytes) /
        sizeof(std::size_t);
  }
  const auto first = link_in_random_cycle(memory, std::move(positions), engine);
  return time_of_chain(memory, first,
                       std::max(std::size_t{1} << 22, 4 * nodes));
}

/// The capacities, in nodes, of the levels of a chase: where the time of
/// a load steps up, the largest number of nodes measured below the step.
/// A chase that repeats one cycle misses every load past a level, so
/// each level is a cyclic memory term of a constant cost.  The levels of
/// a computer lie about a factor of 2 apart, so a level keeps only 5 %
/// of the points beside it.  Of nodes measured more than once, the first
/// measurement counts.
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
       .access = boost::ut::complexity::access_pattern::cyclic,
       .trimming = 0.05},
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
  auto line_bytes = std::size_t{0};
  auto page_bytes = std::size_t{0};
  auto largest = std::size_t{1} << 30;
  for (auto i = std::size_t{0}; i != arguments.size(); i += 2) {
    const auto value =
        i + 1 == arguments.size() ? std::size_t{0} : bytes_of(arguments[i + 1]);
    if (value != 0 and arguments[i] == "--line-bytes") {
      line_bytes = value;
    } else if (value != 0 and arguments[i] == "--page-bytes") {
      page_bytes = value;
    } else if (value != 0 and arguments[i] == "--largest-bytes") {
      largest = value;
    } else {
      std::cerr << "usage: ub_memory_levels [--line-bytes <bytes>] "
                   "[--page-bytes <bytes>] [--largest-bytes <bytes>]\n";
      return 2;
    }
  }

  // The memory, aligned to the largest stride measured, twice the
  // largest page that may be found.
  constexpr auto largest_page = std::size_t{1} << 22;
  constexpr auto alignment = 2 * largest_page;
  if (largest < 2 * alignment) {
    std::cerr << "ub_memory_levels: the largest bytes must be at least "
              << 2 * alignment << '\n';
    return 2;
  }
  auto storage =
      std::vector<std::size_t>((largest + alignment) / sizeof(std::size_t));
  auto* start = static_cast<void*>(storage.data());
  auto space = storage.size() * sizeof(std::size_t);
  std::align(alignment, largest, start, space);
  const auto memory = std::span{static_cast<std::size_t*>(start),
                                largest / sizeof(std::size_t)};
  auto engine = std::mt19937_64{20261225};
  std::cerr.setf(std::ios::fixed);
  std::cerr.precision(2);

  const auto measured_line = line_bytes == 0;
  if (measured_line) {
    std::cerr << "stride\tpair ns, over memory\n";
    auto strides = std::vector<std::size_t>{};
    auto times = std::vector<double>{};
    for (auto stride = sizeof(std::size_t); stride <= 2048; stride *= 2) {
      strides.push_back(stride);
      times.push_back(
          time_of_pair(memory, stride, 0, std::size_t{1} << 20, engine));
      std::cerr << stride << '\t' << times.back() << std::endl;
    }
    line_bytes = largest_step(strides, times);
  }
#if defined(__cpp_lib_hardware_interference_size)
  if (line_bytes < std::hardware_constructive_interference_size or
      line_bytes > std::hardware_destructive_interference_size) {
    std::cerr << "ub_memory_levels: the line, " << line_bytes
              << (measured_line ? " bytes measured" : " bytes given")
              << ", lies outside the bounds of the standard library, "
              << std::hardware_constructive_interference_size << " to "
              << std::hardware_destructive_interference_size << " bytes\n";
    return measured_line ? 1 : 2;
  }
#endif
  const auto measured_page = page_bytes == 0;
  if (measured_page) {
    std::cerr << "stride\tpair ns, within a cache\n";
    auto strides = std::vector<std::size_t>{};
    auto times = std::vector<double>{};
    for (auto stride = 2 * line_bytes; stride <= largest_page; stride *= 2) {
      strides.push_back(stride);
      times.push_back(time_of_pair(memory, stride, line_bytes,
                                   std::size_t{1} << 14, engine));
      std::cerr << stride << '\t' << times.back() << std::endl;
    }
    page_bytes = largest_step(strides, times);
  }
  if (page_bytes % line_bytes != 0) {
    std::cerr << "ub_memory_levels: the page, " << page_bytes
              << (measured_page ? " bytes measured" : " bytes given")
              << ", is not a multiple of the line, " << line_bytes
              << " bytes\n";
    return measured_page ? 1 : 2;
  }
  std::cerr << "line " << line_bytes << " bytes, page " << page_bytes
            << " bytes\n";

  auto lines = std::vector<double>{};
  auto line_times = std::vector<double>{};
  auto pages = std::vector<double>{};
  auto page_times = std::vector<double>{};
  std::cerr << "bytes\tline ns\tpages\tpage ns\n";
  for (auto k = 12 * 4;; ++k) {
    const auto bytes = static_cast<std::size_t>(std::round(std::exp2(k / 4.0)));
    if (bytes > largest) {
      break;
    }
    const auto line_nodes = std::max(bytes / line_bytes, std::size_t{2});
    const auto page_nodes = std::max(bytes / page_bytes, std::size_t{2});
    lines.push_back(static_cast<double>(line_nodes));
    line_times.push_back(
        time_of_chase(memory, line_nodes, line_bytes, line_bytes, 0, engine));
    pages.push_back(static_cast<double>(page_nodes));
    page_times.push_back(
        time_of_chase(memory, page_nodes, page_bytes, line_bytes, 1, engine));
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
