cmake_minimum_required(VERSION 3.16)
project(HelloQml VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.5 REQUIRED COMPONENTS Quick Qml)
qt_standard_project_setup(REQUIRES 6.5)

qt_add_executable(HelloQml main.cpp)

qt_add_qml_module(HelloQml
    URI HelloQml
    VERSION 1.0
    QML_FILES Main.qml
)

target_link_libraries(HelloQml PRIVATE Qt6::Quick)

#set_target_properties(HelloQml PROPERTIES
#    QT_QMLCACHEGEN_ARGUMENTS "--verbose"
#)