# FFmpeg (avcodec, avutil, swresample) is a hard dependency of fooyin itself, so it has
# already been located by the top-level CMakeLists.txt.
if(NOT FFMPEG_FOUND)
    message(STATUS "FFmpeg not found; skipping sacdiso plugin.")
    return()
endif()

include(CheckCXXSourceCompiles)
set(CMAKE_REQUIRED_INCLUDES ${FFMPEG_INCLUDE_DIRS})
check_cxx_source_compiles(
    "
    extern \"C\" {
    #include <libavutil/samplefmt.h>
    }
    int main() {
        AVSampleFormat fmt = AV_SAMPLE_FMT_DSD;
        return static_cast<int>(fmt);
    }
    "
    SACDISO_HAVE_FFMPEG_DSD_FMT
)
unset(CMAKE_REQUIRED_INCLUDES)

set(SACDISO_SOURCES
    sacdimage.cpp
    sacdimage.h
    sacdinput.cpp
    sacdinput.h
    sacdmetabase.cpp
    sacdmetabase.h
    sacdisoplugin.cpp
    sacdisoplugin.h
    sacdisosettings.h
    sacdisosettingsdialog.cpp
    sacdisosettingsdialog.h
)

set(SACDISO_DEPENDS
    Fooyin::Core
    Fooyin::Gui
    ${FFMPEG_LIBRARIES}
)

if(COMMAND create_fooyin_plugin_internal)
    create_fooyin_plugin_internal(
        sacdiso
        DEPENDS ${SACDISO_DEPENDS}
        SOURCES ${SACDISO_SOURCES}
    )
else()
    create_fooyin_plugin(
        sacdiso
        DEPENDS ${SACDISO_DEPENDS}
        SOURCES ${SACDISO_SOURCES}
    )
endif()

if(SACDISO_HAVE_FFMPEG_DSD_FMT)
    target_compile_definitions(sacdiso PRIVATE SACDISO_HAVE_FFMPEG_DSD_FMT=1)
endif()

target_include_directories(sacdiso SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(sacdiso PRIVATE ${FFMPEG_LIBRARY_DIRS})
