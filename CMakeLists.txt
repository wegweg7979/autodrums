cmake_minimum_required(VERSION 3.21)
project(autodrums VERSION 1.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)
if(COMMAND qt_policy)
  qt_policy(SET QTP0004 NEW)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2_MIXER REQUIRED IMPORTED_TARGET SDL2_mixer)

qt_add_executable(autodrums guimain.cpp core.cpp gui/theme.cpp)
target_link_libraries(autodrums PRIVATE
  Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
  PkgConfig::SDL2_MIXER)
target_compile_definitions(autodrums PRIVATE AUTODRUMS_VERSION="${PROJECT_VERSION}")
target_include_directories(autodrums PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/gui)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(autodrums PRIVATE -Wall -Wextra)
endif()
install(TARGETS autodrums RUNTIME DESTINATION bin)
install(FILES flatpak/autodrums.desktop DESTINATION share/applications
        RENAME io.github.wegweg7979.autodrums.desktop)
install(FILES io.github.wegweg7979.autodrums.metainfo.xml DESTINATION share/metainfo)
install(FILES flatpak/autodrums-icon.png
        DESTINATION share/icons/hicolor/256x256/apps
        RENAME io.github.wegweg7979.autodrums.png)

qt_add_qml_module(autodrums
  URI AutoDrums
  VERSION 1.0
  RESOURCE_PREFIX /qt/qml
  OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/AutoDrums
  QML_FILES gui/Main.qml)

enable_testing()
add_test(NAME autodrums_version COMMAND autodrums --version)
set_tests_properties(autodrums_version PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
add_test(NAME autodrums_smoke COMMAND autodrums --status)
set_tests_properties(autodrums_smoke PROPERTIES ENVIRONMENT
  "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=dummy;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/test-config;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/test-data")

qt_add_executable(autodrums-tests tests/test_core.cpp core.cpp)
target_include_directories(autodrums-tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(autodrums-tests PRIVATE Qt6::Core Qt6::Gui PkgConfig::SDL2_MIXER)
target_compile_definitions(autodrums-tests PRIVATE AUTODRUMS_VERSION="${PROJECT_VERSION}")
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(autodrums-tests PRIVATE -Wall -Wextra)
endif()
add_test(NAME autodrums_core COMMAND autodrums-tests)
set_tests_properties(autodrums_core PROPERTIES ENVIRONMENT
  "QT_QPA_PLATFORM=offscreen;SDL_AUDIODRIVER=dummy;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/test-config;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/test-data")
