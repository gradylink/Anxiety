function(_recipe_keystone_system)
  if(NOT CMAKE_CROSSCOMPILING)
    if(CL_REQ_VERSION)
      find_package(keystone ${CL_REQ_VERSION} CONFIG QUIET)
    else()
      find_package(keystone CONFIG QUIET)
    endif()
    if(TARGET keystone::keystone)
      return()
    endif()
  endif()
  cl_format_pkgconfig_req("keystone" "${CL_VERSION_REQ}" PKG_SPEC)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(keystone IMPORTED_TARGET GLOBAL ${PKG_SPEC})
  endif()
endfunction()

function(_recipe_keystone_package)
  if(CL_PACKAGE_MANAGER STREQUAL "apt")
    set(CL_PACKAGE_NAME "libkeystone-dev" PARENT_SCOPE)
  elseif(CL_PACKAGE_MANAGER STREQUAL "pacman")
    set(CL_PACKAGE_NAME "keystone" PARENT_SCOPE)
  elseif(CL_PACKAGE_MANAGER STREQUAL "brew")
    set(CL_PACKAGE_NAME "keystone" PARENT_SCOPE)
  endif()
endfunction()

function(_recipe_keystone_source)
  set(REF "0.9.2")
  if(CL_REQ_VERSION)
    set(REF "${CL_REQ_VERSION}")
  endif()
  cl_set_version("${REF}")

  set(SOURCE_OPTIONS
    "CMAKE_POLICY_VERSION_MINIMUM=3.5"
    "LLVM_TARGETS_TO_BUILD=ARM"
    "BUILD_LIBS_ONLY=ON"
    "KEYSTONE_BUILD_STATIC_RUNTIME=OFF"
  )
  if(CL_STATIC)
    list(APPEND SOURCE_OPTIONS "BUILD_SHARED_LIBS=OFF" "KEYSTONE_BUILD_STATIC=ON")
  endif()

  cl_import_source(
    NAME keystone
    REPO https://github.com/keystone-engine/keystone.git
    REF ${REF}
    OPTIONS ${SOURCE_OPTIONS}
  )
endfunction()
