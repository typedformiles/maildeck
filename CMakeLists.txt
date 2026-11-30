cmake_minimum_required(VERSION 3.21)
project(maildeck LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 DBus Test)

# Everything but main.cpp, shared by the app and the tests, so each source
# compiles once and a new file in src/ needs no line here.
file(GLOB maildeck_sources CONFIGURE_DEPENDS src/*.cpp src/*.h)
list(REMOVE_ITEM maildeck_sources ${CMAKE_SOURCE_DIR}/src/main.cpp)
add_library(maildeck_core STATIC ${maildeck_sources})
target_include_directories(maildeck_core PUBLIC src)
target_link_libraries(maildeck_core PUBLIC
  Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::DBus)
target_compile_options(maildeck_core PUBLIC -Wall -Wextra)

add_executable(maildeck src/main.cpp src/resources.qrc)
target_link_libraries(maildeck PRIVATE maildeck_core)

# The tests load the real Main.qml, so they carry the resources too.
enable_testing()
add_executable(maildeck_tests tests/maildeck_tests.cpp src/resources.qrc)
target_link_libraries(maildeck_tests PRIVATE maildeck_core Qt6::Test)
add_test(NAME maildeck_tests COMMAND maildeck_tests)
set_tests_properties(maildeck_tests PROPERTIES ENVIRONMENT QT_QPA_PLATFORM=offscreen)

# `cmake --install build --prefix ~/.local` puts the app in the launcher
# before it is packaged; a package installs the same files under /usr.
include(GNUInstallDirs)
install(TARGETS maildeck RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES share/maildeck.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES share/maildeck.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)
install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/maildeck)
