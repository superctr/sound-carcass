cmake_minimum_required(VERSION 3.16)
project(scemu C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# the library's C++ throws nothing and asks no type at run time
function(scemu_library_options target)
	if(MSVC)
		target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/GR->)
	else()
		target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
	endif()
endfunction()
# C++ warns of every member a designated initializer leaves out, which C does not; the C kept them out on purpose.
# Listed after -Wextra in each target (CMake drops a repeated option, and -Wextra would turn it back on); Clang spells more
set(SCEMU_WARN_OFF "")
if(NOT MSVC)
	set(SCEMU_WARN_OFF $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-field-initializers>)
	if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
		list(APPEND SCEMU_WARN_OFF $<$<COMPILE_LANGUAGE:CXX>:-Wno-missing-designated-field-initializers> $<$<COMPILE_LANGUAGE:CXX>:-Wno-unused-const-variable>)
	endif()
endif()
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
	src/cpu/h8500.cpp
	src/cpu/i80c196kb.cpp
	src/cpu/h16.cpp
	src/cpu/h16_io.cpp
	src/cpu/sh2.cpp
	src/cpu/sh7042.cpp
	src/cpu/sh7034.cpp
	src/cpu/sh7709.cpp
	src/cpu/sh2_jit.cpp
	src/cpu/necv.cpp
	src/cpu/v50.cpp
	src/cpu/v25.cpp
	src/dsp/xp.cpp
	src/dsp/xv.cpp
	src/dsp/xv_drc.cpp
	src/dsp/gp.cpp
	src/dsp/lsp.cpp
	src/dsp/csp.cpp
	src/dsp/mr.cpp
	src/dsp/meq.cpp
	src/dsp/mix.cpp
	src/dsp/sp.cpp
	src/dsp/tvf.cpp
	src/dsp/ep.cpp
	src/dsp/korg_tg.cpp
	src/dsp/korg_vdf.cpp
	src/dsp/korg_mde.cpp
	src/dsp/korg_tg88.cpp
	src/dsp/korg_ws89.cpp
	src/dsp/korg_df88.cpp
	src/analog/analog.cpp
	src/analog/jd990_out.cpp
	src/analog/jv880_out.cpp
	src/analog/sc55_out.cpp
	src/analog/jd800_out.cpp
	src/analog/xv_out.cpp
	src/analog/jv1080_out.cpp
	src/analog/sc88_out.cpp
	src/analog/s770_out.cpp
	src/analog/s7_in.cpp
	src/analog/korg_out.cpp
	src/periph/uipc.cpp
	src/periph/sc88_hle.cpp
	src/periph/sc55_hle.cpp
	src/periph/jd990_hle.cpp
	src/periph/usb_midi.cpp
	src/periph/i8251.cpp
	src/periph/lcd.cpp
	src/periph/korg_ws_ksp_hle.cpp
	src/periph/i8255.cpp
	src/periph/glcd.cpp
	src/periph/flash.cpp
	src/periph/m66273.cpp
	src/periph/fdc37c78.cpp
	src/periph/i2c_eeprom.cpp
	src/periph/sed1335.cpp
	src/periph/t6963c.cpp
	src/periph/rf5c16.cpp
	src/periph/msx_mouse.cpp
	src/periph/rc100_hle.cpp
	src/periph/st7565.cpp
	src/periph/t6a04.cpp
	src/periph/esp53c9x.cpp
	src/periph/smartmedia.cpp
	src/periph/scsi.cpp
	src/periph/scsi_disks.cpp
	src/periph/upd765.cpp
	src/periph/m66291.cpp
	src/periph/usb_host.cpp
	src/periph/ee93c46.cpp
	src/periph/mb89352.cpp
	src/periph/cs8427.cpp
	src/periph/korg_mute.cpp
	src/periph/korg_ksp_hle.cpp
	src/core/state.cpp
	src/core/midi_queue.cpp
	src/core/jit.cpp
	src/core/bus.cpp
)
if(SCEMU_H8500_JIT)
	target_sources(scemu_core PRIVATE src/cpu/h8500_jit.cpp)
	target_compile_definitions(scemu_core PUBLIC SCEMU_H8500_JIT=1)
