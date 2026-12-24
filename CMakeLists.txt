cmake_minimum_required(VERSION 3.22)

project(atomic-glance VERSION 0.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(AG_BUILD_UI "Build the GTK4 desktop application" ON)
option(AG_BUILD_CLI "Build the headless CLI" ON)
option(AG_BUILD_TESTS "Build the test suite" ON)
option(AG_BUILD_BENCHMARKS "Build the competitive benchmark harness" OFF)
option(AG_STATIC_LUA "Link Lua statically when the static archive is available (Linux)" ON)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(ZLIB REQUIRED)
pkg_check_modules(LUA REQUIRED IMPORTED_TARGET lua>=5.4)
pkg_check_modules(FREETYPE REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(LCMS2 REQUIRED IMPORTED_TARGET lcms2)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET libcrypto)

set(AG_LUA_LINK_LIBS "")
if(AG_STATIC_LUA AND UNIX AND NOT APPLE)
    find_file(AG_LUA_STATIC_LIBRARY
        NAMES liblua5.4.a liblua-5.4.a
        HINTS ${LUA_LIBRARY_DIRS}
        NO_DEFAULT_PATH
    )
    if(AG_LUA_STATIC_LIBRARY)
        message(STATUS "Linking Lua statically: ${AG_LUA_STATIC_LIBRARY}")
        set(AG_LUA_LINK_LIBS ${AG_LUA_STATIC_LIBRARY} ${CMAKE_DL_LIBS} m)
    endif()
endif()

function(ag_set_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wall -Wextra -Wpedantic>
    )
endfunction()

add_library(ag_pdf STATIC
    src/pdf/colorspace.cpp
    src/pdf/content_lexer.cpp
    src/pdf/crypto.cpp
    src/pdf/engine.cpp
    src/pdf/file.cpp
    src/pdf/filters.cpp
    src/pdf/font.cpp
    src/pdf/image.cpp
    src/pdf/jpeg.cpp
    src/pdf/lexer.cpp
    src/pdf/object.cpp
    src/pdf/raster.cpp
    src/pdf/render.cpp
    src/pdf/shading.cpp
)
target_include_directories(ag_pdf PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ag_pdf
    PUBLIC
        ZLIB::ZLIB
        PkgConfig::FREETYPE
        PkgConfig::LCMS2
        PkgConfig::OPENSSL
        Threads::Threads
)
ag_set_warnings(ag_pdf)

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
target_include_directories(ag_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_include_directories(ag_core PRIVATE ${LUA_INCLUDE_DIRS})
if(AG_LUA_LINK_LIBS)
    target_link_libraries(ag_core
        PUBLIC
            ag_pdf
            ${AG_LUA_LINK_LIBS}
            Threads::Threads
            ZLIB::ZLIB
    )
else()
    target_link_libraries(ag_core
        PUBLIC
            ag_pdf
            PkgConfig::LUA
            Threads::Threads
            ZLIB::ZLIB
    )
endif()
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

if(AG_BUILD_BENCHMARKS)
    find_path(MUPDF_INCLUDE_DIR mupdf/fitz.h)
    find_library(MUPDF_LIBRARY mupdf)
    add_executable(engine-bench benchmarks/engine_bench.cpp)
    target_link_libraries(engine-bench PRIVATE ag_core)
    ag_set_warnings(engine-bench)
    if(MUPDF_INCLUDE_DIR AND MUPDF_LIBRARY)
        target_compile_definitions(engine-bench PRIVATE AG_HAVE_MUPDF)
        target_include_directories(engine-bench PRIVATE ${MUPDF_INCLUDE_DIR})
        target_link_libraries(engine-bench PRIVATE ${MUPDF_LIBRARY})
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
install(FILES README.md LICENSE CHANGELOG.md CONTRIBUTING.md CODE_OF_CONDUCT.md SECURITY.md
        PDF_ENGINE_ARCHITECTURE.md PDF_ENGINE_PERFORMANCE.md docs/extensions.md docs/architecture.md
        DESTINATION share/doc/atomic-glance)
