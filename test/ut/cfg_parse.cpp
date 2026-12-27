//
// Copyright (c) 2019-2020 Kris Jusiak (kris at jusiak dot net)
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
#include <iostream>

#include "boost/ut.hpp"

// Parses the command line and prints the count of --abortx and the seed
// of --rng-seed, so a test can check what cfg accepts and what it
// rejects.
int main(int argc, const char* argv[]) {
  boost::ut::detail::cfg::parse(argc, argv);
  std::cout << "abort after " << boost::ut::detail::cfg::abort_after_n_failures
            << " failures" << std::endl;
  std::cout << "random number seed " << boost::ut::detail::cfg::rnd_seed
            << std::endl;
}
