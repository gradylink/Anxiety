cmake_minimum_required(VERSION 3.21)

project(anxiety-manager CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT PLAYDATE_SDK_PATH)
  message(FATAL_ERROR "You need to use '-DCMAKE_TOOLCHAIN_FILE=playdate-toolchain.cmake'")
endif()

add_executable(anxiety-manager src/main.cpp src/entry.cpp src/utils.cpp src/exploit.cpp)

target_include_directories(anxiety-manager SYSTEM PRIVATE "${PLAYDATE_SDK_PATH}/C_API")
target_compile_definitions(anxiety-manager PRIVATE TARGET_PLAYDATE=1 TARGET_EXTENSION=1)
target_compile_options(anxiety-manager PRIVATE
  -Wall -Wno-unknown-pragmas -Wdouble-promotion
  -falign-functions=16 -fomit-frame-pointer
  -ffunction-sections -fdata-sections
  -mword-relocations -fno-common
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-use-cxa-atexit>
)

target_link_options(anxiety-manager PRIVATE
 "-nostartfiles"
 "-T${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld"
 "-Wl,--gc-sections,--no-warn-mismatch,--emit-relocs,--no-warn-rwx-segments"
  "-Wl,--wrap=malloc,--wrap=free,--wrap=realloc,--wrap=calloc,--wrap=_malloc_r,--wrap=_free_r,--wrap=_realloc_r,--wrap=_calloc_r"
 "--entry" "eventHandlerShim"
)

file(READ "${PLAYDATE_SDK_PATH}/C_API/buildsupport/link_map.ld" _pd_ld)
string(REPLACE "SECTIONS\n{" "SECTIONS\n{\n\tPROVIDE(__exidx_start = 0);\n\tPROVIDE(__exidx_end = 0);" _pd_ld "${_pd_ld}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/playdate_link_map.ld" "${_pd_ld}")

# Bundle

set(PDX_DIR "${CMAKE_CURRENT_BINARY_DIR}/pdx/Source")
file(MAKE_DIRECTORY "${PDX_DIR}")
file(COPY_FILE "${CMAKE_CURRENT_SOURCE_DIR}/pdxinfo" "${PDX_DIR}/pdxinfo")

set_target_properties(anxiety-manager PROPERTIES OUTPUT_NAME "anxiety-manager.elf" SUFFIX "")
add_custom_command(TARGET anxiety-manager POST_BUILD
  COMMAND ${CMAKE_STRIP} --strip-unneeded -R .comment -g "$<TARGET_FILE:anxiety-manager>" -o "${PDX_DIR}/pdex.elf"
  COMMAND ${CMAKE_SIZE_UTIL} "$<TARGET_FILE:anxiety-manager>"
  COMMAND "${PLAYDATE_SDK_PATH}/bin/pdc" -sdkpath "${PLAYDATE_SDK_PATH}" "${PDX_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/anxiety-manager.pdx"

  COMMENT "Packaging PDX..."
)
