# Native Windows build of engine 2 with zig's clang (MinGW target), the Windows twin of the VM's win-zig.cmake.
get_filename_component(TEK_WB "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
set(CMAKE_C_COMPILER "${TEK_WB}/zig-cc.cmd")
set(CMAKE_CXX_COMPILER "${TEK_WB}/zig-cxx.cmd")
set(CMAKE_AR "${TEK_WB}/zig-ar.cmd" CACHE FILEPATH "" FORCE)
set(CMAKE_RANLIB "${TEK_WB}/zig-ranlib.cmd" CACHE FILEPATH "" FORCE)
set(CMAKE_RC_COMPILER "${TEK_WB}/zig-rc.cmd")
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
