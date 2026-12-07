cmake_minimum_required(VERSION 3.16)
project(zombie_sim CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(zsim STATIC
  src/ai/brain.cpp
  src/ai/perception.cpp
  src/sim/actions.cpp
  src/sim/county.cpp
  src/sim/sim.cpp
  src/sim/shelter.cpp
  src/sim/supply.cpp
)
target_include_directories(zsim PUBLIC src)
find_package(OpenMP)
if(OpenMP_CXX_FOUND)
  target_link_libraries(zsim PUBLIC OpenMP::OpenMP_CXX)
endif()

add_executable(zombie_sim src/main.cpp)
target_link_libraries(zombie_sim PRIVATE zsim)
