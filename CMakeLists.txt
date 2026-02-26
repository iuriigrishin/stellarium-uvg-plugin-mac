cmake_minimum_required(VERSION 3.22)

# This plugin must be built from inside the Stellarium source tree
# (e.g. stellarium/plugins/ConstellationGame). There is no stable external SDK.
if(NOT TARGET AllStaticPlugins)
    project(ConstellationGamePlugin VERSION 0.1.0 LANGUAGES CXX)
    message(FATAL_ERROR
        "ConstellationGame must be built inside a Stellarium source tree via "
        "Stellarium's top-level CMake.\n"
        "See README.md for the in-tree build workflow (regular checkout or "
        "optional git submodule for Stellarium).")
endif()

SET(CONSTELLATIONGAME_VERSION "0.1.0")

# Build uvg-solver (disable tests inside Stellarium build)
set(BUILD_TESTING_SAVED ${BUILD_TESTING})
set(BUILD_TESTING OFF)
add_subdirectory(extern/uvg-solver)
set(BUILD_TESTING ${BUILD_TESTING_SAVED})

INCLUDE_DIRECTORIES(
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
LINK_DIRECTORIES(${CMAKE_BINARY_DIR}/src)

ADD_LIBRARY(ConstellationGame-static STATIC
    src/ConstellationGameModule.hpp
    src/ConstellationGameModule.cpp
    src/ConstellationGameModule_view.cpp
    src/ConstellationGameModule_input.cpp
    src/ConstellationGameModule_render.cpp
    src/GameStateModel.hpp
    src/GameStateModel.cpp
)
SET_TARGET_PROPERTIES(ConstellationGame-static PROPERTIES OUTPUT_NAME "ConstellationGame")
TARGET_LINK_LIBRARIES(ConstellationGame-static
    Qt${QT_VERSION_MAJOR}::Core Qt${QT_VERSION_MAJOR}::Gui uvg)
SET_TARGET_PROPERTIES(ConstellationGame-static PROPERTIES COMPILE_FLAGS "-DQT_STATICPLUGIN")
ADD_DEPENDENCIES(AllStaticPlugins ConstellationGame-static)
SET_TARGET_PROPERTIES(ConstellationGame-static PROPERTIES FOLDER "plugins/ConstellationGame")

# Install data to user modules directory
IF(APPLE)
    SET(CMAKE_INSTALL_PREFIX $ENV{HOME}/Library/Application\ Support/Stellarium)
ELSE()
    SET(CMAKE_INSTALL_PREFIX $ENV{HOME}/.stellarium)
ENDIF()
INSTALL(FILES
        data/iau_constellations_88_point.uvg
        data/iau_constellations_88_line.uvg
        DESTINATION "modules/ConstellationGame/data")
