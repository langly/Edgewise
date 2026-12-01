cmake_minimum_required(VERSION 3.16)
project(vcd_viewer CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.3 REQUIRED COMPONENTS Widgets)

# Everything except main() goes in a static library shared by the app and the tests.
add_library(vcd_core STATIC
    src/MainWindow.cpp src/MainWindow.h
    src/WaveView.cpp src/WaveView.h
    src/SignalTree.cpp src/SignalTree.h
    src/MarkerPanel.cpp src/MarkerPanel.h
    src/VcdData.cpp src/VcdData.h
    src/ValueFormat.cpp src/ValueFormat.h)
target_include_directories(vcd_core PUBLIC src)
target_link_libraries(vcd_core PUBLIC Qt6::Widgets)
if(MSVC)
    target_compile_options(vcd_core PRIVATE /W4)
else()
    target_compile_options(vcd_core PRIVATE -Wall -Wextra)
endif()

add_executable(vcd_viewer src/main.cpp)
target_link_libraries(vcd_viewer PRIVATE vcd_core)
# macOS needs a non-empty bundle identifier: without one the out-of-process
# Open/Save panel refuses to show and QFileDialog returns an empty path at once.
set_target_properties(vcd_viewer PROPERTIES
    WIN32_EXECUTABLE ON
    MACOSX_BUNDLE ON
    MACOSX_BUNDLE_GUI_IDENTIFIER org.example.vcd-viewer
    MACOSX_BUNDLE_BUNDLE_NAME "VCD Viewer"
    MACOSX_BUNDLE_SHORT_VERSION_STRING 0.1
    MACOSX_BUNDLE_BUNDLE_VERSION 0.1)

option(VCD_BUILD_TESTS "Build unit tests (needs Qt6 Test)" ON)
if(VCD_BUILD_TESTS)
    find_package(Qt6 QUIET COMPONENTS Test)
    if(Qt6Test_FOUND)
        enable_testing()
        add_executable(tst_viewer tests/tst_viewer.cpp)
        target_link_libraries(tst_viewer PRIVATE vcd_core Qt6::Test)
        add_test(NAME tst_viewer COMMAND tst_viewer)
        set_tests_properties(tst_viewer PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
endif()
