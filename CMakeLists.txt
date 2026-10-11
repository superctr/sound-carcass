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
set(VST2_SDK "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/vstsdk2.4" CACHE PATH
	"The reader's own VST 2.4 SDK; without pluginterfaces/vst2.x/aeffectx.h in it the VST2 plugins are not built")

# ---------------------------------------------------------------------------
# sljit, built from the submodule as a static library

add_library(sljit STATIC thirdparty/sljit/sljit_src/sljitLir.c)
target_include_directories(sljit PUBLIC thirdparty/sljit/sljit_src)
target_compile_definitions(sljit PUBLIC SLJIT_CONFIG_AUTO=1)
if(SCEMU_EXTERNAL_EXEC_ALLOCATOR)
	target_compile_definitions(sljit PUBLIC SLJIT_EXECUTABLE_ALLOCATOR=0)
endif()
if(NOT MSVC)
	target_compile_options(sljit PRIVATE -w)
endif()

# ---------------------------------------------------------------------------
# the library

add_library(scemu STATIC
	src/scemu.c
	src/cpu/h8500.c
	src/cpu/sh2.c
	src/cpu/sh2_jit.c
	src/dsp/xp.c
	src/dsp/gp.c
	src/dsp/lsp.c
	src/board/sc88.c
	src/board/sc8850.c
	src/board/sc8820.c
	src/periph/uipc.c
	src/board/sc55.c
	src/board/sc55mk2.c
	src/periph/i8251.c
	src/state.c
	src/midi_queue.c
	src/board/sub_hle.c
	src/board/sub55_hle.c
	src/periph/lcd.c
	src/periph/glcd.c
	src/periph/flash.c
	src/board/wave_rom.c
	src/jit.c
	src/midi_map.c
)
if(SCEMU_H8500_JIT)
	target_sources(scemu PRIVATE src/cpu/h8500_jit.c)
	target_compile_definitions(scemu PUBLIC SCEMU_H8500_JIT=1)
endif()
target_include_directories(scemu PUBLIC src)
target_link_libraries(scemu PRIVATE sljit)
if(NOT MSVC)
	target_link_libraries(scemu PUBLIC m)
endif()
if(NOT MSVC)
	target_compile_options(scemu PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-unused-function)
endif()

# ---------------------------------------------------------------------------
# the players' settings file, its reader lexed by re2c

find_program(RE2C re2c)
if(RE2C)
	add_custom_command(OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/play/config.c
		COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/play
		COMMAND ${RE2C} -W --no-generation-date
		        -o ${CMAKE_CURRENT_BINARY_DIR}/play/config.c
		        ${CMAKE_CURRENT_SOURCE_DIR}/src/play/config.re
		DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/play/config.re
		COMMENT "re2c src/play/config.re")
	add_library(scemu_config STATIC ${CMAKE_CURRENT_BINARY_DIR}/play/config.c)
	target_include_directories(scemu_config PUBLIC src/play)
	if(NOT MSVC)
		target_compile_options(scemu_config PRIVATE -Wall -Wextra)
	endif()
else()
	message(STATUS "the settings file skipped: needs re2c")
endif()

# ---------------------------------------------------------------------------
# tools

if(SCEMU_BUILD_TOOLS)
	add_executable(scemu-cli src/cli/scemu_cli.c)
	target_link_libraries(scemu-cli PRIVATE scemu)
endif()

