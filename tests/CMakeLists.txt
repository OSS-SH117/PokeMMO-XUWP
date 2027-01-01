cmake_minimum_required(VERSION 3.24)
project(tests LANGUAGES CXX)

add_executable(test_zip test_zip.cpp ../loader/zip.cpp)
target_compile_features(test_zip PRIVATE cxx_std_17)
target_compile_options(test_zip PRIVATE /W4 /utf-8 /EHsc)

# The loader's relay, tried on the Windows build machine.
add_executable(test_relay test_relay.cpp ../loader/relay.cpp ../src/platform.cpp)
target_compile_features(test_relay PRIVATE cxx_std_20)
target_compile_options(test_relay PRIVATE /W4 /permissive- /utf-8 /EHsc /bigobj)
target_link_libraries(test_relay PRIVATE WindowsApp)

# The choice between the USB drive and LocalState.
add_executable(test_storage test_storage.cpp ../loader/storage.cpp ../src/platform.cpp)
target_compile_features(test_storage PRIVATE cxx_std_20)
target_compile_options(test_storage PRIVATE /W4 /permissive- /utf-8 /EHsc /bigobj)
target_link_libraries(test_storage PRIVATE WindowsApp)

# Updating the client from the official ZIP.
add_executable(test_update test_update.cpp ../loader/update.cpp ../loader/zip.cpp ../src/platform.cpp)
target_compile_features(test_update PRIVATE cxx_std_20)
target_compile_options(test_update PRIVATE /W4 /permissive- /utf-8 /EHsc /bigobj)
target_link_libraries(test_update PRIVATE WindowsApp)
