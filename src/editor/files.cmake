# The editor's files built into the binary (bundle.cmake), each listed by hand: a file not listed here is not built
# in, whatever lies under src/editor.  tools/editor_files.py reports a file present but not listed, or listed but
# missing.
#
# A file under src/editor by its path; one of synthfs's address maps (thirdparty/synthfs/maps) as the name it is
# served at, maps/NAME=${EDITOR_SYNTHFS_MAPS}/NAME.  Shared files first, then a block a family (#): its directory,
# js/families/<family>/, and the files its models share; then a block a model (##): its directory, js/machines/<model>/,
# and its data by its model id.  Taking a model out is taking out its block and its line in js/machines/index.js.

set(EDITOR_FILES
	# shared: the shell, the kits and every module more than one family uses; the tables more than one family reads
	editor.css
	js/app.js
	js/banks.js
	js/brush.js
	js/buffers.js
	js/carry.js
	js/cdplayer.js
	js/channels.js
	js/context.js
	js/control.js
	js/controls.js
	js/direct.js
	js/dom.js
	js/draw.js
	js/dumps.js
	js/envpoints.js
	js/frame.js
	js/fx_diagrams.js
	js/fx_parts.js
	js/fx_sc.js
	js/fx_synth.js
	js/fxpage.js
	js/gm.js
	js/gs.js
	js/head.js
	js/heard.js
	js/headless.js
	js/hostframe.js
	js/icons.js
	js/keys.js
	js/keyruns.js
	js/libfiles.js
	js/library.js
	js/machine.js
	js/machine_kit.js
	js/machines/index.js
	js/map.js
	js/media.js
	js/midi.js
	js/monitor.js
	js/native.js
	js/pageboxes.js
	js/pagekit.js
	js/pageshots.js
	js/pagetrees.js
	js/palette.js
	js/panel.js
	js/panelmode.js
	js/parts.js
	js/platform.js
	js/playlist.js
	js/ports.js
	js/records.js
	js/reach.js
	js/reload.js
	js/rowpick.js
	js/scripting.js
	js/shell.js
	js/software.js
	js/songs.js
	js/soundbrowser.js
	js/soundpages.js
	js/storage.js
	js/store.js
	js/stripkit.js
	js/strips.js
	js/system.js
	js/syx.js
	js/tables.js
	js/theme.js
	js/tonekit.js
	js/toneblocks.js
	js/tonepage.js
	js/tree.js
	js/typebrowser.js
	js/ui.js
	js/unit.js
	js/view.js
	js/wavepic.js
	js/wavepage.js
	js/wavesrc.js
	js/web.js
	js/words.js
	js/write.js
	maps/gs.json
	maps/mfx_controls.json
	# the Sound Brush (brush.js)
	panel/sb55.json
	panel/sb55.png
	panel/sb55_atlas.png
	panel/sb55_pressed.png

	# the Sound Canvases
	js/families/sc/base.js
	js/families/sc/family.js
	js/families/sc/pages.js
	js/families/sc/library.js
	maps/sc_efx.json
	## sc55: the SC-55
	js/machines/sc55/machine.js
	maps/names/sc55.json
	maps/sc55.json
	panel/sc55.json
	panel/sc55.png
	panel/sc55_atlas.png
	panel/sc55_pressed.png
	## sc55mk2: the SC-55mkII
	js/machines/sc55mk2/machine.js
	maps/names/sc55mk2.json
	maps/sc55mk2.json
	panel/sc55mk2.json
	panel/sc55mk2.png
	panel/sc55mk2_atlas.png
	panel/sc55mk2_pressed.png
	## sc88: the SC-88
	js/machines/sc88/machine.js
	maps/names/sc88.json
	maps/sc88.json
	panel/sc88.json
	panel/sc88.png
	panel/sc88_atlas.png
	panel/sc88_pressed.png
	## sc88vl: the SC-88VL (the SC-88's map)
	js/machines/sc88vl/machine.js
	maps/names/sc88vl.json
	panel/sc88vl.json
	panel/sc88vl.png
	panel/sc88vl_atlas.png
	panel/sc88vl_pressed.png
	## sc88pro: the SC-88Pro
	js/machines/sc88pro/machine.js
	maps/names/sc88pro.json
	maps/sc88pro.json
	panel/sc88pro.json
	panel/sc88pro.png
	panel/sc88pro_atlas.png
	panel/sc88pro_pressed.png
	## vegspro: the VE-GS Pro (the SC-88Pro's map and names; no panel)
	js/machines/vegspro/machine.js
	## sc880: the SC-880
	js/machines/sc880/machine.js
	js/machines/sc880/pages.js
	maps/sc880.json
	maps/sc880u.json
	panel/sc880.json
	panel/sc880.png
	panel/sc880_lamps.png
	## sc8820: the SC-8820
	js/machines/sc8820/machine.js
	maps/names/sc8820.json
	maps/sc8820.json
	panel/sc8820.json
	panel/sc8820.png
	panel/sc8820_atlas.png
	panel/sc8820_pressed.png
	## sc8850: the SC-8850
	js/machines/sc8850/machine.js
	maps/names/sc8850.json
	maps/sc8850.json
	panel/sc8850.json
	panel/sc8850.png
	panel/sc8850_atlas.png
	panel/sc8850_pressed.png

	# the XVs and the Fantom
	js/families/xv/base.js
	js/families/xv/family.js
	js/families/xv/pages.js
	js/families/xv/tone.js
	js/families/xv/fx.js
	js/families/xv/strip.js
	## xv5080: the XV-5080
	js/machines/xv5080/machine.js
	maps/xv5080.json=${EDITOR_SYNTHFS_MAPS}/xv5080.json
	maps/curves_xv5080.json
	maps/fx_xv5080.json
	maps/init_xv5080.json
	maps/names/xv5080.json
	maps/waves/xv5080.json
	panel/xv5080.json
	panel/xv5080.png
	panel/xv5080_lamps.png
	## xv3080: the XV-3080
	js/machines/xv3080/machine.js
	maps/xv3080.json=${EDITOR_SYNTHFS_MAPS}/xv3080.json
	maps/curves_xv3080.json
	maps/fx_xv3080.json
	maps/init_xv3080.json
	maps/names/xv3080.json
	maps/waves/xv3080.json
	panel/xv3080.json
	panel/xv3080.png
	panel/xv3080_lamps.png
	## fantom: the Fantom
	js/machines/fantom/machine.js
	maps/fantom.json=${EDITOR_SYNTHFS_MAPS}/fantom.json
	maps/fx_fantom.json
	maps/init_fantom.json
	maps/names/fantom.json
	panel/fantom.json
	panel/fantom.png
	panel/fantom_lamps.png

	# the JV-1080 and JV-2080
	js/families/jv1080/base.js
	js/families/jv1080/card.js
	js/families/jv1080/family.js
	js/families/jv1080/pages.js
	js/families/jv1080/tone.js
	js/families/jv1080/fx.js
	## jv1080: the JV-1080
	js/machines/jv1080/machine.js
	js/machines/jv1080/strip.js
	maps/jv1080.json=${EDITOR_SYNTHFS_MAPS}/jv1080.json
	maps/curves_jv1080.json
	maps/fx_jv1080.json
	maps/init_jv1080.json
	maps/names/jv1080.json
	maps/waves/jv1080.json
	panel/jv1080.json
	panel/jv1080.png
	panel/jv1080_lamps.png
	## jv2080: the JV-2080
	js/machines/jv2080/machine.js
	js/machines/jv2080/strip.js
	maps/jv2080.json=${EDITOR_SYNTHFS_MAPS}/jv2080.json
	maps/fx_jv2080.json
	maps/init_jv2080.json
	maps/names/jv2080.json
	panel/jv2080.json
	panel/jv2080.png
	panel/jv2080_lamps.png

	# the JV-880
	## jv880: the JV-880
	js/machines/jv880/machine.js
	js/machines/jv880/pages.js
	js/machines/jv880/tone.js
	js/machines/jv880/fx.js
	js/machines/jv880/strip.js
	maps/jv880.json=${EDITOR_SYNTHFS_MAPS}/jv880.json
	maps/curves_jv880.json
	maps/init_jv880.json
	maps/names/jv880.json
	maps/waves/jv880.json
	panel/jv880.json
	panel/jv880.png
	panel/jv880_lamps.png

	# the SD-80 and SD-90
	js/families/sd/base.js
	js/families/sd/family.js
	js/families/sd/pages.js
	js/families/sd/afx.js
	maps/fx_sd.json
	## sd80: the SD-80
	js/machines/sd80/machine.js
	maps/init_sd80.json
	maps/names/sd80.json
	maps/sd80.json=${EDITOR_SYNTHFS_MAPS}/sd80.json
	panel/sd80.json
	panel/sd80.png
	panel/sd80_lamps.png
	## sd90: the SD-90
	js/machines/sd90/machine.js
	maps/init_sd90.json
	maps/names/sd90.json
	maps/sd90.json=${EDITOR_SYNTHFS_MAPS}/sd90.json
	maps/sd90_afx.json
	panel/sd90.json
	panel/sd90.png
	panel/sd90_lamps.png

	# the S-7xx
	js/families/s7/base.js
	js/families/s7/family.js
	js/families/s7/pages.js
	js/families/s7/sample.js
	js/families/s7/tone.js
	js/families/s7/wave.js
	panel/rc100.json
	panel/rc100.png
	panel/rc100_lamps.png
	## sp700: the SP-700
	js/machines/sp700/machine.js
	maps/sp700.json=${EDITOR_SYNTHFS_MAPS}/sp700.json
	maps/init_sp700.json
	panel/sp700.json
	panel/sp700.png
	panel/sp700_lamps.png
	## s760: the S-760
	js/machines/s760/machine.js
	maps/s760.json=${EDITOR_SYNTHFS_MAPS}/s760.json
	maps/init_s760.json
	panel/s760.json
	panel/s760.png
	panel/s760_lamps.png
	## s770: the S-770
	js/machines/s770/machine.js
	maps/s770.json=${EDITOR_SYNTHFS_MAPS}/s770.json
	maps/init_s770.json
	panel/s770.json
	panel/s770.png
	panel/s770_lamps.png
	## s750: the S-750
	js/machines/s750/machine.js
	maps/s750.json=${EDITOR_SYNTHFS_MAPS}/s750.json
	maps/init_s750.json
	panel/s750.json
	panel/s750.png
	panel/s750_lamps.png

	# the M1R and 01R/W: Korg's AI synthesis
	js/families/korg_ai/base.js
	js/families/korg_ai/family.js
	js/families/korg_ai/store.js
	js/families/korg_ai/pages.js
	js/families/korg_ai/multi.js
	js/families/korg_ai/tone.js
	js/families/korg_ai/fx.js
	js/families/korg_ai/copy.js
	js/families/korg_ai/pcm.js
	## m1r: the M1R
	js/machines/m1r/machine.js
	maps/fx_m1r.json
	maps/init_m1r.json
	maps/m1r.json=${EDITOR_SYNTHFS_MAPS}/m1r.json
	maps/names/m1r.json
	panel/m1r.json
	panel/m1r.png
	panel/m1r_lamps.png
	## 01rw: the 01R/W
	js/machines/01rw/machine.js
	maps/01rw.json=${EDITOR_SYNTHFS_MAPS}/01rw.json
	maps/fx_01rw.json
	maps/init_01rw.json
	maps/names/01rw.json
	maps/ws_01rw.json
	panel/01rw.json
	panel/01rw.png
	panel/01rw_lamps.png
	## 03rw: the 03R/W
	js/machines/03rw/machine.js
	maps/03rw.json=${EDITOR_SYNTHFS_MAPS}/03rw.json
	maps/fx_03rw.json
	maps/init_03rw.json
	maps/names/03rw.json
	panel/03rw.json
	panel/03rw.png
	panel/03rw_lamps.png
)
