cmake_minimum_required(VERSION 3.21)
project(realtime_chatroom LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SQLite3 REQUIRED)

add_executable(chatroom-server src/main.cpp)
target_link_libraries(chatroom-server PRIVATE SQLite::SQLite3)
if(WIN32)
  target_link_libraries(chatroom-server PRIVATE ws2_32)
endif()

file(COPY ${CMAKE_SOURCE_DIR}/public DESTINATION ${CMAKE_BINARY_DIR})
