cmake_minimum_required(VERSION 3.25)

project(gyldan-log
    VERSION 0.1.0
    DESCRIPTION "Small structured logging with owned deferred capture"
    LANGUAGES CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

option(GYLDAN_LOG_BUILD_TESTS "Build the gyldan-log tests" ${PROJECT_IS_TOP_LEVEL})
option(GYLDAN_LOG_INSTALL "Generate the gyldan-log install rules" ${PROJECT_IS_TOP_LEVEL})
option(GYLDAN_LOG_FETCH_GOOGLETEST
    "Download the pinned GoogleTest release when no installed package is found (tests only)" OFF)

# C++23 with compiler extensions disabled, for everything this project
# compiles when it is the top-level project. A consumer's own settings are
# left alone.
if(PROJECT_IS_TOP_LEVEL)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

# Header-only; production dependencies are the C++ standard library and threads.
find_package(Threads REQUIRED)
add_library(gyldan_log INTERFACE)
add_library(gyldan::log ALIAS gyldan_log)
set_target_properties(gyldan_log PROPERTIES EXPORT_NAME log)
target_include_directories(gyldan_log INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(gyldan_log INTERFACE cxx_std_23)
target_link_libraries(gyldan_log INTERFACE Threads::Threads)
target_compile_options(gyldan_log INTERFACE $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>)

if(GYLDAN_LOG_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(GYLDAN_LOG_INSTALL)
    install(TARGETS gyldan_log EXPORT gyldan-log-targets)
    install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

    set(config_dir ${CMAKE_INSTALL_DATADIR}/cmake/gyldan-log)
    install(EXPORT gyldan-log-targets
        NAMESPACE gyldan::
        DESTINATION ${config_dir})
    configure_package_config_file(cmake/gyldan-log-config.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/gyldan-log-config.cmake
        INSTALL_DESTINATION ${config_dir})
    write_basic_package_version_file(${CMAKE_CURRENT_BINARY_DIR}/gyldan-log-config-version.cmake
        COMPATIBILITY SameMinorVersion
        ARCH_INDEPENDENT)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/gyldan-log-config.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/gyldan-log-config-version.cmake
        DESTINATION ${config_dir})
endif()
