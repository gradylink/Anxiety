cmake_minimum_required(VERSION 3.21)
project(Anxiety CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/cl-bootstrap.cmake)
cl_repo()

option(ANXIETY_BUILD_CLI "Build the anxiety command-line tool." ${PROJECT_IS_TOP_LEVEL})

# For user-made crypto implementations
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/crypto.cpp)
  set(ANXIETY_CRYPTO_SOURCE src/crypto.cpp)
else()
  set(ANXIETY_CRYPTO_SOURCE src/crypto_stub.cpp)
endif()

add_library(anxiety STATIC
  src/firmware_image.cpp
  src/patch_container.cpp
  src/patch_log.cpp
  src/patch_registry.cpp
  src/patch_vm.cpp
  src/pattern.cpp
  src/disasm.cpp
  src/assembler.cpp
  src/instruction_pattern.cpp
  src/runtime_helpers.cpp
  src/symbol_db.cpp
  ${ANXIETY_CRYPTO_SOURCE}
)
add_library(anxiety::anxiety ALIAS anxiety)

target_include_directories(anxiety PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
)

cl_add_dep(anxiety lua VERSION "5.5.1" PRIVATE)

cl_add_recipe(capstone ${CMAKE_CURRENT_SOURCE_DIR}/cmake/capstone.cmake)
cl_add_dep(anxiety capstone VERSION "5.0.3" PRIVATE STATIC)

cl_add_recipe(keystone ${CMAKE_CURRENT_SOURCE_DIR}/cmake/keystone.cmake)
cl_add_dep(anxiety keystone PRIVATE STATIC)

cl_add_dep(anxiety sqlite3 PRIVATE STATIC)

# For crypto dependencies
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/crypto.cmake)
  include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/crypto.cmake)
endif()

if(ANXIETY_BUILD_CLI)
  add_executable(anxiety-cli
    tools/cli/main.cpp
    tools/cli/pdos_zip.cpp
  )
  target_link_libraries(anxiety-cli PRIVATE anxiety::anxiety)
  cl_add_dep(anxiety-cli miniz VERSION "3.1.2" PRIVATE STATIC)
  cl_add_recipe(tomlplusplus ${CMAKE_CURRENT_SOURCE_DIR}/cmake/tomlplusplus.cmake)
  cl_add_dep(anxiety-cli tomlplusplus PRIVATE)
  set_target_properties(anxiety-cli PROPERTIES OUTPUT_NAME "anxiety")
endif()
