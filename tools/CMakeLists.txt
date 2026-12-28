#
# Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
#
# Distributed under the Boost Software License, Version 1.0.
# (See accompanying file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
#
# Utilities that measure the computer for the scaling tests of
# boost/ut/ub.hpp: its memory levels, as their options, and the bytes
# the containers keep for each record, and the tests of the theory of
# the memory levels.
foreach(program ub_memory_levels ub_record_bytes)
  add_executable(${program} ${program}.cpp)
  target_link_libraries(${program} PRIVATE Boost::ut)
endforeach()
if(BOOST_UT_BUILD_TESTS)
  add_executable(ub_memory_levels_test ub_memory_levels_test.cpp)
  target_link_libraries(ub_memory_levels_test PRIVATE Boost::ut)
  ut_add_custom_command_or_test(TARGET ub_memory_levels_test COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ub_memory_levels_test)
endif()
