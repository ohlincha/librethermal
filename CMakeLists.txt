cmake_minimum_required(VERSION 3.21)
project(LibreThermal VERSION 0.1.10 LANGUAGES CXX)
# LibreThermal: TGA and DSC analysis (analysis only).  src/core: readers + analysis (Qt Core), thermal_core
#   src/cli: librethermal-cli    src/gui + src/app: the window (Qt Widgets)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 6.2 REQUIRED COMPONENTS Core Network Widgets)
add_compile_definitions(LIBRETHERMAL_VERSION="${PROJECT_VERSION}")
if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
  add_compile_definitions(NOMINMAX _USE_MATH_DEFINES)
else()
  add_compile_options(-Wall -Wextra)
endif()
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/core/*.cpp src/core/*.h)
add_library(thermal_core STATIC ${CORE_SOURCES})
target_include_directories(thermal_core PUBLIC src)
target_link_libraries(thermal_core PUBLIC Qt6::Core)
add_executable(librethermal-cli src/cli/main.cpp)
target_link_libraries(librethermal-cli PRIVATE thermal_core Qt6::Network)

file(GLOB GUI_SOURCES CONFIGURE_DEPENDS src/gui/*.cpp src/gui/*.h src/app/*.cpp src/app/*.h)
qt_add_executable(librethermal WIN32 MACOSX_BUNDLE ${GUI_SOURCES})
target_link_libraries(librethermal PRIVATE thermal_core Qt6::Widgets Qt6::Network)
set_target_properties(librethermal PROPERTIES OUTPUT_NAME LibreThermal)
qt_add_resources(librethermal res PREFIX "/" BASE resources FILES resources/theme.qss resources/icon.png resources/help/instructions.html resources/help/methods.html
                 resources/fonts/Inter-Regular.ttf resources/fonts/Inter-Medium.ttf resources/fonts/Inter-SemiBold.ttf
                 resources/fonts/Inter-Bold.ttf resources/fonts/JetBrainsMono-Regular.ttf resources/fonts/JetBrainsMono-SemiBold.ttf)

enable_testing()
add_executable(test_core tests/test_core.cpp)
target_link_libraries(test_core PRIVATE thermal_core)
add_test(NAME core COMMAND test_core)
add_executable(test_files tests/test_files.cpp)
target_link_libraries(test_files PRIVATE thermal_core)
add_test(NAME files COMMAND test_files)
# the window driven from outside, and pictures of every page
list(FILTER GUI_SOURCES EXCLUDE REGEX "src/gui/main.cpp")
add_executable(librethermal-windowtest tests/window_test.cpp ${GUI_SOURCES})
target_link_libraries(librethermal-windowtest PRIVATE thermal_core Qt6::Widgets Qt6::Network)
qt_add_resources(librethermal-windowtest testres PREFIX "/" BASE resources FILES resources/theme.qss resources/icon.png resources/help/instructions.html resources/help/methods.html
                 resources/fonts/Inter-Regular.ttf resources/fonts/Inter-Medium.ttf resources/fonts/Inter-SemiBold.ttf
                 resources/fonts/Inter-Bold.ttf resources/fonts/JetBrainsMono-Regular.ttf resources/fonts/JetBrainsMono-SemiBold.ttf)
add_test(NAME window-remote COMMAND librethermal-windowtest $<TARGET_FILE:librethermal-cli> ${CMAKE_BINARY_DIR}/pictures)
set_tests_properties(window-remote PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

include(cmake/Install.cmake)