endif()
target_compile_definitions(scemu_core PRIVATE SCEMU_SP_ONE_SHOT_MUTE=$<BOOL:${SCEMU_SP_ONE_SHOT_MUTE}>)
target_include_directories(scemu_core PUBLIC src)
target_compile_definitions(scemu_core PUBLIC SCEMU_CPP=1)
scemu_library_options(scemu_core)
target_link_libraries(scemu_core PRIVATE sljit)
if(NOT MSVC)
	target_link_libraries(scemu_core PUBLIC m)
	target_compile_options(scemu_core PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter -Wno-unused-function)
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

# the library: every machine's board on the shared CPUs, chips and peripherals
# the waveshaper's table for the 01R/W, built in until its ROM is dumped
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/ws89_bundle.cpp
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/src/board -DFILES=w01r_ws89.bin -DNAME=ws89_bundle -DNAMESPACE=scemu::board
	        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/ws89_bundle.cpp -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/board/w01r_ws89.bin ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	VERBATIM)
# the Korgs' new memory cards, as each unit's own format of a card leaves it on a blank memory
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/card_bundle.cpp
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/src/board
	        "-DFILES=m1r=${CMAKE_CURRENT_SOURCE_DIR}/src/board/m1r_card.bin,01rw=${CMAKE_CURRENT_SOURCE_DIR}/src/board/w01r_card.bin"
	        -DNAME=card_bundle -DNAMESPACE=scemu::board -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/card_bundle.cpp -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/board/m1r_card.bin ${CMAKE_CURRENT_SOURCE_DIR}/src/board/w01r_card.bin ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	VERBATIM)
add_library(scemu STATIC src/scemu/scemu.cpp src/scemu/midi_map.cpp src/scemu/modes.cpp src/board/models.cpp src/periph/wave_rom.cpp src/periph/tc160g22af.cpp
	src/board/sc88.cpp
	src/board/sc8850.cpp
	src/board/sc8820.cpp
	src/board/sc55.cpp
	src/board/sc55mk2.cpp
	src/board/xv3080.cpp
	src/board/jv1080.cpp
	src/board/jv2080.cpp
	src/board/xv5080.cpp
	src/board/jv880.cpp
	src/board/jd990.cpp
	src/board/sd80.cpp
	src/board/sd90.cpp
	src/periph/s7_ga.cpp
	src/periph/s7_ext.cpp
	src/board/sp700.cpp
	src/board/s760.cpp
	src/board/s770.cpp
	src/board/fantom.cpp
	src/board/m1r.cpp
	src/board/w01r.cpp
	src/board/w03r.cpp
	src/board/wsad.cpp
	src/board/wssr.cpp
	${CMAKE_CURRENT_BINARY_DIR}/ws89_bundle.cpp
	${CMAKE_CURRENT_BINARY_DIR}/card_bundle.cpp
)
target_include_directories(scemu PUBLIC src)
scemu_library_options(scemu)
target_link_libraries(scemu PUBLIC scemu_core)
target_link_libraries(scemu PRIVATE sljit)
if(NOT MSVC)
	target_compile_options(scemu PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter -Wno-unused-function)
endif()

# the XV editor's JavaScript (src/editor) in QuickJS-ng, its modules and maps built in
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(thirdparty/quickjs EXCLUDE_FROM_ALL)
# the editor's files, listed by hand (src/editor/files.cmake): its own, then the address maps synthfs keeps
# (thirdparty/synthfs/maps) under the editor's maps/
set(EDITOR_SYNTHFS_MAPS ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/synthfs/maps)
if(NOT EXISTS ${EDITOR_SYNTHFS_MAPS})
	message(FATAL_ERROR "thirdparty/synthfs/maps is missing: git submodule update --init")
endif()
include(src/editor/files.cmake)
set(EDITOR_OWN "")
set(EDITOR_SYNTHFS "")
foreach(f ${EDITOR_FILES})
	if(f MATCHES "^([^=]+)=(.+)$")
		list(APPEND EDITOR_SYNTHFS ${f})
	else()
		list(APPEND EDITOR_OWN ${f})
	endif()