# ---------------------------------------------------------------------------
# the front panel compositor (needs zlib for the baked artwork's PNGs); no window of its own
find_package(ZLIB QUIET)
if(ZLIB_FOUND)
	set(PANEL_EMBEDS)
	set(PANEL_ART)
	foreach(model sc88pro sc88 sc88vl sc55mk2 sc55)
		foreach(pitch 4 8)
			list(APPEND PANEL_ART panel_${model}_base_p${pitch} panel_${model}_atlas_p${pitch})
		endforeach()
	endforeach()
	foreach(pitch 3 6)   # the SC-8850's glass is a 160 x 64 dot panel, so its own pitches
		list(APPEND PANEL_ART panel_sc8850_base_p${pitch} panel_sc8850_atlas_p${pitch})
	endforeach()
	foreach(pitch 7 14)  # the SC-8820 has no glass; its pitch is pixels per millimetre
		list(APPEND PANEL_ART panel_sc8820_base_p${pitch} panel_sc8820_atlas_p${pitch})
	endforeach()
	foreach(pitch 8 16)  # the SB-55, the player under the module: scaled to the module's window, so baked wider
		list(APPEND PANEL_ART panel_sb55_base_p${pitch} panel_sb55_atlas_p${pitch})
	endforeach()
	foreach(art ${PANEL_ART})
		set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/${art}.png)
		set(dst ${CMAKE_CURRENT_BINARY_DIR}/gui/${art}_png.c)
		add_custom_command(OUTPUT ${dst}
			COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/gui
			COMMAND ${CMAKE_COMMAND} -DINPUT=${src} -DOUTPUT=${dst} -DSYMBOL=${art}_png
			        -P ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/embed.cmake
			DEPENDS ${src} ${CMAKE_CURRENT_SOURCE_DIR}/src/gui/embed.cmake
			COMMENT "embedding ${art}.png")
		list(APPEND PANEL_EMBEDS ${dst})
	endforeach()
	add_library(scemu_gui STATIC src/gui/panel.c src/gui/png.c src/gui/lcd_font.c src/gui/combos.c src/gui/controls.c src/gui/text.c src/gui/menu.c
		src/gui/brush.c ${PANEL_EMBEDS})
	target_include_directories(scemu_gui PUBLIC src/gui)
	target_link_libraries(scemu_gui PUBLIC scemu PRIVATE ZLIB::ZLIB)
	if(NOT MSVC)
		target_compile_options(scemu_gui PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
else()
	message(STATUS "gui skipped: needs zlib")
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
	set(CMAKE_POLICY_VERSION_MINIMUM 3.5)   # libsamplerate asks for 3.1
	add_subdirectory(thirdparty/libsamplerate EXCLUDE_FROM_ALL)
	unset(CMAKE_POLICY_VERSION_MINIMUM)
	set_target_properties(portaudio portmidi PROPERTIES C_EXTENSIONS ON)
	if(NOT MSVC)
		target_compile_options(portaudio PRIVATE -w)
		target_compile_options(portmidi PRIVATE -w)
		target_compile_options(samplerate PRIVATE -w)
	endif()
endif()

# what the players and the plugin share around the library: the ROM sets, the
# boot cache and settings memory, a unit short of a clock, MIDI files, the
# resampler (zlib reads ROM zips)
if(ZLIB_FOUND)
	add_library(scemu_play STATIC src/play/roms.c src/play/session.c src/play/unit.c src/play/smf.c src/play/sjis.c src/play/resample.c)
	target_include_directories(scemu_play PUBLIC src/play)
	target_link_libraries(scemu_play PUBLIC scemu ZLIB::ZLIB samplerate)
	if(NOT MSVC)
		target_compile_options(scemu_play PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
endif()

# the CLAP plugin: one instrument per model, in a shared object the host loads
if(SCEMU_BUILD_PLUGIN AND TARGET scemu_play AND TARGET scemu_gui)
	# PUGL, from the submodule: the plugin's window, drawn with OpenGL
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
		target_compile_definitions(pugl PUBLIC PUGL_STATIC PRIVATE PUGL_INTERNAL USE_XRANDR=0 USE_XCURSOR=0)
		if(NOT WIN32)
			target_compile_definitions(pugl PRIVATE _POSIX_C_SOURCE=200809L)
		endif()
		target_link_libraries(pugl PUBLIC ${PUGL_LIBS} OpenGL::GL)
		if(NOT MSVC)
			target_compile_options(pugl PRIVATE -w)
		endif()
		add_library(scemu_clap MODULE src/plugin/scemu_clap.c src/plugin/window.c)
		set_target_properties(scemu_clap PROPERTIES OUTPUT_NAME scemu PREFIX "" SUFFIX ".clap"
			C_VISIBILITY_PRESET hidden)
		target_include_directories(scemu_clap PRIVATE thirdparty/clap/include)
		target_link_libraries(scemu_clap PRIVATE scemu_play scemu_gui scemu pugl pthread)
		if(TARGET scemu_config)   # ROM path and overrides from scgui's settings file
			target_link_libraries(scemu_clap PRIVATE scemu_config)
			target_compile_definitions(scemu_clap PRIVATE SCEMU_HAVE_CONFIG)
		endif()
		if(NOT MSVC)
			target_compile_options(scemu_clap PRIVATE -Wall -Wextra -Wno-unused-parameter)
		endif()
		if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # only clap_entry leaves the shared object
			target_link_options(scemu_clap PRIVATE -Wl,--exclude-libs,ALL)
		endif()

		# the VST2 plugin: one binary for every model, the CLAP plugin inside; built only where the reader's own
		# SDK is (its headers are never part of this tree)
		if(EXISTS "${VST2_SDK}/pluginterfaces/vst2.x/aeffectx.h")
			add_library(scemu_clap_core OBJECT src/plugin/scemu_clap.c src/plugin/window.c)
			set_target_properties(scemu_clap_core PROPERTIES C_VISIBILITY_PRESET hidden)
			target_include_directories(scemu_clap_core PRIVATE thirdparty/clap/include)
			target_link_libraries(scemu_clap_core PRIVATE scemu_play scemu_gui scemu pugl)
			if(TARGET scemu_config)
				target_link_libraries(scemu_clap_core PRIVATE scemu_config)
				target_compile_definitions(scemu_clap_core PRIVATE SCEMU_HAVE_CONFIG)
			endif()
			if(NOT MSVC)
				target_compile_options(scemu_clap_core PRIVATE -Wall -Wextra -Wno-unused-parameter)
			endif()
			add_library(scemu_vst2 MODULE src/plugin/scemu_vst2.cpp $<TARGET_OBJECTS:scemu_clap_core>)
			set_target_properties(scemu_vst2 PROPERTIES OUTPUT_NAME scemu PREFIX "")
			if(WIN32)
				set_target_properties(scemu_vst2 PROPERTIES SUFFIX ".dll")
				target_sources(scemu_vst2 PRIVATE src/plugin/vst2_exports.def)
			else()
				set_target_properties(scemu_vst2 PROPERTIES SUFFIX ".so")
			endif()
			target_include_directories(scemu_vst2 PRIVATE thirdparty/clap/include "${VST2_SDK}/pluginterfaces/vst2.x")
			if(NOT WIN32)   # the SDK spells its calling convention __cdecl
				target_compile_definitions(scemu_vst2 PRIVATE __cdecl=)
			endif()
			target_link_libraries(scemu_vst2 PRIVATE scemu_play scemu_gui scemu pugl pthread)
			if(TARGET scemu_config)
				target_link_libraries(scemu_vst2 PRIVATE scemu_config)
			endif()
			if(NOT MSVC)
				target_compile_options(scemu_vst2 PRIVATE -Wall -Wextra -Wno-unused-parameter)
			endif()
			if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # only VSTPluginMain leaves the shared object
				target_link_options(scemu_vst2 PRIVATE -Wl,--exclude-libs,ALL
					-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/plugin/vst2_exports.map)
			endif()
			# the host test: the VST2 against the CLAP plugin; ROM sets and the SDK are the reader's
			if(NOT WIN32)
				add_executable(scemu_vst2_test src/plugin/vst2_host_test.cpp)
				target_include_directories(scemu_vst2_test PRIVATE thirdparty/clap/include "${VST2_SDK}/pluginterfaces/vst2.x")
				target_compile_definitions(scemu_vst2_test PRIVATE __cdecl=)
				target_compile_definitions(scemu_vst2_test PRIVATE
					SCEMU_TEST_VST2="$<TARGET_FILE:scemu_vst2>"
					SCEMU_TEST_CLAP="$<TARGET_FILE:scemu_clap>")
				target_link_libraries(scemu_vst2_test PRIVATE scemu_play scemu ${CMAKE_DL_LIBS} pthread)
				add_dependencies(scemu_vst2_test scemu_vst2 scemu_clap)
				enable_testing()
				add_test(NAME vst2_host COMMAND scemu_vst2_test)
			endif()
		else()
			message(STATUS "the VST2 plugin skipped: no VST 2.4 SDK at ${VST2_SDK} (set VST2_SDK)")
		endif()
	else()
		message(STATUS "the plugin skipped: needs OpenGL and X11")
	endif()
elseif(SCEMU_BUILD_PLUGIN)
	message(STATUS "the plugin skipped: needs zlib")
endif()

# scgui, the desktop player: the panel in a GTK 4 window, PortAudio and PortMidi for the outside world
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
	pkg_check_modules(GTK4 QUIET IMPORTED_TARGET gtk4)
endif()
if(SCEMU_BUILD_TOOLS AND TARGET scemu_gui AND TARGET scemu_config AND GTK4_FOUND)
	add_executable(scgui src/app/scgui.c src/app/machine.c src/app/midi_io.c src/play/audio.c)
	add_custom_target(git_version
		COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
		        -DOUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/app/git_version.h
		        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GitVersion.cmake
		BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/app/git_version.h
		COMMENT "the build's git version")
	add_dependencies(scgui git_version)
	target_include_directories(scgui PRIVATE src/play ${CMAKE_CURRENT_BINARY_DIR}/app)
	target_link_libraries(scgui PRIVATE scemu_gui scemu_play scemu scemu_config ZLIB::ZLIB PkgConfig::GTK4 portaudio
		portmidi samplerate pthread)
	if(NOT MSVC)
		target_compile_options(scgui PRIVATE -Wall -Wextra -Wno-unused-parameter)
	endif()
elseif(SCEMU_BUILD_TOOLS)
	message(STATUS "scgui skipped: needs GTK 4, zlib and re2c")
endif()

# scplay, the terminal player (PortAudio for audio, zlib to read ROM zips)

if(SCEMU_BUILD_TOOLS)
	find_package(ZLIB QUIET)
	if(ZLIB_FOUND)
		add_executable(scplay src/play/scplay.c src/play/tui.c src/play/audio.c)
		target_link_libraries(scplay PRIVATE scemu_play scemu ZLIB::ZLIB portaudio samplerate)
		if(NOT MSVC)
			target_compile_options(scplay PRIVATE -Wall -Wextra -Wno-unused-parameter)
		endif()
	else()
		message(STATUS "scplay skipped: needs zlib")
	endif()
endif()
