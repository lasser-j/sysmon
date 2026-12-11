# cmake/VcpkgToolchain.cmake
#
# Toolchain file of the dev-full preset. It uses the vcpkg installation in VCPKG_ROOT if that environment variable is set, otherwise the default location ~/vcpkg.

if(DEFINED ENV{VCPKG_ROOT})
    set(_vcpkg_root "$ENV{VCPKG_ROOT}")
else()
    set(_vcpkg_root "$ENV{HOME}/vcpkg")
endif()

if(NOT EXISTS "${_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
    message(FATAL_ERROR "vcpkg not found in '${_vcpkg_root}'. Clone it to ~/vcpkg or set VCPKG_ROOT, see docs/build.md.")
endif()

include("${_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
