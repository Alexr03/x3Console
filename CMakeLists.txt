cmake_minimum_required(VERSION 3.24)
project(x3console VERSION 0.1.1 LANGUAGES CXX RC)

add_library(x3console SHARED src/x3console.cpp src/frame.cpp src/x3console.rc)
target_compile_features(x3console PRIVATE cxx_std_20)
target_compile_options(x3console PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(x3console PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE X3CONSOLE_VERSION="${PROJECT_VERSION}")
target_link_libraries(x3console PRIVATE user32 gdi32 shell32 shlwapi d3d12 dxgi d3dcompiler)
# Static runtime: the DLL is dropped into the mods folder on its own.
set_target_properties(x3console PROPERTIES PREFIX "" OUTPUT_NAME "x3Console" SUFFIX ".dll"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The colour parsing and the interface for other mods, checked without the game: ctest -C Release in the build folder.
enable_testing()
add_executable(console_test tests/console_test.cpp)
add_dependencies(console_test x3console)
target_include_directories(console_test PRIVATE src include)
target_compile_features(console_test PRIVATE cxx_std_20)
target_compile_options(console_test PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(console_test PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
add_test(NAME console COMMAND console_test WORKING_DIRECTORY $<TARGET_FILE_DIR:x3console>)

# The frame hook, against a real Direct3D 12 swap chain of the test's own: the console must appear in the presented frame.
add_executable(frame_test tests/frame_test.cpp)
add_dependencies(frame_test x3console)
target_compile_features(frame_test PRIVATE cxx_std_20)
target_compile_options(frame_test PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(frame_test PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_link_libraries(frame_test PRIVATE user32 gdi32 d3d12 dxgi)
add_test(NAME frame COMMAND frame_test WORKING_DIRECTORY $<TARGET_FILE_DIR:x3console>)
