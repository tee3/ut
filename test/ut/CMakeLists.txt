#
# Copyright (c) 2019-2020 Kris Jusiak (kris at jusiak dot net)
#
# Distributed under the Boost Software License, Version 1.0.
# (See accompanying file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
#
find_program(BOOST_UT_MEMORYCHECK_COMMAND valgrind)

if(BOOST_UT_ENABLE_MEMCHECK AND BOOST_UT_MEMORYCHECK_COMMAND)
  function(ut name)
    add_executable(${name}_test ${name}.cpp)
    ut_add_custom_command_or_test(
      TARGET
      ${name}_test
      COMMAND
      ${BOOST_UT_MEMORYCHECK_COMMAND}
      --leak-check=full
      --error-exitcode=1
      ${CMAKE_CROSSCOMPILING_EMULATOR}
      ./${name}_test
    )
  endfunction()
else()
  function(ut name)
    add_executable(${name}_test ${name}.cpp)
    ut_add_custom_command_or_test(TARGET ${name}_test COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} ${name}_test)
  endfunction()
endif()

ut(ut)
foreach(
  program
  ub_measure
  ub_model
  ub_theory
  ub_vector
  ub_deque
  ub_map
  ub_unordered_map
  ub_algorithm
  ub_cstdlib
  ub_numeric
)
  ut(${program})
endforeach()

# These tests end the program with an error on purpose, so they cannot
# run after the build.
if(NOT BOOST_UT_ENABLE_RUN_AFTER_BUILD)
  add_executable(cfg_parse cfg_parse.cpp)
  target_link_libraries(cfg_parse PRIVATE Boost::ut)
  function(cfg_parse_test name count expected)
    add_test(NAME cfg_parse_${name} COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} cfg_parse --abortx ${count})
    set_tests_properties(cfg_parse_${name} PROPERTIES PASS_REGULAR_EXPRESSION "${expected}")
  endfunction()
  cfg_parse_test(count "5" "abort after 5 failures")
  cfg_parse_test(count_not_a_number "abc" "cannot parse option of --abortx")
  cfg_parse_test(count_too_large "99999999999999999999" "cannot parse option of --abortx")
  cfg_parse_test(count_negative "-1" "cannot parse option of --abortx")
  cfg_parse_test(count_with_plus "+5" "cannot parse option of --abortx")
  cfg_parse_test(count_with_space " 5" "cannot parse option of --abortx")
  function(cfg_parse_seed_test name seed expected)
    add_test(NAME cfg_parse_${name} COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} cfg_parse --rng-seed ${seed})
    set_tests_properties(cfg_parse_${name} PROPERTIES PASS_REGULAR_EXPRESSION "${expected}")
  endfunction()
  cfg_parse_seed_test(seed "7" "random number seed 7")
  cfg_parse_seed_test(seed_time "time" "random number seed 0")
  cfg_parse_seed_test(seed_not_time "clock" "cannot parse option of --rng-seed")
endif()

# The ground truth of the scaling tests' memory levels and bytes for
# each record, which measure rather than test.
foreach(program ub_memory_levels ub_record_bytes)
  add_executable(${program} ${program}.cpp)
endforeach()
if(WIN32)
  ut(win_compat_test)
endif()