endforeach()
list(SORT EDITOR_OWN)
list(SORT EDITOR_SYNTHFS)
set(EDITOR_FILES "")
set(EDITOR_FILE_PATHS "")
foreach(f ${EDITOR_OWN})
	if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/${f})
		message(FATAL_ERROR "src/editor/files.cmake lists ${f}, which is not there")
	endif()
	list(APPEND EDITOR_FILES ${f})
	list(APPEND EDITOR_FILE_PATHS ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/${f})
endforeach()
foreach(f ${EDITOR_SYNTHFS})
	string(REGEX MATCH "^([^=]+)=(.+)$" _ "${f}")
	set(name ${CMAKE_MATCH_1})
	set(path ${CMAKE_MATCH_2})
	if(NOT EXISTS ${path})
		message(FATAL_ERROR "src/editor/files.cmake lists ${path}, which is not there")
	endif()
	if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/${name})
		message(FATAL_ERROR "${name} is in src/editor and in thirdparty/synthfs/maps")
	endif()
	list(APPEND EDITOR_FILES ${f})
	list(APPEND EDITOR_FILE_PATHS ${path})
endforeach()
string(REPLACE ";" "," EDITOR_FILE_LIST "${EDITOR_FILES}")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.cpp
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/src/editor "-DFILES=${EDITOR_FILE_LIST}"
	        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.cpp -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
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
add_library(editor_host STATIC src/editor/host.cpp ${CMAKE_CURRENT_BINARY_DIR}/editor_bundle.cpp)
target_include_directories(editor_host PUBLIC src)
scemu_library_options(editor_host)
target_link_libraries(editor_host PUBLIC quickdom PRIVATE qjs m)


