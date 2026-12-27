cmake_minimum_required(VERSION 3.20)
project(Equili LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE Debug)
endif()

option(EQUILI_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" ON)

add_compile_options(-Wall -Wextra -Wconversion -Wsign-conversion -Werror)

if(EQUILI_SANITIZE)
	add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
	add_link_options(-fsanitize=address,undefined)
endif()

add_library(equili_engine STATIC
	engine/codec.cpp
	engine/events.cpp
	engine/files.cpp
	engine/journal.cpp
	engine/ledger.cpp
	engine/matching_engine.cpp
	engine/order_book.cpp
	engine/sequencer.cpp
	engine/snapshot.cpp
)
target_include_directories(equili_engine PUBLIC engine)

add_executable(run_scenarios tests/scenario_runner.cpp)
target_link_libraries(run_scenarios PRIVATE equili_engine)

add_executable(unit_tests tests/unit_tests.cpp)
target_link_libraries(unit_tests PRIVATE equili_engine)

find_package(benchmark QUIET)
if(benchmark_FOUND)
	add_executable(engine_bench bench/engine_bench.cpp)
	target_link_libraries(engine_bench PRIVATE equili_engine benchmark::benchmark_main)
endif()

enable_testing()
add_test(NAME unit_tests COMMAND unit_tests)

file(GLOB_RECURSE scenario_files CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/scenarios/*.scn)
foreach(scenario IN LISTS scenario_files)
	cmake_path(RELATIVE_PATH scenario BASE_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/tests/scenarios OUTPUT_VARIABLE name)
	add_test(NAME ${name} COMMAND run_scenarios ${scenario})
endforeach()
