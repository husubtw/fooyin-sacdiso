cmake_minimum_required(VERSION 3.19)

project(
    fooyin-sacdiso
    VERSION 0.2.0
    DESCRIPTION "Super Audio CD (SACD) ISO input plugin for fooyin"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SACDISO_BUILD_BUNDLE "Build .fyplugin bundle (overrides target INSTALL_RPATH)" OFF)

find_package(Fooyin REQUIRED)

find_package(PkgConfig REQUIRED)
pkg_check_modules(FFMPEG REQUIRED libavcodec libavutil libswresample)

add_subdirectory(plugin)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(sacdiso PRIVATE -Wall -Wextra)
endif()

if(SACDISO_BUILD_BUNDLE)
    if(NOT COMMAND create_fooyin_plugin_bundle)
        message(FATAL_ERROR "SACDISO_BUILD_BUNDLE requires Fooyin 0.16.0+ (create_fooyin_plugin_bundle not found)")
    endif()
    create_fooyin_plugin_bundle(
        sacdiso
        NAME fooyin-sacdiso
        FILES README.md
        LICENSE_FILES LICENSE
    )
endif()

include(CTest)

if(BUILD_TESTING)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    add_executable(
        test_sacd_core
        tools/test_sacd_core.cpp
        plugin/sacdimage.cpp
    )
    target_include_directories(test_sacd_core PRIVATE plugin)
    target_include_directories(test_sacd_core SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(test_sacd_core PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(
        test_sacd_core
        PRIVATE Qt6::Core
                ${FFMPEG_LIBRARIES}
    )

    add_executable(
        test_backend
        tools/test_backend.cpp
        plugin/sacdimage.cpp
        plugin/sacdinput.cpp
        plugin/sacdmetabase.cpp
    )
    target_include_directories(test_backend PRIVATE plugin)
    target_include_directories(test_backend SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(test_backend PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(
        test_backend
        PRIVATE Fooyin::Core
                Fooyin::Utils
                Qt6::Core
                Qt6::Network
                ${FFMPEG_LIBRARIES}
    )

    add_executable(
        test_metabase
        tools/test_metabase.cpp
        plugin/sacdimage.cpp
        plugin/sacdinput.cpp
        plugin/sacdmetabase.cpp
    )
    target_include_directories(test_metabase PRIVATE plugin)
    target_include_directories(test_metabase SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
    target_link_directories(test_metabase PRIVATE ${FFMPEG_LIBRARY_DIRS})
    target_link_libraries(
        test_metabase
        PRIVATE Fooyin::Core
                Fooyin::Utils
                Qt6::Core
                Qt6::Network
                ${FFMPEG_LIBRARIES}
    )

    target_compile_definitions(test_sacd_core PRIVATE SACDISO_HAVE_FFMPEG_DSD_FMT=$<BOOL:${SACDISO_HAVE_FFMPEG_DSD_FMT}>)
    target_compile_definitions(test_backend PRIVATE SACDISO_HAVE_FFMPEG_DSD_FMT=$<BOOL:${SACDISO_HAVE_FFMPEG_DSD_FMT}>)
    target_compile_definitions(test_metabase PRIVATE SACDISO_HAVE_FFMPEG_DSD_FMT=$<BOOL:${SACDISO_HAVE_FFMPEG_DSD_FMT}>)

    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(test_sacd_core PRIVATE -Wall -Wextra)
        target_compile_options(test_backend PRIVATE -Wall -Wextra)
        target_compile_options(test_metabase PRIVATE -Wall -Wextra)
    endif()

    set(SACD_TEST_FIXTURE_DIR "${CMAKE_CURRENT_BINARY_DIR}/test_fixtures")
    file(MAKE_DIRECTORY "${SACD_TEST_FIXTURE_DIR}")

    set(MAKE_SACD_ISO "${CMAKE_CURRENT_SOURCE_DIR}/tools/make_sacd_iso.py")

    # Helper macro to register fixture generator + test
    add_test(
        NAME generate_fixtures
        COMMAND
            ${Python3_EXECUTABLE} -c
            "import subprocess, sys; py, mk, d = sys.argv[1:4]; cmds = [ \
              [py, mk, f'{d}/basic_2048.iso', '--with-igl', '--seconds-per-track', '0.4'], \
              [py, mk, f'{d}/basic_2064.iso', '--with-igl', '--psn-2064', '--seconds-per-track', '0.4'], \
              [py, mk, f'{d}/dst_raw.iso', '--dst-raw', '--seconds-per-track', '0.4'], \
              [py, mk, f'{d}/multisector.iso', '--text-gap', '--multisector-text', '--second-text-channel', '--seconds-per-track', '0.2'], \
              [py, mk, f'{d}/layout_31.iso', '--only-multi', '--channels-multi', '4', '--loudspeaker-multi', '2', '--seconds-per-track', '0.4'], \
              [py, mk, f'{d}/layout_51.iso', '--only-multi', '--channels-multi', '6', '--loudspeaker-multi', '4', '--seconds-per-track', '0.4'], \
              [py, mk, f'{d}/stereo_only.iso', '--no-multi', '--seconds-per-track', '0.2'], \
              [py, mk, f'{d}/emaster.iso', '--no-multi', '--with-emaster-gap', '--seconds-per-track', '0.4'], \
            ]; [subprocess.check_call(c) for c in cmds]"
            "${Python3_EXECUTABLE}" "${MAKE_SACD_ISO}" "${SACD_TEST_FIXTURE_DIR}"
    )
    set_tests_properties(generate_fixtures PROPERTIES FIXTURES_SETUP sacd_all_fixtures)

    add_test(
        NAME sacd_core_unit
        COMMAND $<TARGET_FILE:test_sacd_core> --unit-tests
    )

    add_test(
        NAME sacd_core_2048
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/basic_2048.iso"
                --expect-sector-size 2048
                --expect-title "Alpha tone"
                --expect-title "Bravo tone"
                --expect-title "Surround tone"
                --expect-performer "Test Ensemble"
                --expect-performer "Test Ensemble"
                --expect-performer "Test Ensemble"
    )
    set_tests_properties(sacd_core_2048 PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_core_2064_psn_and_md5
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/basic_2064.iso"
                --expect-sector-size 2064
                --expect-same-md5 "${SACD_TEST_FIXTURE_DIR}/basic_2048.iso"
                --expect-title "Alpha tone"
                --expect-title "Bravo tone"
                --expect-title "Surround tone"
    )
    set_tests_properties(sacd_core_2064_psn_and_md5 PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_core_dst_raw
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/dst_raw.iso"
                --expect-sector-size 2048
    )
    set_tests_properties(sacd_core_dst_raw PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_core_multisector_text
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/multisector.iso"
                --metadata-only
                --expect-title "Alpha tone"
                --expect-title "Bravo tone"
                --expect-title "Surround tone"
    )
    set_tests_properties(sacd_core_multisector_text PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_core_multisector_text_de
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/multisector.iso"
                --metadata-only
                --lang de
                --expect-title "Alt Alpha tone"
                --expect-title "Alt Bravo tone"
                --expect-title "Alt Surround tone"
                --expect-performer "Alt Test Ensemble"
                --expect-performer "Alt Test Ensemble"
                --expect-performer "Alt Test Ensemble"
    )
    set_tests_properties(sacd_core_multisector_text_de PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_core_multisector_text_fallback
        COMMAND $<TARGET_FILE:test_sacd_core> "${SACD_TEST_FIXTURE_DIR}/multisector.iso"
                --metadata-only
                --lang fr
                --expect-title "Alpha tone"
                --expect-title "Bravo tone"
                --expect-title "Surround tone"
                --expect-performer "Test Ensemble"
                --expect-performer "Test Ensemble"
                --expect-performer "Test Ensemble"
    )
    set_tests_properties(sacd_core_multisector_text_fallback PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_backend_full
        COMMAND $<TARGET_FILE:test_backend> "${SACD_TEST_FIXTURE_DIR}/basic_2048.iso"
                --psn "${SACD_TEST_FIXTURE_DIR}/basic_2064.iso"
                --dst-raw "${SACD_TEST_FIXTURE_DIR}/dst_raw.iso"
                --layout-31 "${SACD_TEST_FIXTURE_DIR}/layout_31.iso"
                --layout-51 "${SACD_TEST_FIXTURE_DIR}/layout_51.iso"
                --stereo-only "${SACD_TEST_FIXTURE_DIR}/stereo_only.iso"
                --multi-only "${SACD_TEST_FIXTURE_DIR}/layout_51.iso"
                --emaster "${SACD_TEST_FIXTURE_DIR}/emaster.iso"
                --multisector "${SACD_TEST_FIXTURE_DIR}/multisector.iso"
    )
    set_tests_properties(sacd_backend_full PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)

    add_test(
        NAME sacd_metabase
        COMMAND $<TARGET_FILE:test_metabase> "${SACD_TEST_FIXTURE_DIR}/basic_2048.iso"
    )
    set_tests_properties(sacd_metabase PROPERTIES FIXTURES_REQUIRED sacd_all_fixtures)
endif()
