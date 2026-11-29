// Test-only host build of the pure sorting core; not part of the Android mod.
cmake_minimum_required(VERSION 3.22)
project(chest_sorter_core_tests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)
FetchContent_Declare(json URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz)
FetchContent_MakeAvailable(json)

add_executable(core_test test_main.cpp ../core/ChestSorterCore.cpp)
target_include_directories(core_test PRIVATE ..)
target_link_libraries(core_test PRIVATE nlohmann_json::nlohmann_json)
