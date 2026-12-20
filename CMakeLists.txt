cmake_minimum_required(VERSION 3.22)
project(lerp-settings VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LerpKit 1.0 REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS DBus Qml)

set(LERP_SETTINGS_CORE_DIR
  "${CMAKE_CURRENT_SOURCE_DIR}/../lerp/core/settings-core"
  CACHE PATH "Path to lerp/core/settings-core source tree"
)

if(NOT EXISTS "${LERP_SETTINGS_CORE_DIR}/src/SettingsStore.h")
  message(FATAL_ERROR
    "Could not find lerp/core/settings-core headers at ${LERP_SETTINGS_CORE_DIR}/src. "
    "Set -DLERP_SETTINGS_CORE_DIR=/path/to/lerp/core/settings-core."
  )
endif()

set(_qml_base "${CMAKE_INSTALL_PREFIX}/share/lerp/qml/Lerp")
set(_build_dir "${LERP_SETTINGS_CORE_DIR}/build")

find_library(LERP_SETTINGSCORE_LIB settingscore
  HINTS "${_qml_base}/Settings" "${_build_dir}"
  NO_DEFAULT_PATH
)
find_library(LERP_SYSTEM_LIB lerpsystem
  HINTS "${_qml_base}/System" "${_build_dir}"
  NO_DEFAULT_PATH
)
find_library(LERP_SETTINGSBACKEND_LIB lerpsettingsbackend
  HINTS "${_qml_base}/SettingsBackend" "${_build_dir}"
  NO_DEFAULT_PATH
)
find_library(LERP_PLUGINS_LIB lerpplugins
  HINTS "${_qml_base}/Plugins" "${_build_dir}"
  NO_DEFAULT_PATH
)

foreach(_var LERP_SETTINGSCORE_LIB LERP_SYSTEM_LIB LERP_SETTINGSBACKEND_LIB LERP_PLUGINS_LIB)
  if(NOT ${_var})
    message(FATAL_ERROR
      "Missing settings-core library ${_var}. Build and install lerp/core/settings-core first."
    )
  endif()
endforeach()

get_filename_component(_rpath_settings "${LERP_SETTINGSCORE_LIB}" DIRECTORY)
get_filename_component(_rpath_system "${LERP_SYSTEM_LIB}" DIRECTORY)
get_filename_component(_rpath_backend "${LERP_SETTINGSBACKEND_LIB}" DIRECTORY)
get_filename_component(_rpath_plugins "${LERP_PLUGINS_LIB}" DIRECTORY)

lerpkit_add_app(settings
  AUTOMOC_CORE
  APP_SOURCE src/SettingsApp.cpp
  CORE_SOURCES
    src/SettingsBackend.hpp
    src/SettingsBackend.cpp
    src/SettingsSystemActions.cpp
    src/PagesPersonalization.cpp
    src/PagesDisplaySound.cpp
    src/PagesConnectivity.cpp
    src/PagesPowerInput.cpp
    src/PagesSystem.cpp
  INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${LERP_SETTINGS_CORE_DIR}/src"
    "${LERP_SETTINGS_CORE_DIR}/build"
  EXTRA_LIBS
    Lerp::Kit
    Qt6::DBus
    Qt6::Qml
    "${LERP_SETTINGSCORE_LIB}"
    "${LERP_SYSTEM_LIB}"
    "${LERP_SETTINGSBACKEND_LIB}"
    "${LERP_PLUGINS_LIB}"
  EXTRA_RPATHS
    "${_rpath_settings}"
    "${_rpath_system}"
    "${_rpath_backend}"
    "${_rpath_plugins}"
  DESKTOP_FILES desktop/org.lerp.Settings.desktop
)
