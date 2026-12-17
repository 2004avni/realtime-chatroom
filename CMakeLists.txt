cmake_minimum_required(VERSION 3.21)
project(realtime_chatroom LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(SQLite3 REQUIRED)

if(WIN32)
  add_executable(chatroom-server main.cpp)
  target_link_libraries(chatroom-server PRIVATE ws2_32)
else()
  add_executable(chatroom-server render_server.cpp)
endif()
target_link_libraries(chatroom-server PRIVATE SQLite::SQLite3)

file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/public)
file(COPY index.html app.js styles.css DESTINATION ${CMAKE_BINARY_DIR}/public)
