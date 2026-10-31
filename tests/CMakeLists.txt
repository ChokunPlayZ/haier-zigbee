cmake_minimum_required(VERSION 3.16)
project(haier_host_tests LANGUAGES CXX)
enable_testing()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(UPSTREAM ../components/haier_protocol/upstream/src)
add_executable(haier_tests test_haier.cpp ../components/haier/haier_codec.cpp
    ${UPSTREAM}/protocol/haier_message.cpp ${UPSTREAM}/protocol/haier_protocol.cpp
    ${UPSTREAM}/transport/haier_frame.cpp ${UPSTREAM}/transport/protocol_transport.cpp
    ${UPSTREAM}/utils/haier_log.cpp)
target_include_directories(haier_tests PRIVATE ../components/haier/include ${UPSTREAM})
target_compile_options(haier_tests PRIVATE -Wall -Wextra -UNDEBUG)
option(HAIER_SANITIZE "Enable address/undefined behavior sanitizers" OFF)
if(HAIER_SANITIZE)
    target_compile_options(haier_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(haier_tests PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME haier_tests COMMAND haier_tests)
