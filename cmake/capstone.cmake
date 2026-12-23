function(_recipe_capstone_system)
  if(NOT CMAKE_CROSSCOMPILING)
    if(CL_REQ_VERSION)
      find_package(capstone ${CL_REQ_VERSION} CONFIG QUIET)
    else()
      find_package(capstone CONFIG QUIET)
    endif()
    if(TARGET capstone::capstone)
      return()
    endif()
  endif()
  cl_format_pkgconfig_req("capstone" "${CL_VERSION_REQ}" PKG_SPEC)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(capstone IMPORTED_TARGET GLOBAL ${PKG_SPEC})
  endif()
endfunction()

function(_recipe_capstone_package)
  if(CL_PACKAGE_MANAGER STREQUAL "apt")
    set(CL_PACKAGE_NAME "libcapstone-dev" PARENT_SCOPE)
  elseif(CL_PACKAGE_MANAGER STREQUAL "pacman")
    set(CL_PACKAGE_NAME "capstone" PARENT_SCOPE)
  elseif(CL_PACKAGE_MANAGER STREQUAL "brew")
    set(CL_PACKAGE_NAME "capstone" PARENT_SCOPE)
  endif()
endfunction()

function(_recipe_capstone_source)
  set(REF "5.0.3")
  if(CL_REQ_VERSION)
    set(REF "${CL_REQ_VERSION}")
  endif()
  cl_set_version("${REF}")

  set(SOURCE_OPTIONS
    "CAPSTONE_ARCHITECTURE_DEFAULT=OFF"
    "CAPSTONE_ARM_SUPPORT=ON"
    "CAPSTONE_BUILD_TESTS=OFF"
    "CAPSTONE_BUILD_CSTOOL=OFF"
  )
  if(CL_STATIC)
    list(APPEND SOURCE_OPTIONS "CAPSTONE_BUILD_SHARED_LIBS=OFF")
  endif()

  cl_import_source(
    NAME capstone
    REPO https://github.com/capstone-engine/capstone.git
    REF ${REF}
    OPTIONS ${SOURCE_OPTIONS}
  )
endfunction()
