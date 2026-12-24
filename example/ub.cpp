//
// Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
//
// Distributed under the Boost Software License, Version 1.0.
// (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)
//
#include <boost/ut.hpp>
#include <boost/ut/ub.hpp>
#include <string>

namespace ut = boost::ut;

namespace {
ut::suite<"ub"> ub = [] {
  using namespace ut;

  "string creation"_benchmark = [] { return std::string{"hello"}; };
};
}  // namespace

int main(int argc, const char** argv) {
  // the command line is parsed when the test suites are run
  return ut::cfg<>.run({.argc = argc, .argv = argv});
}
