# Standalone host build of the pure sorting-core tests.
#
#   cmake -S tests -B build-tests -G Ninja
#   cmake --build build-tests
#   ctest --test-dir build-tests -V
#
# The repository root also exposes the same target via -DLEVI_BUILD_TESTS=ON;
# this file stays standalone so the tests can be built without the Android
# toolchain and without fetching the preloader SDK.
cmake_minimum_required(VERSION 3.22)
project(chest_sorter_core_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(json)

set(LEVI_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src" CACHE PATH "Repository src directory")

add_executable(core_test
    test_main.cpp
    "${LEVI_SRC_DIR}/core/ChestSorterCore.cpp"
)
target_include_directories(core_test PRIVATE "${LEVI_SRC_DIR}")
target_link_libraries(core_test PRIVATE nlohmann_json::nlohmann_json)

enable_testing()
add_test(NAME core COMMAND core_test)