# Standard MIDI Files, and the text in their names
add_library(scemu_smf STATIC src/smf/smf.cpp src/smf/sjis.cpp)
target_include_directories(scemu_smf PUBLIC src)
scemu_library_options(scemu_smf)
if(NOT MSVC)
	target_compile_options(scemu_smf PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
endif()

# Recomposer songs made Standard MIDI Files: rcm2smf (the submodule's converter) in QuickJS-ng
set(RCM_FILES rcm_converter.js rcm_ctrl_converter.js)
list(TRANSFORM RCM_FILES PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rcm2smf/ OUTPUT_VARIABLE RCM_FILE_PATHS)
string(REPLACE ";" "," RCM_FILE_LIST "${RCM_FILES}")
add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.cpp
	COMMAND ${CMAKE_COMMAND} -DBASE=${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/rcm2smf "-DFILES=${RCM_FILE_LIST}" -DNAME=rcm_bundle -DNAMESPACE=scemu::smf
	        -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.cpp -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	DEPENDS ${RCM_FILE_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
	COMMENT "rcm2smf's modules")
add_library(scemu_rcm STATIC src/smf/rcm.cpp ${CMAKE_CURRENT_BINARY_DIR}/rcm_bundle.cpp)
scemu_library_options(scemu_rcm)
target_link_libraries(scemu_rcm PUBLIC scemu_smf PRIVATE qjs)
if(NOT MSVC)
	target_compile_options(scemu_rcm PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
endif()

# ---------------------------------------------------------------------------
# zlib, for the ROM zips and the plugin's state
# on Windows always miniz's, from thirdparty/miniz: a system's zlib there is a DLL beside the programs
if(NOT WIN32)
	find_package(ZLIB QUIET)
endif()
# and where the system has none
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
# settings and machine; then the renderer, the player (the machine live, its editor in the window) and the plugin
# (one instrument per model, the player's machine and editor).  Each product has its own of all four.
if(TARGET quickdom_pugl)
	# the editor in a window of its own: quickdom's PUGL view
	add_library(editor_window STATIC src/editor/window.cpp)
	target_include_directories(editor_window PUBLIC src)
	scemu_library_options(editor_window)
	target_link_libraries(editor_window PUBLIC editor_host quickdom_pugl m)
	if(NOT MSVC)
		target_compile_options(editor_window PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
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

function(scemu_front_ends lib gui)
	if(NOT TARGET samplerate)
		return()
	endif()
	add_library(${lib}_host STATIC src/host/roms.cpp src/host/keys.cpp src/host/build.cpp src/host/volume.cpp src/host/regions.cpp src/host/digital.cpp src/host/input_knobs.cpp src/host/resample.cpp
		src/host/files.cpp src/host/glass.cpp src/host/lcd_font.cpp src/host/combos.cpp src/host/conf.cpp src/host/machine.cpp
		src/host/states.cpp src/host/auxmix.cpp src/host/drive_sound.cpp src/host/library.cpp src/host/media.cpp src/host/contents.cpp src/host/usb_disk.cpp src/host/remote_mode.cpp src/host/xv_remote.cpp src/host/storage.cpp)
	target_include_directories(${lib}_host PUBLIC src)
	scemu_library_options(${lib}_host)
	target_link_libraries(${lib}_host PUBLIC ${lib} scemu_smf ZLIB::ZLIB samplerate)
	target_link_libraries(${lib}_host PUBLIC synthfs)
	find_package(Threads REQUIRED)
	target_link_libraries(${lib}_host PUBLIC Threads::Threads)
	if(WIN32)
		target_link_libraries(${lib}_host PUBLIC shell32)
	endif()
	if(NOT MSVC)
		target_compile_options(${lib}_host PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
	endif()

	if(SCEMU_BUILD_TOOLS)
		add_executable(${lib}-cli src/cli/cli.cpp src/cli/run.cpp)
		target_link_libraries(${lib}-cli PRIVATE ${lib}_host editor_host scemu_rcm)
	endif()

	if(SCEMU_BUILD_TOOLS AND TARGET editor_window AND TARGET portaudio)
		add_executable(${gui} src/scgui/scgui.cpp src/scgui/routes.cpp src/scgui/midi_io.cpp src/scgui/playlist.cpp src/scgui/audio.cpp
		               src/scgui/song.cpp src/scgui/brush.cpp src/scgui/convert.cpp src/scgui/control.cpp)
		target_link_libraries(${gui} PRIVATE ${lib}_host editor_window scemu_rcm portaudio portmidi)
		target_include_directories(${gui} PRIVATE thirdparty/portmidi/porttime)
		if(NOT MSVC)
			target_compile_options(${gui} PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
		endif()
	endif()

	if(SCEMU_BUILD_PLUGIN AND TARGET editor_window)
		add_library(${lib}_clap MODULE src/plugin/clap.cpp)
		set_target_properties(${lib}_clap PROPERTIES OUTPUT_NAME ${lib} PREFIX "" SUFFIX ".clap"
			C_VISIBILITY_PRESET hidden CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
		target_include_directories(${lib}_clap PRIVATE thirdparty/clap/include)
		target_link_libraries(${lib}_clap PRIVATE ${lib}_host editor_window)
		if(NOT MSVC)
			target_compile_options(${lib}_clap PRIVATE -Wall -Wextra ${SCEMU_WARN_OFF} -Wno-unused-parameter)
			target_link_options(${lib}_clap PRIVATE -static-libstdc++ -static-libgcc)
		endif()
		if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # only clap_entry leaves the shared object
			target_link_options(${lib}_clap PRIVATE -Wl,--exclude-libs,ALL -Wl,--no-undefined
				-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/clap_exports.map)
		endif()
	endif()
endfunction()
scemu_front_ends(scemu scgui)

# what a Sound Canvas calls its sounds, for the editor's name files (docs/editor/web/make_names.py)
if(SCEMU_BUILD_TOOLS AND TARGET scemu_host)
	add_executable(scemu-names src/cli/names.cpp)
	target_link_libraries(scemu-names PRIVATE scemu_host)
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
	add_custom_command(OUTPUT ${B}/about_bundle.cpp
		COMMAND ${CMAKE_COMMAND} -DBASE=/ "-DFILES=${ABOUT_FILE_LIST}" -DNAME=about_bundle
		        -DOUTPUT=${B}/about_bundle.cpp -P ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
		DEPENDS ${ABOUT_FILE_PATHS} ${CMAKE_CURRENT_SOURCE_DIR}/src/editor/bundle.cmake
		COMMENT "the ABOUT page's files")
	target_sources(editor_host PRIVATE ${B}/about_bundle.cpp)
	add_dependencies(editor_host about_version)
endif()
