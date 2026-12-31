# The Spooky Cerberus launcher (adapted from Ocean Crab's): reads the player's own disc
# image, compiles the game on their machine and starts it. Install layout (the AppImage's usr/):
#   bin/SpookyCerberus  libexec/spookycerberus/{LegoHPNative,psp_recomp}  share/spookycerberus/

# The generated code must see the same definitions as the engine: they change
# inline code in the shared headers.
get_directory_property(RENGOKU_DEFINITIONS COMPILE_DEFINITIONS)
set(RENGOKU_GAME_FLAGS "")
foreach(definition IN LISTS RENGOKU_DEFINITIONS)
    string(APPEND RENGOKU_GAME_FLAGS "-D${definition}\n")
endforeach()
file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/game-flags.txt CONTENT "${RENGOKU_GAME_FLAGS}")

if(WIN32)
    set(LAUNCHER_PLATFORM platform_windows.cpp)
else()
    set(LAUNCHER_PLATFORM platform_linux.cpp)
endif()
# The launcher's own version (the engine keeps Ocean Crab's OCEANCRAB_VERSION).
set(SPOOKYCERBERUS_VERSION "0.2.0")  # shown by the launcher and compared with releases
# Where "Check for updates" looks: a GitHub repository (owner/name), or "off".
set(SPOOKYCERBERUS_UPDATE_REPO "nikita-crt/SpookyCerberus" CACHE STRING "GitHub repository the launcher updates from (off: no updates)")
add_executable(SpookyCerberus main.cpp setup.cpp iso_image.cpp update.cpp media.cpp fmv.cpp history.cpp archive.cpp catalog.cpp collection.cpp sounds.cpp program_text.cpp texts.cpp textures.cpp lz.cpp gmo.cpp fib.cpp fnmdl.cpp models.cpp ${LAUNCHER_PLATFORM})
target_compile_definitions(SpookyCerberus PRIVATE SPOOKYCERBERUS_VERSION="${SPOOKYCERBERUS_VERSION}"
                           SPOOKYCERBERUS_UPDATE_REPO="${SPOOKYCERBERUS_UPDATE_REPO}")
target_compile_options(SpookyCerberus PRIVATE -Wall -Wextra)
target_link_libraries(SpookyCerberus PRIVATE psprecomp_core spongebob_imgui ${SPONGEBOB_SDL2} Threads::Threads)
target_include_directories(SpookyCerberus SYSTEM PRIVATE ${stb_SOURCE_DIR})

# The disc's XMB animation and music (media.hpp): FFmpeg, found with pkg-config
# (packaging/ffmpeg/build.sh makes a small one). AUTO: when found.
set(SPOOKYCERBERUS_FFMPEG AUTO CACHE STRING "Play the disc's icon animation and music with FFmpeg (ON, OFF or AUTO)")
if(NOT SPOOKYCERBERUS_FFMPEG STREQUAL "OFF")
    pkg_check_modules(SPOOKYCERBERUS_AV IMPORTED_TARGET libavformat libavcodec libswscale libswresample libavutil)
    if(SPOOKYCERBERUS_AV_FOUND)
        target_compile_definitions(SpookyCerberus PRIVATE SPOOKYCERBERUS_MEDIA=1)
        target_link_libraries(SpookyCerberus PRIVATE PkgConfig::SPOOKYCERBERUS_AV)
        message(STATUS "Launcher media: FFmpeg ${SPOOKYCERBERUS_AV_libavcodec_VERSION}")
    elseif(SPOOKYCERBERUS_FFMPEG STREQUAL "ON")
        message(FATAL_ERROR "SPOOKYCERBERUS_FFMPEG=ON, but FFmpeg was not found (pkg-config)")
    else()
        message(STATUS "Launcher media: no FFmpeg (pictures only)")
    endif()
endif()

if(WIN32)
    # Install layout: SpookyCerberus.exe  engine/  share/
    set(LAUNCHER_BIN .)
    set(LAUNCHER_ENGINE engine)
    set(LAUNCHER_SHARE share)
    target_link_libraries(SpookyCerberus PRIVATE comdlg32 ole32 shell32 uuid)
    # No console window, and nothing else to carry next to it.
    target_link_options(SpookyCerberus PRIVATE -mwindows -static)
    target_link_options(psp_recomp PRIVATE -static)
    foreach(program SpookyCerberus psp_recomp LegoHPNative)
        target_sources(${program} PRIVATE ${CMAKE_SOURCE_DIR}/packaging/windows/spookycerberus.rc)
    endforeach()
else()
    set(LAUNCHER_BIN bin)
    set(LAUNCHER_ENGINE libexec/spookycerberus)
    set(LAUNCHER_SHARE share/spookycerberus)
    set_target_properties(SpookyCerberus PROPERTIES INSTALL_RPATH "$ORIGIN/../lib")
    set_target_properties(LegoHPNative PROPERTIES INSTALL_RPATH "$ORIGIN/../../lib")
endif()
install(TARGETS SpookyCerberus RUNTIME DESTINATION ${LAUNCHER_BIN})
# ARCHIVE (Windows): what the compiled game links against.
install(TARGETS LegoHPNative psp_recomp RUNTIME DESTINATION ${LAUNCHER_ENGINE} ARCHIVE DESTINATION ${LAUNCHER_ENGINE})
install(DIRECTORY ${CMAKE_SOURCE_DIR}/crab-core/include/psprecomp DESTINATION ${LAUNCHER_SHARE}/include)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/game-flags.txt DESTINATION ${LAUNCHER_SHARE})
install(FILES logo.bmp icon.bmp DESTINATION ${LAUNCHER_SHARE})
install(FILES ${imgui_SOURCE_DIR}/misc/fonts/Roboto-Medium.ttf DESTINATION ${LAUNCHER_SHARE})
