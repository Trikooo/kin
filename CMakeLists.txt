cmake_minimum_required(VERSION 3.20)
project(kin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(kin_core STATIC
    core/src/key_event.cpp
    core/src/when_expr.cpp
    core/src/jsonc.cpp
    core/src/mode_controller.cpp
    core/src/keymap_engine.cpp
    core/src/tab_space_model.cpp
    core/src/adblock_engine.cpp
    core/src/browser_data.cpp
    core/src/browser_importer.cpp
)
find_package(SQLite3 REQUIRED)
target_link_libraries(kin_core PUBLIC SQLite::SQLite3)
target_include_directories(kin_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/core/include)

if(MSVC)
    target_compile_options(kin_core PRIVATE /W4)
else()
    target_compile_options(kin_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_executable(kin_sim tools/kin_sim/main.cpp)
target_link_libraries(kin_sim PRIVATE kin_core)

enable_testing()
add_executable(kin_tests tests/kin_tests.cpp)
target_link_libraries(kin_tests PRIVATE kin_core)
add_test(NAME kin_unit_tests COMMAND kin_tests)
