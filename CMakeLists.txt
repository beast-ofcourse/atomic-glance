cmake_minimum_required(VERSION 3.22)

project(atomic-glance VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(AG_BUILD_UI "Build the GTK4 desktop application" ON)
option(AG_BUILD_CLI "Build the headless CLI" ON)
option(AG_BUILD_TESTS "Build the test suite" ON)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(ZLIB REQUIRED)
pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua>=5.4)

find_file(MUPDF_LIBRARY
    NAMES libmupdf.so.28 libmupdf.so.28.2 libmupdf.so libmupdf.dylib mupdf.dll
    HINTS ENV MUPDF_LIB_DIR /usr/lib /usr/lib64 /usr/local/lib /usr/local/lib64 /lib64 /opt/homebrew/lib
    REQUIRED
)

function(ag_set_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>
    )
endfunction()

add_library(ag_core STATIC
    src/core/document.cpp
    src/core/extension.cpp
    src/core/persistence.cpp
    src/core/platform_paths.cpp
    src/core/png_writer.cpp
    src/core/search.cpp
    src/core/text_util.cpp
    src/core/worker.cpp
)
target_include_directories(ag_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mupdf/include
)
target_link_libraries(ag_core
    PUBLIC
        ${MUPDF_LIBRARY}
        PkgConfig::LUA
        Threads::Threads
        ZLIB::ZLIB
)
ag_set_warnings(ag_core)

if(AG_BUILD_CLI)
    add_executable(atomic-glance-cli src/cli/main.cpp)
    target_link_libraries(atomic-glance-cli PRIVATE ag_core)
    ag_set_warnings(atomic-glance-cli)
    add_custom_command(TARGET atomic-glance-cli POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions
            $<TARGET_FILE_DIR:atomic-glance-cli>/extensions
    )
endif()

if(AG_BUILD_UI)
    pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.10)
    add_executable(atomic-glance
        src/ui/main.cpp
        src/ui/app_window.cpp
        src/ui/viewer.cpp
        src/ui/sidebar.cpp
        src/ui/extension_host.cpp
        src/ui/page_view.cpp
        src/ui/theme.cpp
    )
    target_link_libraries(atomic-glance PRIVATE ag_core PkgConfig::GTK4)
    ag_set_warnings(atomic-glance)
    add_custom_command(TARGET atomic-glance POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/extensions
            $<TARGET_FILE_DIR:atomic-glance>/extensions
    )
endif()

if(AG_BUILD_TESTS AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/core_tests.cpp")
    enable_testing()
    add_executable(atomic-glance-tests tests/core_tests.cpp)
    target_link_libraries(atomic-glance-tests PRIVATE ag_core)
    ag_set_warnings(atomic-glance-tests)
    target_compile_definitions(atomic-glance-tests PRIVATE
        AG_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
    )
    add_test(NAME core COMMAND atomic-glance-tests)
    if(AG_BUILD_CLI)
        add_test(NAME cli_version COMMAND atomic-glance-cli version)
    endif()
endif()

install(TARGETS ag_core ARCHIVE DESTINATION lib)
if(AG_BUILD_CLI)
    install(TARGETS atomic-glance-cli RUNTIME DESTINATION bin)
endif()
if(TARGET atomic-glance)
    install(TARGETS atomic-glance RUNTIME DESTINATION bin BUNDLE DESTINATION .)
endif()
install(DIRECTORY extensions/ DESTINATION share/atomic-glance/extensions)
install(FILES README.md docs/extensions.md docs/architecture.md DESTINATION share/doc/atomic-glance)
