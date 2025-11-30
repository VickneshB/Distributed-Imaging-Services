cmake_minimum_required(VERSION 3.10)
project(distributed_imaging CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(OpenCV REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(ZeroMQ REQUIRED libzmq)
find_package(SQLite3 REQUIRED)

include_directories(
    ${OpenCV_INCLUDE_DIRS}
    ${ZeroMQ_INCLUDE_DIRS}
    ${SQLite3_INCLUDE_DIRS}
    ${CMAKE_SOURCE_DIR}/src
)

link_directories(${ZeroMQ_LIBRARY_DIRS})

add_executable(image_generator src/app1.cpp)
target_link_libraries(image_generator
    ${OpenCV_LIBS}
    ${ZeroMQ_LIBRARIES}
)

add_executable(feature_extractor src/app2.cpp)
target_link_libraries(feature_extractor
    ${OpenCV_LIBS}
    ${ZeroMQ_LIBRARIES}
)

add_executable(data_logger src/app3.cpp)
target_link_libraries(data_logger
    ${OpenCV_LIBS}
    ${ZeroMQ_LIBRARIES}
    SQLite::SQLite3
)