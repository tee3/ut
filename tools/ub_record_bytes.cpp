//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
// The bytes the containers of the scaling tests keep for each record,
// built as the tests build them: the bytes they ask operator new for
// and still hold, over the records.  The allocator may give more, and
// that is the computer's, not the container's.  A breakpoint of a
// memory level lies near the level's bytes over these.
//
// ub_record_bytes
//
// writes a row for each container at 1000, 100000 and 10000000 records:
// the container, the records and the bytes for each record.
//
#include <algorithm>
#include <cstddef>
#include <deque>
#include <iostream>
#include <map>
#include <new>
#include <numeric>
#include <random>
#include <unordered_map>
#include <vector>

namespace {
/// The bytes asked for and not yet freed.
auto held = std::size_t{0};

/// Room before each allocation for its size, keeping the allocation at
/// the alignment operator new gives.  The aligned operator new, which
/// this program leaves as it is, provides the block.
constexpr auto header = std::size_t{__STDCPP_DEFAULT_NEW_ALIGNMENT__};
static_assert(header >= sizeof(std::size_t));
}  // namespace

auto operator new(std::size_t size) -> void* {
  auto* block = static_cast<std::byte*>(
      ::operator new(header + size, std::align_val_t{header}));
  ::new (block) std::size_t{size};
  held += size;
  return block + header;
}

void operator delete(void* allocation) noexcept {
  if (allocation == nullptr) {
    return;
  }
  auto* block = static_cast<std::byte*>(allocation) - header;
  held -= *std::launder(reinterpret_cast<std::size_t*>(block));
  ::operator delete(block, std::align_val_t{header});
}

namespace {
/// Writes the bytes that build keeps for each of n records.
template <class F>
void report(const char* name, std::size_t n, F build) {
  const auto before = held;
  const auto kept = build(n);
  std::cout << name << '\t' << n << '\t'
            << static_cast<double>(held - before) / static_cast<double>(n)
            << '\n';
}

/// The keys 0 to n - 1 in random order.
auto shuffled(std::size_t n) -> std::vector<std::size_t> {
  auto engine = std::mt19937_64{20261225};
  auto keys = std::vector<std::size_t>(n);
  std::iota(keys.begin(), keys.end(), std::size_t{0});
  std::ranges::shuffle(keys, engine);
  return keys;
}
}  // namespace

int main() {
  std::cout << "container\trecords\tbytes per record\n";
  std::cout.setf(std::ios::fixed);
  std::cout.precision(2);
  for (const auto n :
       {std::size_t{1000}, std::size_t{100000}, std::size_t{10000000}}) {
    report("vector push_back", n, [](std::size_t records) {
      auto values = std::vector<std::size_t>{};
      for (auto i = std::size_t{0}; i != records; ++i) {
        values.push_back(i);
      }
      return values;
    });
    report("deque push_back", n, [](std::size_t records) {
      auto values = std::deque<std::size_t>{};
      for (auto i = std::size_t{0}; i != records; ++i) {
        values.push_back(i);
      }
      return values;
    });
    const auto keys = shuffled(n);
    report("map", n, [&keys](std::size_t) {
      auto values = std::map<std::size_t, std::size_t>{};
      for (const auto key : keys) {
        values.emplace(key, key);
      }
      return values;
    });
    report("unordered_map", n, [&keys](std::size_t) {
      auto values = std::unordered_map<std::size_t, std::size_t>{};
      for (const auto key : keys) {
        values.emplace(key, key);
      }
      return values;
    });
  }
}
