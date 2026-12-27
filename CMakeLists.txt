cmake_minimum_required(VERSION 3.22)
project(lerp-settings VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LerpKit 1.0 REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS DBus)

set(LERP_CORE_PREFIX "${CMAKE_INSTALL_PREFIX}" CACHE PATH "Prefix containing liblerp-* and include/lerp/core")
if(NOT EXISTS "${LERP_CORE_PREFIX}/include/lerp/core/TypedSettings.h")
  set(LERP_CORE_PREFIX "$ENV{HOME}/.local")
endif()

set(_core_inc "${LERP_CORE_PREFIX}/include/lerp/core")
if(NOT EXISTS "${_core_inc}/SettingsClient.h")
  message(FATAL_ERROR
    "Could not find installed LerpCore headers at ${_core_inc}. "
    "Build and install lerp/core first (cmake --install lerp/core/build --prefix ~/.local)."
  )
endif()

find_library(LERP_SETTINGS_CORE_LIB lerp-settings-core
  HINTS "${LERP_CORE_PREFIX}/lib" "${LERP_CORE_PREFIX}/lib64"
  REQUIRED
)
find_library(LERP_SYSTEM_CORE_LIB lerp-system-core
  HINTS "${LERP_CORE_PREFIX}/lib" "${LERP_CORE_PREFIX}/lib64"
  REQUIRED
)
find_library(LERP_SYSTEM_BRIDGES_LIB lerp-system-bridges
  HINTS "${LERP_CORE_PREFIX}/lib" "${LERP_CORE_PREFIX}/lib64"
  REQUIRED
)

get_filename_component(_rpath_settings "${LERP_SETTINGS_CORE_LIB}" DIRECTORY)
get_filename_component(_rpath_system "${LERP_SYSTEM_CORE_LIB}" DIRECTORY)
get_filename_component(_rpath_bridges "${LERP_SYSTEM_BRIDGES_LIB}" DIRECTORY)

lerpkit_add_app(settings
  AUTOMOC_CORE
  APP_SOURCE src/SettingsApp.cpp
  CORE_SOURCES
    src/LerpReleaseManager.hpp
    src/LerpReleaseManager.cpp
    src/SettingsBackend.hpp
    src/SettingsBackend.cpp
    src/SettingsSystemActions.cpp
    src/PagesPersonalization.cpp
    src/PagesDisplaySound.cpp
    src/PagesConnectivity.cpp
    src/PagesPowerInput.cpp
    src/PagesShortcuts.cpp
    src/PagesApps.cpp
    src/PagesAccessibility.cpp
    src/PagesSystem.cpp
    src/PagesPlugins.cpp
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${_core_inc}"
  EXTRA_LIBS
    Lerp::Kit
    Qt6::DBus
    "${LERP_SETTINGS_CORE_LIB}"
    "${LERP_SYSTEM_CORE_LIB}"
    "${LERP_SYSTEM_BRIDGES_LIB}"
  EXTRA_RPATHS
    "${_rpath_settings}"
    "${_rpath_system}"
    "${_rpath_bridges}"
  DESKTOP_FILES desktop/org.lerp.Settings.desktop
)

include(CTest)
if(BUILD_TESTING)
  add_executable(test_lerp_release_manager
    tests/TestLerpReleaseManager.cpp
    src/LerpReleaseManager.hpp
    src/LerpReleaseManager.cpp
  )
  target_compile_features(test_lerp_release_manager PRIVATE cxx_std_23)
  set_target_properties(test_lerp_release_manager PROPERTIES AUTOMOC ON)
  target_include_directories(test_lerp_release_manager PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(test_lerp_release_manager PRIVATE Qt6::Core)
  lerp_apply_hardening(test_lerp_release_manager)
  add_test(NAME test_lerp_release_manager COMMAND test_lerp_release_manager)
endif()
