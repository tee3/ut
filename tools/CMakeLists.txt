#
# Copyright (c) 2026 Thomas Brown <tabsoftwareconsulting@gmail.com>
#
# Distributed under the Boost Software License, Version 1.0.
# (See accompanying file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
#
# Utilities that measure the computer for the scaling tests of
# boost/ut/ub.hpp: its memory levels, as their options, and the bytes
# the containers keep for each record.
foreach(program ub_memory_levels ub_record_bytes)
  add_executable(${program} ${program}.cpp)
  target_link_libraries(${program} PRIVATE Boost::ut)
endforeach()
