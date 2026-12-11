# cmake/triplets/x64-linux-asan.cmake
#
# Overlay triplet of the dev-full preset: the standard x64-linux triplet plus AddressSanitizer, so that the vcpkg libraries are instrumented like the test targets that link them. Mixing instrumented code with an uninstrumented Protobuf crashes at runtime. The host triplet stays x64-linux, so build tools such as protoc are built without ASan.

# Copied unchanged from the original triplet triplets/x64-linux.cmake in the vcpkg installation (~/vcpkg).
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Linux)

# Added for sysmon: build all packages with AddressSanitizer. -fno-omit-frame-pointer gives readable stack traces in ASan reports.
set(VCPKG_C_FLAGS "-fsanitize=address -fno-omit-frame-pointer")
set(VCPKG_CXX_FLAGS "-fsanitize=address -fno-omit-frame-pointer")
set(VCPKG_LINKER_FLAGS "-fsanitize=address")
