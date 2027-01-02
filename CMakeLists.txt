cmake_minimum_required(VERSION 3.21)
# The DSP core, LADSPA plugin and CLI are plain C and build with the Makefile.
# This project is the window: a Qt6/QML app in src/gui over the same C core.
project(autodrums-gui VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Test)
if(COMMAND qt_policy)
  qt_policy(SET QTP0004 NEW)
endif()

add_library(autodrums_gui_core STATIC
  src/autodrums_dsp.c
  src/autodrums_shared.c
  src/autodrums_wav.c
  glue/glue_shared.c
  glue/glue_spectrum.c
  glue/glue_clock.c
  src/gui/drummodel.cpp src/gui/drummodel.h
  src/gui/theme.cpp src/gui/theme.h)
target_include_directories(autodrums_gui_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src/gui ${CMAKE_CURRENT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR}/glue)
target_link_libraries(autodrums_gui_core PUBLIC Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2 m)
target_compile_options(autodrums_gui_core PUBLIC -Wall -Wextra)

qt_add_executable(autodrums-gui src/gui/main.cpp)
target_link_libraries(autodrums-gui PRIVATE autodrums_gui_core)
target_compile_definitions(autodrums-gui PRIVATE AUTODRUMS_VERSION="${PROJECT_VERSION}")

set(qml_files Main.qml)
set(qml_sources "")
foreach(qml IN LISTS qml_files)
  set_source_files_properties(src/gui/${qml} PROPERTIES QT_RESOURCE_ALIAS ${qml})
  list(APPEND qml_sources src/gui/${qml})
endforeach()
qt_add_qml_module(autodrums-gui
  URI AutoDrums
  VERSION 1.0
  RESOURCE_PREFIX /qt/qml
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/AutoDrums
  QML_FILES ${qml_sources})

enable_testing()
add_executable(autodrums_gui_tests tests/gui_tests.cpp)
target_link_libraries(autodrums_gui_tests PRIVATE autodrums_gui_core Qt6::Test)
target_compile_definitions(autodrums_gui_tests PRIVATE AUTODRUMS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME autodrums_gui_tests COMMAND autodrums_gui_tests)
set_tests_properties(autodrums_gui_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

add_executable(autodrums_qml_wiring_tests tests/qml_wiring_tests.cpp)
target_link_libraries(autodrums_qml_wiring_tests PRIVATE autodrums_gui_core Qt6::Test Qt6::Quick)
target_compile_definitions(autodrums_qml_wiring_tests PRIVATE AUTODRUMS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME autodrums_qml_wiring_tests COMMAND autodrums_qml_wiring_tests)
set_tests_properties(autodrums_qml_wiring_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

install(TARGETS autodrums-gui RUNTIME DESTINATION bin)
install(FILES pkgbuild/autodrums-gui.desktop DESTINATION share/applications)
install(FILES pkgbuild/autodrums-gui.svg DESTINATION share/icons/hicolor/scalable/apps)
