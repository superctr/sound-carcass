cmake_minimum_required(VERSION 3.16)
project(scemu C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
	set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
# everything goes into the plugin, a shared object, as much as into the tools
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

option(SCEMU_BUILD_TOOLS "Build the command-line tools" ON)
option(SCEMU_EXTERNAL_EXEC_ALLOCATOR
	"Do not build sljit's executable-memory allocator; the integrator supplies one through scemu_config" OFF)
option(SCEMU_H8500_JIT "Build the H8/510 dynamic translator (the interpreter stays the fallback)" ON)
option(SCEMU_BUILD_PLUGIN "Build the CLAP plugin" ON)
option(SCEMU_SP_ONE_SHOT_MUTE "Silence an S-7xx one-shot voice after its loop (not the measured chip)" ON)

# ---------------------------------------------------------------------------
# sljit, built from the submodule as a static library

add_library(sljit STATIC thirdparty/sljit/sljit_src/sljitLir.c)
target_include_directories(sljit PUBLIC thirdparty/sljit/sljit_src)
target_compile_definitions(sljit PUBLIC SLJIT_CONFIG_AUTO=1 SLJIT_DEBUG=0 SLJIT_VERBOSE=0)
if(SCEMU_EXTERNAL_EXEC_ALLOCATOR)
	target_compile_definitions(sljit PUBLIC SLJIT_EXECUTABLE_ALLOCATOR=0)
endif()
if(NOT MSVC)
	target_compile_options(sljit PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# the library

# what the library is built from: the CPU cores, the chips, the peripherals, the state stream, the JIT's memory
# and the MIDI queue; internal, reached through scemu
add_library(scemu_core STATIC
	src/cpu/h8500.c
	src/cpu/i80c196kb.c
	src/cpu/sh2.c
	src/cpu/sh7042.c
	src/cpu/sh7034.c
	src/cpu/sh7709.c
	src/cpu/sh2_jit.c
	src/dsp/xp.c
	src/dsp/xv.c
	src/dsp/xv_drc.c
	src/dsp/gp.c
	src/dsp/lsp.c
	src/dsp/mr.c
	src/dsp/meq.c
	src/dsp/mix.c
	src/dsp/sp.c
	src/dsp/tvf.c
	src/analog/analog.c
	src/analog/jv880_out.c
	src/analog/sc55_out.c
	src/analog/jd800_out.c
	src/analog/xv_out.c
	src/analog/jv1080_out.c
	src/analog/sc88_out.c
	src/analog/s770_out.c
	src/periph/uipc.c
	src/periph/sc88_hle.c
	src/periph/sc55_hle.c
	src/periph/usb_midi.c
	src/periph/i8251.c
	src/periph/lcd.c
	src/periph/glcd.c
	src/periph/flash.c
	src/periph/m66273.c
	src/periph/fdc37c78.c
	src/periph/i2c_eeprom.c
	src/periph/sed1335.c
	src/periph/t6963c.c
	src/periph/rf5c16.c
	src/periph/msx_mouse.c
	src/periph/rc100_hle.c
	src/periph/st7565.c
	src/periph/t6a04.c
	src/periph/esp53c9x.c
	src/periph/smartmedia.c
	src/periph/scsi.c
	src/periph/upd765.c
	src/periph/ee93c46.c
	src/periph/mb89352.c
	src/core/state.c
	src/core/midi_queue.c
	src/core/jit.c
	src/core/bus.c
)
if(SCEMU_H8500_JIT)
	target_sources(scemu_core PRIVATE src/cpu/h8500_jit.c)
	target_compile_definitions(scemu_core PUBLIC SCEMU_H8500_JIT=1)
endif()
target_compile_definitions(scemu_core PRIVATE SCEMU_SP_ONE_SHOT_MUTE=$<BOOL:${SCEMU_SP_ONE_SHOT_MUTE}>)
target_include_directories(scemu_core PUBLIC src)
target_link_libraries(scemu_core PRIVATE sljit)
if(NOT MSVC)
	target_link_libraries(scemu_core PUBLIC m)
	target_compile_options(scemu_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-unused-function)
endif()

# PUGL, from the submodule: the plugin's and scgui's windows, drawn with OpenGL
find_package(OpenGL QUIET)
if(WIN32)
	set(PUGL_PLATFORM thirdparty/pugl/src/win.c thirdparty/pugl/src/win_gl.c)
	set(PUGL_LIBS gdi32 user32 shlwapi dwmapi)
	set(PUGL_FOUND ${OpenGL_FOUND})
else()
	find_package(X11 QUIET)
	set(PUGL_PLATFORM thirdparty/pugl/src/x11.c thirdparty/pugl/src/x11_gl.c)
	set(PUGL_LIBS ${X11_LIBRARIES} ${X11_Xext_LIB})
	set(PUGL_FOUND ${OpenGL_FOUND})
	if(NOT X11_FOUND OR NOT X11_Xext_FOUND)
		set(PUGL_FOUND FALSE)
	endif()
endif()
if(PUGL_FOUND)
	add_library(pugl STATIC thirdparty/pugl/src/common.c thirdparty/pugl/src/internal.c ${PUGL_PLATFORM})
	target_include_directories(pugl PUBLIC thirdparty/pugl/include)
	target_compile_definitions(pugl PUBLIC PUGL_STATIC PRIVATE PUGL_INTERNAL USE_XRANDR=0)
	if(NOT WIN32)
		target_compile_definitions(pugl PRIVATE _POSIX_C_SOURCE=200809L)
		# the pointer's shapes over the widgets, when libXcursor is there
		if(X11_Xcursor_FOUND)
			target_link_libraries(pugl PUBLIC ${X11_Xcursor_LIB})
		else()
			target_compile_definitions(pugl PRIVATE USE_XCURSOR=0)
		endif()
	endif()
	target_link_libraries(pugl PUBLIC ${PUGL_LIBS} OpenGL::GL)
	if(NOT MSVC)
		target_compile_options(pugl PRIVATE -w)
	endif()
endif()

# scemu, the library: every machine on its board
add_library(scemu STATIC
	src/scemu/scemu.c
	src/board/sc88.c
	src/board/sc8850.c
	src/board/sc8820.c
	src/board/sc55.c
	src/board/sc55mk2.c
	src/board/wave.c
	src/board/matrix.c
	src/scemu/midi_map.c
	src/scemu/modes.c
	src/board/xv3080.c
	src/board/jv1080.c
	src/board/xv_ga.c
	src/board/xv5080.c
	src/board/jv880.c
	src/board/sd.c
	src/board/fantom.c
	src/board/s7_ga.c
	src/board/s7_ext.c
	src/board/sp700.c
	src/board/s760.c
	src/board/s770.c
)
target_include_directories(scemu PUBLIC src)
target_link_libraries(scemu PUBLIC scemu_core)
target_link_libraries(scemu PRIVATE sljit)
if(NOT MSVC)
	target_compile_options(scemu PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-unused-function)
endif()

# the XV editor's JavaScript (src/editor) in QuickJS-ng, its modules and maps built in
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/quickjs EXCLUDE_FROM_ALL)
file(GLOB_RECURSE EDITOR_FILES RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/src/editor CONFIGURE_DEPENDS
	src/editor/js/*.js src/editor/maps/*.json src/editor/panel/*.png src/editor/panel/*.json src/editor/editor.css)
list(SORT EDITOR_FILES)
list(TRANSFORM EDITOR_FILES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/ OUTPUT_VARIABLE EDITOR_FILE_PATHS)
# the address maps synthfs keeps (thirdparty/synthfs/maps), under the editor's own maps/
file(GLOB SYNTHFS_MAPS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/synthfs/maps/*.json)
if(NOT SYNTHFS_MAPS)
	message(FATAL_ERROR "thirdparty/synthfs/maps is missing: git submodule update --init")
endif()
list(SORT SYNTHFS_MAPS)
foreach(f ${SYNTHFS_MAPS})
	get_filename_component(name ${f} NAME)
	if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/maps/${name})
		message(FATAL_ERROR "maps/${name} is in src/editor/maps and in thirdparty/synthfs/maps")
	endif()
	list(APPEND EDITOR_FILES maps/${name}=${f})
	list(APPEND EDITOR_FILE_PATHS ${f})
endforeach()
string(REPLACE ";" "," EDITOR_FILE_LIST "${EDITOR_FILES}")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.c
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/src/editor "-DFILES=${EDITOR_FILE_LIST}"
	        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.c -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	DEPENDS ${EDITOR_FILE_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	COMMENT "the editor's files")
# quickdom: the editor's document and window, styles, layout, fonts, input and drawing (with GL and the window
# when there is PUGL), from the submodule or a working copy of it
set(QUICKDOM_DIR "" CACHE PATH "a quickdom checkout to build instead of the submodule thirdparty/quickdom")
if(NOT QUICKDOM_DIR)
	set(QUICKDOM_DIR ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/quickdom)
endif()
if(NOT EXISTS ${QUICKDOM_DIR}/thirdparty/nanovg/src/nanovg.h)
	message(FATAL_ERROR "quickdom is not there: git submodule update --init --recursive thirdparty/quickdom")
endif()
if(TARGET pugl)
	set(QUICKDOM_GL ON CACHE BOOL "" FORCE)
	set(QUICKDOM_PUGL ON CACHE BOOL "" FORCE)
	set(QUICKDOM_PUGL_TARGET pugl CACHE STRING "" FORCE)
endif()
add_subdirectory(${QUICKDOM_DIR} ${CMAKE_CURRENT_BINARY_DIR}/quickdom EXCLUDE_FROM_ALL)
add_library(editor_host STATIC src/editor/host.c ${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.c)
target_include_directories(editor_host PUBLIC src)
target_link_libraries(editor_host PUBLIC quickdom PRIVATE qjs m)


# Standard MIDI Files, and the text in their names
add_library(scemu_smf STATIC src/smf/smf.c src/smf/sjis.c)
target_include_directories(scemu_smf PUBLIC src)
if(NOT MSVC)
	target_compile_options(scemu_smf PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# Recomposer songs made Standard MIDI Files: rcm2smf (the submodule's converter) in QuickJS-ng
set(RCM_FILES rcm_converter.js rcm_ctrl_converter.js)
list(TRANSFORM RCM_FILES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rcm2smf/ OUTPUT_VARIABLE RCM_FILE_PATHS)
string(REPLACE ";" "," RCM_FILE_LIST "${RCM_FILES}")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.c
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rcm2smf "-DFILES=${RCM_FILE_LIST}" -DNAME=rcm_bundle
	        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.c -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	DEPENDS ${RCM_FILE_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	COMMENT "rcm2smf's modules")
add_library(scemu_rcm STATIC src/smf/rcm.c ${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.c)
target_link_libraries(scemu_rcm PUBLIC scemu_smf PRIVATE qjs)
if(NOT MSVC)
	target_compile_options(scemu_rcm PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# zlib, for the ROM zips and the plugin's state
find_package(ZLIB QUIET)
# where the system has none (the Windows build): miniz's zlib, from thirdparty/miniz
if(NOT ZLIB_FOUND AND NOT TARGET ZLIB::ZLIB)
	add_library(miniz STATIC thirdparty/miniz/miniz.c)
	target_include_directories(miniz PUBLIC thirdparty/miniz/zlib thirdparty/miniz)
	target_compile_options(miniz PRIVATE -w)
	add_library(ZLIB::ZLIB ALIAS miniz)
endif()
# ---------------------------------------------------------------------------
# PortAudio, PortMidi and libsamplerate, built from the submodules as static
# libraries, for the players; the library itself resamples nothing

if(SCEMU_BUILD_TOOLS)
	set(BUILD_SHARED_LIBS OFF)
	set(PA_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
	set(PA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
	set(PA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
	set(BUILD_PORTMIDI_TESTS OFF CACHE BOOL "" FORCE)
	set(BUILD_JAVA_NATIVE_INTERFACE OFF CACHE BOOL "" FORCE)
	set(BUILD_TESTING OFF)              # libsamplerate's tests, through the CTest module
	set(LIBSAMPLERATE_EXAMPLES OFF)     # they want libsndfile
	set(LIBSAMPLERATE_INSTALL OFF)
	set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
	add_subdirectory(thirdparty/portaudio EXCLUDE_FROM_ALL)
	add_subdirectory(thirdparty/portmidi EXCLUDE_FROM_ALL)
	set_target_properties(portaudio portmidi PROPERTIES C_EXTENSIONS ON)
	if(NOT MSVC)
		target_compile_options(portaudio PRIVATE -w)
		target_compile_options(portmidi PRIVATE -w)
	endif()
endif()
# libsamplerate for the players and the plugins alike
if(SCEMU_BUILD_TOOLS OR SCEMU_BUILD_PLUGIN)
	set(BUILD_SHARED_LIBS OFF)
	set(BUILD_TESTING OFF)
	set(LIBSAMPLERATE_EXAMPLES OFF)
	set(LIBSAMPLERATE_INSTALL OFF)
	set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
	set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # libsamplerate asks for 3.1
	add_subdirectory(thirdparty/libsamplerate EXCLUDE_FROM_ALL)
	unset(CMAKE_POLICY_VERSION_MINIMUM)
	if(NOT MSVC)
		target_compile_options(samplerate PRIVATE -w)
	endif()
endif()

# synthfs, the sampler disk images' and wave boards' formats and lists: the host's, so not in wasm builds
if(NOT EMSCRIPTEN)
	if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/synthfs/CMakeLists.txt)
		message(FATAL_ERROR "thirdparty/synthfs is missing: git submodule update --init")
	endif()
	add_subdirectory(thirdparty/synthfs EXCLUDE_FROM_ALL)
endif()

# what the player, the plugin and the renderer share around the library: the ROM sets found by content and read
# from zips, the machines' files, the glass, the resampler, the Sound Canvases' key combinations, and the player's
# settings and machine
if(TARGET samplerate)
	add_library(scemu_host STATIC src/host/roms.c src/host/keys.c src/host/build.c src/host/volume.c src/host/resample.c
		src/host/files.c src/host/glass.c src/host/lcd_font.c src/host/combos.c src/host/conf.c src/host/machine.c src/host/states.c src/host/auxmix.c src/host/drive_sound.c src/host/library.c src/host/contents.c)
	target_include_directories(scemu_host PUBLIC src)
	target_link_libraries(scemu_host PUBLIC scemu scemu_smf ZLIB::ZLIB samplerate)
	target_link_libraries(scemu_host PUBLIC synthfs)
	find_package(Threads REQUIRED)
	target_link_libraries(scemu_host PUBLIC Threads::Threads)
	if(WIN32)
		target_link_libraries(scemu_host PUBLIC shell32)
	endif()
	if(NOT MSVC)
		target_compile_options(scemu_host PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
endif()

# the renderer, and what a Sound Canvas calls its sounds for the editor's name files (docs/editor/web/make_names.py)
if(SCEMU_BUILD_TOOLS)
	add_executable(scemu-cli src/cli/cli.c)
	target_link_libraries(scemu-cli PRIVATE scemu_host editor_host scemu_rcm)
	add_executable(scemu-names src/cli/names.c)
	target_link_libraries(scemu-names PRIVATE scemu_host)
endif()

# the editor in a window of its own: quickdom's PUGL view
if(TARGET quickdom_pugl)
	add_library(editor_window STATIC src/editor/window.c)
	target_include_directories(editor_window PUBLIC src)
	target_link_libraries(editor_window PUBLIC editor_host quickdom_pugl m)
	if(NOT MSVC)
		target_compile_options(editor_window PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
	# the desktop's own file dialogs, from the submodule: the XDG portal over D-Bus, Windows' own
	find_package(PkgConfig QUIET)
	if(PkgConfig_FOUND AND NOT WIN32)
		pkg_check_modules(DBUS QUIET dbus-1)
	endif()
	find_package(Threads)
	if((WIN32 OR DBUS_FOUND) AND Threads_FOUND AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/nfd/CMakeLists.txt)
		set(NFD_PORTAL ON CACHE BOOL "" FORCE)
		set(NFD_WAYLAND OFF CACHE BOOL "" FORCE)
		set(NFD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
		set(NFD_INSTALL OFF CACHE BOOL "" FORCE)
		add_subdirectory(thirdparty/nfd EXCLUDE_FROM_ALL)
		target_link_libraries(editor_window PRIVATE nfd Threads::Threads)
		target_compile_definitions(editor_window PRIVATE EDITOR_BROWSE=1)
	else()
		message(STATUS "the editor's file dialogs skipped: needs D-Bus (dbus-1) or Windows")
	endif()
endif()

# scgui, the player: the machine live, its editor in the window
if(SCEMU_BUILD_TOOLS AND TARGET editor_window AND TARGET portaudio)
	add_executable(scgui src/scgui/scgui.c src/scgui/routes.c src/scgui/midi_io.c src/scgui/playlist.c src/scgui/audio.c
	               src/scgui/song.c src/scgui/brush.c src/scgui/convert.c)
	target_link_libraries(scgui PRIVATE scemu_host editor_window scemu_rcm portaudio portmidi)
	target_include_directories(scgui PRIVATE thirdparty/portmidi/porttime)
	if(NOT MSVC)
		target_compile_options(scgui PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
endif()

# scemu.clap, the plugin: one instrument per model, scgui's machine and editor
if(SCEMU_BUILD_PLUGIN AND TARGET editor_window AND TARGET scemu_host)
	add_library(scemu_clap MODULE src/plugin/clap.c)
	set_target_properties(scemu_clap PROPERTIES OUTPUT_NAME scemu PREFIX "" SUFFIX ".clap"
		C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
	target_include_directories(scemu_clap PRIVATE thirdparty/clap/include)
	target_link_libraries(scemu_clap PRIVATE scemu_host editor_window)
	if(NOT MSVC)
		target_compile_options(scemu_clap PRIVATE -Wall -Wextra -Wno-unused-parameter)
		target_link_options(scemu_clap PRIVATE -static-libstdc++ -static-libgcc)
	endif()
	if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # only clap_entry leaves the shared object
		target_link_options(scemu_clap PRIVATE -Wl,--exclude-libs,ALL -Wl,--no-undefined
			-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/clap_exports.map)
	endif()
endif()

# the editor's ABOUT page: the build's version, and the licences of what the binaries have built in
if(TARGET editor_host)
	set(B ${CMAKE_CURRENT_BINARY_DIR})
	set(T ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty)
	add_custom_target(about_version
		COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR} -DOUTPUT=${B}/about_version.txt
		        -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/version.cmake
		BYPRODUCTS ${B}/about_version.txt)
	set(ABOUT_FILES about/version.txt=${B}/about_version.txt about/scemu.txt=${CMAKE_CURRENT_SOURCE_DIR}/LICENSE
		about/sljit.txt=${T}/sljit/LICENSE about/quickjs.txt=${T}/quickjs/LICENSE about/rcm2smf.txt=${T}/rcm2smf/LICENSE
		about/quickdom.txt=${QUICKDOM_DIR}/LICENSE about/nanovg.txt=${QUICKDOM_DIR}/thirdparty/nanovg/LICENSE.txt
		about/noto.txt=${QUICKDOM_DIR}/fonts/OFL.txt about/dejavu.txt=${QUICKDOM_DIR}/fonts/DEJAVU_LICENSE
		about/stb.txt=${B}/about_stb.txt)
	# stb's licence, from the end of the header quickdom builds in
	file(READ ${QUICKDOM_DIR}/thirdparty/stb/stb_truetype.h stb)
	string(FIND "${stb}" "This software is available under 2 licenses" at REVERSE)
	string(SUBSTRING "${stb}" ${at} -1 stb)
	string(REGEX REPLACE "[\r\n-]*[*]/[ \t\r\n]*$" "\n" stb "${stb}")
	file(WRITE ${B}/about_stb.txt.tmp "${stb}")
	file(COPY_FILE ${B}/about_stb.txt.tmp ${B}/about_stb.txt ONLY_IF_DIFFERENT)
	foreach(lib pugl:pugl/COPYING nfd:nfd/LICENSE samplerate:libsamplerate/COPYING portaudio:portaudio/LICENSE.txt
	            portmidi:portmidi/license.txt synthfs:synthfs/LICENSE miniz:miniz/LICENSE scemu_clap:clap/LICENSE)
		string(REPLACE ":" ";" lib ${lib})
		list(GET lib 0 target)
		list(GET lib 1 file)
		if(TARGET ${target})
			string(REGEX REPLACE "/.*" "" name ${file})
			list(APPEND ABOUT_FILES about/${name}.txt=${T}/${file})
		endif()
	endforeach()
	string(REPLACE ";" "," ABOUT_FILE_LIST "${ABOUT_FILES}")
	string(REGEX REPLACE "(^|,)[^=,]+=" "\\1" ABOUT_FILE_PATHS "${ABOUT_FILE_LIST}")
	string(REPLACE "," ";" ABOUT_FILE_PATHS "${ABOUT_FILE_PATHS}")
	add_custom_command(OUTPUT ${B}/about_bundle.c
		COMMAND ${CMAKE_COMMAND} -DBASE=/ "-DFILES=${ABOUT_FILE_LIST}" -DNAME=about_bundle
		        -DOUTPUT=${B}/about_bundle.c -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
		DEPENDS ${ABOUT_FILE_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
		COMMENT "the ABOUT page's files")
	target_sources(editor_host PRIVATE ${B}/about_bundle.c)
	add_dependencies(editor_host about_version)
endif()
