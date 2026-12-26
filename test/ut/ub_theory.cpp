//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
//
// Scaling tests of loops whose complexity theory gives: if the
// measurements identify these classes, ub.hpp works, and a test fails
// if they do not.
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
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <cmath>
#include <cstddef>

namespace ut = boost::ut;
namespace complexity = boost::ut::complexity;
namespace inputs = boost::ut::ub::inputs;

namespace {
/// 16 dependent multiply-adds, a constant block of work that no compiler
/// can replace by a formula and whose cost does not depend on memory.
auto step(std::size_t hash, std::size_t value) -> std::size_t {
  for (auto i = std::size_t{0}; i != 16; ++i) {
    hash = hash * 31 + (value ^ i);
  }
  return hash;
}

ut::suite<"theory"> theory = [] {
  using namespace ut;

  "loop 1 deep"_theta(limits{.max_input_size = {std::size_t{1} << 40}},
                      complexity::linear) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            hash = step(hash, i);
          }
          return hash;
        },
        0);
  };

  "loop 2 deep"_theta(limits{.max_input_size = {std::size_t{1} << 20}},
                      complexity::quadratic) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            for (auto j = std::size_t{0}; j != n; ++j) {
              hash = step(hash, j);
            }
          }
          return hash;
        },
        0);
  };

  "loop 3 deep"_theta(limits{.min_input_size = {4}, .max_input_size = {4096}},
                      complexity::power{3}) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            for (auto j = std::size_t{0}; j != n; ++j) {
              for (auto k = std::size_t{0}; k != n; ++k) {
                hash = step(hash, k);
              }
            }
          }
          return hash;
        },
        0);
  };

  "loop 4 deep"_theta(limits{.min_input_size = {3}, .max_input_size = {1024}},
                      complexity::power{4}) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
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
        },
        0);
  };

  "loop 5 deep"_theta(limits{.min_input_size = {2}, .max_input_size = {512}},
                      complexity::power{5}) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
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
        },
        0);
  };

  "halving loop"_theta(limits{.max_input_size = {std::size_t{1} << 62}},
                       complexity::logarithmic) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = n; i > 1; i /= 2) {
            hash = step(hash, i);
          }
          return hash;
        },
        0);
  };

  "square root loop"_theta(limits{.max_input_size = {std::size_t{1} << 62}},
                           complexity::power{0.5}) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto j = std::size_t{0}; j * j < n; ++j) {
            hash = step(hash, j);
          }
          return hash;
        },
        0);
  };

  "triangular loop"_theta(limits{.max_input_size = {std::size_t{1} << 20}},
                          complexity::quadratic) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            for (auto j = std::size_t{0}; j != i; ++j) {
              hash = step(hash, j);
            }
          }
          return hash;
        },
        0);
  };

  "halving loop in a loop"_theta(
      limits{.max_input_size = {std::size_t{1} << 40}},
      complexity::linearithmic) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            for (auto j = n; j > 1; j /= 2) {
              hash = step(hash, j);
            }
          }
          return hash;
        },
        0);
  };

  // n/1 + n/2 + ... + n/n steps, n times the harmonic number, about
  // n ln n.
  "harmonic loop"_theta(limits{.max_input_size = {std::size_t{1} << 40}},
                        complexity::linearithmic) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{1}; i <= n; ++i) {
            for (auto j = std::size_t{0}; j < n; j += i) {
              hash = step(hash, j);
            }
          }
          return hash;
        },
        0);
  };

  "square root loop in a loop"_theta(
      limits{.max_input_size = {std::size_t{1} << 40}},
      complexity::power{1.5}) = [](std::size_t n) {
    return inputs::steady_state(
        [n] {
          auto hash = std::size_t{0};
          for (auto i = std::size_t{0}; i != n; ++i) {
            for (auto j = std::size_t{0}; j * j < n; ++j) {
              hash = step(hash, j);
            }
          }
          return hash;
        },
        0);
  };

  "loops over 4 sizes"_theta(
      limits{.min_input_size = {2, 2, 2, 2},
             .max_input_size = {1024, 1024, 1024, 1024}},
      complexity::term{complexity::linear, complexity::linear,
                       complexity::linear, complexity::linear}) =
      [](std::size_t n0, std::size_t n1, std::size_t n2, std::size_t n3) {
        return inputs::steady_state(
            [n0, n1, n2, n3] {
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
            },
            0);
      };

  "loops over 2 sizes, halving a third"_theta(
      limits{.min_input_size = {4, 4, 16},
             .max_input_size = {4096, 4096, 1 << 26}},
      complexity::term{complexity::linear, complexity::linear,
                       complexity::logarithmic}) =
      [](std::size_t n0, std::size_t n1, std::size_t n2) {
        return inputs::steady_state(
            [n0, n1, n2] {
              auto hash = std::size_t{0};
              for (auto i = std::size_t{0}; i != n0; ++i) {
                for (auto j = std::size_t{0}; j != n1; ++j) {
                  for (auto k = n2; k > 1; k /= 2) {
                    hash = step(hash, k);
                  }
                }
              }
              return hash;
            },
            0);
      };
};
}  // namespace

int main(int argc, const char** argv) {
  return boost::ut::cfg<boost::ut::override>.run({.argc = argc, .argv = argv});
}
