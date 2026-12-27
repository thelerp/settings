cmake_minimum_required(VERSION 3.22)
project(lerp-settings VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LerpKit 1.0 REQUIRED)
find_package(LerpCore REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS DBus)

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
  EXTRA_LIBS
    Lerp::Kit
    Lerp::SettingsCore
    Lerp::SystemCore
    Lerp::SystemBridges
    Qt6::DBus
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
