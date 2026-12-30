# Keyless entry on a computer, without the car, the key or the board: see
# keyless_test.cpp. Needs nothing but a C++17 compiler:
#   cmake -S . -B build && cmake --build build -j && ctest --test-dir build -j4 --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(keyless_test CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

set(KEYLESS ${CMAKE_CURRENT_SOURCE_DIR}/../../lib/keyless)
file(GLOB KEYLESS_SOURCES CONFIGURE_DEPENDS ${KEYLESS}/*.cpp)

add_executable(keyless_test keyless_test.cpp ${KEYLESS_SOURCES})
target_compile_options(keyless_test PRIVATE -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined)
target_link_options(keyless_test PRIVATE -fsanitize=address,undefined)
target_compile_definitions(keyless_test PRIVATE
    KEYLESS_LOGS="${CMAKE_CURRENT_SOURCE_DIR}/../../../re/data/logs")

# The page over the real answers, in the same world: see page_server.cpp.
add_executable(page_server page_server.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../../src/keyless_web.cpp ${KEYLESS_SOURCES})
target_include_directories(page_server PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/shim ${CMAKE_CURRENT_SOURCE_DIR}/../../src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../include ${KEYLESS})
target_compile_options(page_server PRIVATE -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined)
target_link_options(page_server PRIVATE -fsanitize=address,undefined)
target_compile_definitions(page_server PRIVATE
    KEYLESS_LOGS="${CMAKE_CURRENT_SOURCE_DIR}/../../../re/data/logs"
    WEB_PAGE="${CMAKE_CURRENT_SOURCE_DIR}/../../web/index.html")

enable_testing()
foreach(share RANGE 3)
    add_test(NAME keyless_test_${share} COMMAND keyless_test --share=${share}/4)
endforeach()
