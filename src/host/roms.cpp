/* Finding a machine's ROM images by their contents (host/roms.h).
 *
 * Copyright (c) 2026 ian karlsson
 * SPDX-License-Identifier: BSD-3-Clause
 */
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <stdarg.h>
#include "host/atomic.h"
#include "host/conf.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <zlib.h>
#include <chrono>
#include <mutex>
#include "host/roms.h"

#define PATH_LEN 1024

namespace scemu::host
{

/* ---------------------------------------------------------------- images */

/* the sets of images, each a role of one or more models' */
enum
{
	SET_SC88_CTL, SET_SC88VL_CTL, SET_XPGS_CTL, SET_PRO_CTL, SET_VEGS_CTL, SET_880_CTL, SET_8850_CTL, SET_MK2_CTL,
	SET_8820_CTL, SET_55_CTL,
	SET_SC88_WAVE, SET_XPGS_WAVE, SET_PRO_WAVE, SET_VEGS_WAVE, SET_8850_WAVE, SET_MK2_WAVE, SET_8820_WAVE, SET_55_WAVE,
	SET_SC88_WAVE_JOINED, SET_PRO_WAVE_JOINED, SET_8850_WAVE_JOINED, SET_MK2_WAVE_JOINED,
	SET_8820_WAVE_JOINED, SET_55_WAVE_JOINED,
	SET_8850_BOOT, SET_8850_TONE, SET_MK2_BOOT, SET_8820_BOOT, SET_55_BOOT,
	SET_XV3080_CTL, SET_XV3080_BOOT, SET_XV5080_CTL, SET_XV5080_BOOT, SET_XV_WAVE, SET_XV_WAVE_JOINED,
	SET_JV880_CTL, SET_JV880_BOOT, SET_JV880_WAVE, SET_JD990_CTL, SET_JD990_WAVE, SET_JV1080_CTL, SET_JV1080_BOOT, SET_JV1080_WAVE,
	SET_JV2080_CTL, SET_JV2080_BOOT,
	SET_SD80_CTL, SET_SD90_CTL, SET_SD_WAVE, SET_SD_WAVE_JOINED, SET_FANTOM_CTL, SET_SP700_CTL, SET_SP700_BOOT,
	SET_S760_CTL, SET_S770_CTL, SET_S750_CTL, SET_T6963C_CG, SET_M1R_CTL, SET_M1R_HALF, SET_M1_TABLE, SET_M1_WAVE, SET_M1R_FACTORY,
	SET_01RW_CTL, SET_01RW_HALF, SET_01RW_WAVE, SET_01WPRO_WAVE, SET_01RW_FACTORY, SET_01RW_FACTORY_SEQ,
	SET_WSAD_CTL, SET_WSAD_HALF, SET_WSAD_WAVE, SET_WSSR_CTL, SET_WSSR_HALF, SET_WSSR_WAVE, SET_03RW_CTL, SET_03RW_WAVE,
	SET_NONE = -1
};

typedef struct rom_image
{
	uint32_t crc;
	uint32_t size;
	int set;
	int slot;             /* a wave chip's place on the board */
	int rank;             /* a program ROM's version, the newest highest; a kit's below the stock ones, taken only by name */
	const char *version;
	bool word_swapped;    /* dumped byte-swapped; the library wants the 1.04 order */
	const char *label;    /* what the image is, for a message */
	const char *name;     /* its name in MAME's set, "" for none */
} rom_image_t;

static const rom_image_t IMAGES[] =
{
	{ 0x9e9c56f9, 0x080000, SET_SC88_CTL,   0, 102, "1.02", true, "control ROM", "" },
	{ 0xcf953f71, 0x080000, SET_SC88_CTL,   0, 103, "1.03", true, "control ROM", "" },
	{ 0x979b6c09, 0x080000, SET_SC88_CTL,   0, 104, "1.04", false, "control ROM", "roland_sc88-control-1.04.ic17" },

	{ 0x66aa5762, 0x080000, SET_SC88VL_CTL, 0, 104, "1.04", false, "control ROM", "roland_sc88_vl-1.04.ic29" },

	{ 0xf9dd9e49, 0x200000, SET_SC88_WAVE,  0, 0, NULL, false, "wave ROM ic14", "sc88-pcm-ic-325.ic14" },
	{ 0x05f939f2, 0x200000, SET_SC88_WAVE,  1, 0, NULL, false, "wave ROM ic8", "sc88-pcm-ic-326.ic8" },
	{ 0xa6fc7393, 0x200000, SET_SC88_WAVE,  2, 0, NULL, false, "wave ROM ic7", "sc88-pcm-ic-327.ic7" },
	{ 0x7bc514aa, 0x200000, SET_SC88_WAVE,  3, 0, NULL, false, "wave ROM ic6", "sc88-pcm-ic-328.ic6" },
	{ 0xefcf0d43, 0x800000, SET_SC88_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "" },

	{ 0xdea759c7, 0x080000, SET_XPGS_CTL,   0, 0, "", false, "control ROM", "xpgs_control.bin" },
	{ 0x8726d8a2, 0x200000, SET_XPGS_WAVE,  0, 0, NULL, false, "Roland Europe wave ROM", "xpgs_wave4.bin" },

	{ 0x7b0d392d, 0x100000, SET_PRO_CTL,    0, 102, "1.02", false, "control ROM", "" },
	{ 0x820824d2, 0x100000, SET_PRO_CTL,    0, 104, "1.04", false, "control ROM", "roland_sc88pro-1.04.ic26" },

	{ 0x84dfea65, 0x400000, SET_PRO_WAVE,   0, 0, NULL, false, "wave ROM ic20", "roland-r01017834-378.ic20" },
	{ 0x60210227, 0x400000, SET_PRO_WAVE,   1, 0, NULL, false, "wave ROM ic21", "roland-r01017845-379.ic21" },
	{ 0x5f883ddd, 0x400000, SET_PRO_WAVE,   2, 0, NULL, false, "wave ROM ic22", "roland-r01124778-519.ic22" },
	{ 0xecb4dd39, 0x400000, SET_PRO_WAVE,   3, 0, NULL, false, "wave ROM ic23", "roland-r01124789-520.ic23" },
	{ 0x93541e95, 0x400000, SET_PRO_WAVE,   4, 0, NULL, false, "wave ROM ic24", "roland-r01124790-521.ic24" },
	{ 0xc5db4bad, 0x1400000, SET_PRO_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "" },

	{ 0x6cf8fc8b, 0x100000, SET_VEGS_CTL,   0, 100, "1.00", false, "control ROM", "roland-r01780078.bin" },
	{ 0x5754ee2e, 0x800000, SET_VEGS_WAVE,  0, 0, NULL, false, "wave ROM 301", "roland-r01567167-301.bin" },
	{ 0xe2b57861, 0x800000, SET_VEGS_WAVE,  1, 0, NULL, false, "wave ROM 302", "roland-r01567178-302.bin" },
	{ 0x93541e95, 0x400000, SET_VEGS_WAVE,  2, 0, NULL, false, "wave ROM 314", "roland-r01233667-314.bin" },

	{ 0xbdd297ee, 0x200000, SET_880_CTL,    0, 0, "", false, "control ROM", "sc880_control.bin" },

	{ 0x3ef69f93, 0x100000, SET_8850_CTL,   0, 100, "1.00", false, "program flash ic9", "roland-r01678145.ic9" },
	{ 0x4b2f36e3, 0x010000, SET_8850_BOOT,  0, 0, NULL, false, "CPU ROM ic1", "roland-r01783490.ic1" },
	{ 0x390faa62, 0x200000, SET_8850_TONE,  0, 0, NULL, false, "tone flash ic10", "roland-r01561945.ic10" },
	{ 0x2cfe5aa2, 0x1000000, SET_8850_WAVE, 0, 0, NULL, false, "wave ROM ic53", "roland-r01891445-823.ic53" },
	{ 0x623015b6, 0x1000000, SET_8850_WAVE, 1, 0, NULL, false, "wave ROM ic54", "roland-r01891456-824.ic54" },
	{ 0x35c212ee, 0x2000000, SET_8850_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "sc8850_wave_unscrambled.bin" },

	{ 0x352ad418, 0x200000, SET_8820_CTL,   0, 103, "1.03", false, "program flash ic5", "roland-r01561945.ic5" },
	{ 0x11b3f772, 0x010000, SET_8820_BOOT,  0, 0, NULL, false, "CPU ROM ic1", "roland-r02015367.ic1" },
	{ 0x2cfe5aa2, 0x1000000, SET_8820_WAVE, 0, 0, NULL, false, "wave ROM ic7", "roland-r01891445-823.ic7" },
	{ 0x38908222, 0x800000, SET_8820_WAVE,  1, 0, NULL, false, "wave ROM ic8", "roland-r02121512-541.ic8" },
	{ 0xaacf3ad8, 0x1800000, SET_8820_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "" },

	{ 0xfcee1e8e, 0x080000, SET_MK2_CTL,    0, 101, "1.01", false, "control ROM", "r00233567_control.bin" },
	{ 0x9b66631f, 0x008000, SET_MK2_BOOT,   0, 0, NULL, false, "CPU ROM", "r15199858_main_mcu.bin" },
	{ 0x1519d3b3, 0x200000, SET_MK2_WAVE,   0, 0, NULL, false, "wave ROM ic15", "r15209359_pcm_1.bin" },
	{ 0x0f826c7f, 0x100000, SET_MK2_WAVE,   1, 0, NULL, false, "wave ROM ic16", "r15279813_pcm_2.bin" },
	{ 0x91b58f99, 0x300000, SET_MK2_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "" },

	{ 0x2dc58549, 0x040000, SET_55_CTL,     0, 121, "1.21", false, "control ROM ic23", "roland_r15209363.ic23" },
	{ 0x4ed0d171, 0x008000, SET_55_BOOT,    0, 0, NULL, false, "CPU ROM ic30", "roland_r15199778_6435328a97f.ic30" },
	{ 0x1ac774d3, 0x100000, SET_55_WAVE,    0, 0, NULL, false, "wave ROM GSS A ic28", "roland-gss.a_r15209276.ic28" },
	{ 0x8dcc592a, 0x100000, SET_55_WAVE,    1, 0, NULL, false, "wave ROM GSS B ic27", "roland-gss.b_r15209277.ic27" },
	{ 0xe21ebc04, 0x100000, SET_55_WAVE,    2, 0, NULL, false, "wave ROM GSS C ic26", "roland-gss.c_r15209281.ic26" },
	{ 0x067aa3e4, 0x300000, SET_55_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "" },

	{ 0x4d5b2473, 0x200000, SET_XV3080_CTL, 0, 111, "1.11", false, "program flash ic1", "xv-3080_v1.11.ic1" },
	{ 0xb9f76b27, 0x040000, SET_XV3080_BOOT, 0, 0, NULL, false, "CPU ROM ic3", "hd6437042f33_ver1.00.ic3" },
	{ 0x598f5c14, 0x200000, SET_XV5080_CTL, 0, 130, "1.30", false, "program flash ic1", "xv-5080_v1.30.ic1" },
	{ 0x91da248e, 0x200000, SET_XV5080_CTL, 0, 128, "1.28", false, "program flash ic1", "xv-5080_v1.28.ic1" },
	{ 0xf749a5bd, 0x040000, SET_XV5080_BOOT, 0, 0, NULL, false, "CPU ROM ic3", "hd6437042aa13f_ver1.00.ic3" },
	{ 0x528aad5b, 0x1000000, SET_XV_WAVE,   0, 0, NULL, false, "wave ROM IC26", "upd23c128040lgy-849.ic26" },
	{ 0x17163f60, 0x1000000, SET_XV_WAVE,   1, 0, NULL, false, "wave ROM IC29", "upd23c128040lgy-850.ic29" },
	{ 0x34e32c1a, 0x2000000, SET_XV_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "xv3080rom_ver001.bin" },

	{ 0x5f19c95f, 0x040000, SET_JV880_CTL,  0, 101, "1.01", false, "program ROM ic17", "roland_jv-880_v1.01.ic17" },
	{ 0xb266efe9, 0x040000, SET_JV880_CTL,  0, 100, "1.00", false, "program ROM ic17", "roland_jv-880_v1.00.ic17" },
	{ 0xb3d611b1, 0x008000, SET_JV880_BOOT, 0, 0, NULL, false, "CPU ROM ic16", "roland_r15199810_6435328b86f.ic16" },
	{ 0x1348c0dc, 0x200000, SET_JV880_WAVE, 0, 0, NULL, false, "wave ROM A ic27", "roland-a_r15209312_lh5375n2.ic27" },
	{ 0xd55fcf90, 0x200000, SET_JV880_WAVE, 1, 0, NULL, false, "wave ROM B ic25", "roland-b_r15209313_lh5375n3.ic25" },

	{ 0x2555146f, 0x080000, SET_JD990_CTL,  0, 105, "1.05", true, "program ROM ic31", "jd990_v1.05.ic31" },
	{ 0xac55642d, 0x200000, SET_JD990_WAVE, 0, 0, NULL, false, "wave ROM A ic15", "roland-a_r15209393_hn624116fbd10.ic15" },
	{ 0x63a2f96e, 0x200000, SET_JD990_WAVE, 1, 0, NULL, false, "wave ROM B ic14", "roland-b_r15209394_hn624116fbd11.ic14" },
	{ 0x2b5e790c, 0x200000, SET_JD990_WAVE, 2, 0, NULL, false, "wave ROM C ic13", "roland-c_r15209395_hn624116fbd12.ic13" },

	{ 0x0e26e075, 0x100000, SET_JV1080_CTL, 0, 102, "1.02", false, "program ROM ic20", "jv1080_1.02.ic20" },
	{ 0x609c8b8d, 0x010000, SET_JV1080_BOOT, 0, 0, NULL, false, "CPU ROM ic15", "roland_r00677323_6437034c12f.ic15" },
	{ 0xf965d95f, 0x200000, SET_JV1080_WAVE, 0, 0, NULL, false, "wave ROM A ic29", "roland-a_r00459923_upd23c16000jgx-391.ic29" },
	{ 0x78c3b1d8, 0x200000, SET_JV1080_WAVE, 1, 0, NULL, false, "wave ROM B ic28", "roland-b_r00459934_upd23c16000jgx-392.ic28" },
	{ 0xedb5f1aa, 0x200000, SET_JV1080_WAVE, 2, 0, NULL, false, "wave ROM C ic27", "roland-c_r00459945_upd23c16000jgx-393.ic27" },
	{ 0x4a877d28, 0x200000, SET_JV1080_WAVE, 3, 0, NULL, false, "wave ROM D ic26", "roland-d_r00459956_upd23c16000jgx-394.ic26" },
	{ 0x8f2e7ede, 0x200000, SET_JV2080_CTL, 0, 102, "1.02", false, "program flash ic2", "jv2080_1.02.ic2" },
	{ 0xf9fe58c0, 0x010000, SET_JV2080_BOOT, 0, 0, NULL, false, "CPU ROM ic1", "hd6437034sd09f.ic1" },

	{ 0xe0cfce2e, 0x200000, SET_SD80_CTL,   0, 101, "1.01", false, "program flash ic3", "sd80_v1.01.ic3" },
	{ 0xe44fb343, 0x300000, SET_SD90_CTL,   0, 103, "1.03", false, "program flash", "sd90_v1.03.bin" },
	{ 0xbb778083, 0x1000000, SET_SD_WAVE,   0, 0, NULL, false, "wave ROM IC28", "upd23c128040algy525mjh.ic28" },
	{ 0xdbbdc726, 0x1000000, SET_SD_WAVE,   1, 0, NULL, false, "wave ROM IC29", "upd23c128040algy526mkh.ic29" },
	{ 0x69b9d8fd, 0x2000000, SET_SD_WAVE_JOINED, 0, 0, NULL, false, "descrambled wave ROMs", "sd80wave.bin" },

	{ 0x318821c0, 0x400000, SET_FANTOM_CTL, 0, 120, "1.20", false, "program flash ic5", "fantom_v1.20.ic5" },
	{ 0xf9fae390, 0x400000, SET_FANTOM_CTL, 0, 118, "1.18", false, "program flash ic5", "fantom_v1.18.ic5" },



	{ 0x476eac70, 0x020000, SET_SP700_CTL,  0, 112, "1.12", false, "EPROM ic55", "sp700_1.12.ic55" },
	{ 0x0b25f092, 0x040000, SET_SP700_BOOT, 0, 0, NULL, false, "EPROM ic54", "sp700_1.12.ic54" },

	{ 0x026a8e85, 0x008000, SET_S760_CTL,   0, 111, "1.11", false, "boot ROM ic15", "s760_1.11.ic15" },
	{ 0xac9d8be1, 0x008000, SET_S760_CTL,   0, 101, "1.01", false, "boot ROM ic15", "s760_1.0.1.ic15" },

	{ 0x2acbc4f7, 0x020000, SET_M1R_CTL,    0, 106, "1.06", false, "program ROM, its two EPROMs interleaved", "" },
	{ 0xad3d3c21, 0x010000, SET_M1R_HALF,   0, 106, "1.06", false, "program ROM's even EPROM ic32", "880606_ic32 low _27c512_ m1r.bin" },
	{ 0xc8b09803, 0x010000, SET_M1R_HALF,   1, 106, "1.06", false, "program ROM's odd EPROM ic23", "880506_ic23 high _27c512_ m1r.bin" },
	{ 0x056112b2, 0x010000, SET_M1R_HALF,   0, 12, "EX 1.12", false, "program ROM's even EPROM ic32", "880612 _ic32 low _27c512_ m1rex.bin" },
	{ 0x67059dc6, 0x010000, SET_M1R_HALF,   1, 12, "EX 1.12", false, "program ROM's odd EPROM ic23", "880512 _ic23 high _27c512_ m1rex.bin" },
	{ 0x8b23ba0f, 0x010000, SET_M1_TABLE,   0, 0, NULL, false, "table ROM ic30", "ic30.bin" },
	{ 0x9cf3e341, 0x010000, SET_M1R_FACTORY, 0, 106, "1.06", false, "factory memory", "m1r_1.06_factory.bin" },
	{ 0xd7983ab0, 0x010000, SET_M1R_FACTORY, 0, 12, "EX 1.12", false, "factory memory", "m1rex_1.12_factory.bin" },
	{ 0x5a3adc4c, 0x080000, SET_M1_WAVE,    0, 0, NULL, false, "wave ROM ic36", "ic36.bin" },
	{ 0xfe15f7ca, 0x080000, SET_M1_WAVE,    1, 0, NULL, false, "wave ROM ic37", "ic37.bin" },
	{ 0x14554a91, 0x080000, SET_M1_WAVE,    2, 0, NULL, false, "wave ROM ic38", "ic38.bin" },
	{ 0xef8324c4, 0x080000, SET_M1_WAVE,    3, 0, NULL, false, "wave ROM ic39", "ic39.bin" },
	{ 0x77ac122b, 0x080000, SET_M1_WAVE,    4, 0, NULL, false, "wave ROM ic40", "ic40.bin" },
	{ 0xe0dce6ad, 0x080000, SET_M1_WAVE,    5, 0, NULL, false, "wave ROM ic41", "ic41.bin" },
	{ 0xbf404899, 0x080000, SET_M1_WAVE,    6, 0, NULL, false, "wave ROM ic42", "ic42.bin" },
	{ 0x77c39278, 0x080000, SET_M1_WAVE,    7, 0, NULL, false, "wave ROM ic43", "ic43.bin" },

	{ 0x797d5fd0, 0x080000, SET_01RW_CTL,   0, 62, "62", false, "program ROM, its two EPROMs interleaved", "" },
	{ 0xd9d2b9b0, 0x040000, SET_01RW_HALF,  0, 62, "62", false, "program ROM's even EPROM ic31", "912262.ic31" },
	{ 0xe62f608e, 0x040000, SET_01RW_HALF,  1, 62, "62", false, "program ROM's odd EPROM ic32", "912162.ic32" },
	{ 0xcdfbe53f, 0x040000, SET_01RW_HALF,  0, 37, "37", false, "program ROM's even EPROM ic31", "910539.ic31" },
	{ 0x843435b0, 0x020000, SET_01RW_HALF,  1, 37, "37", false, "program ROM's odd EPROM ic32", "910439.ic32" },
	{ 0x3d6b7302, 0x200000, SET_01WPRO_WAVE, 0, 0, NULL, false, "01/W Pro wave ROM ic5", "lh5375nb.ic5" },
	{ 0x3f595643, 0x200000, SET_01WPRO_WAVE, 1, 0, NULL, false, "01/W Pro wave ROM ic6", "lh5375nd.ic6" },
	{ 0x22bf402e, 0x200000, SET_01WPRO_WAVE, 2, 0, NULL, false, "01/W Pro wave ROM ic7", "lh5375ne.ic7" },
	{ 0x81b657ea, 0x200000, SET_01WPRO_WAVE, 3, 0, NULL, false, "01/W Pro wave ROM ic8", "lh5375nh.ic8" },
	{ 0x500ea098, 0x200000, SET_01WPRO_WAVE, 4, 0, NULL, false, "01/W Pro wave ROM ic9", "lh5375nj.ic9" },
	{ 0x6f9f9c80, 0x100000, SET_01RW_WAVE,  0, 0, NULL, false, "rack wave ROM ic47, made from the Pro's", "mb838000-4a7.ic47" },
	{ 0xd835f5f5, 0x100000, SET_01RW_WAVE,  1, 0, NULL, false, "rack wave ROM ic48, made from the Pro's", "mb838000-4a8.ic48" },
	{ 0xabc372d8, 0x100000, SET_01RW_WAVE,  2, 0, NULL, false, "rack wave ROM ic49, made from the Pro's", "mb838000-4a9.ic49" },
	{ 0x7d90be09, 0x100000, SET_01RW_WAVE,  3, 0, NULL, false, "rack wave ROM ic50, made from the Pro's", "mb838000-5a0.ic50" },
	{ 0xb8839a69, 0x100000, SET_01RW_WAVE,  4, 0, NULL, false, "rack wave ROM ic51, made from the Pro's", "upd23c8001e-338.ic51" },
	{ 0x3b083769, 0x100000, SET_01RW_WAVE,  5, 0, NULL, false, "rack wave ROM ic52, made from the Pro's", "upd23c8001e-339.ic52" },
	{ 0x835226b7, 0x010000, SET_01RW_FACTORY, 0, 0, NULL, false, "factory memory", "01rw_factory.bin" },
	{ 0x6693f170, 0x010000, SET_01RW_FACTORY_SEQ, 0, 0, NULL, false, "factory sequencer memory", "01rw_factory_seq.bin" },

	{ 0x261963ab, 0x040000, SET_WSAD_CTL,   0, 125, "1.25", false, "program ROM, its two EPROMs interleaved", "" },
	{ 0x3c40c8a6, 0x040000, SET_WSAD_CTL,   0, 118, "1.18", false, "program ROM, its two EPROMs interleaved", "" },
	{ 0x22e5631e, 0x020000, SET_WSAD_HALF,  0, 125, "1.25", false, "program ROM's high EPROM ic41", "wsad_1p25_910205l.ic41" },
	{ 0x6a201cbe, 0x020000, SET_WSAD_HALF,  1, 125, "1.25", false, "program ROM's low EPROM ic40", "wsad_1p25_910305r.ic40" },
	{ 0xee3fd19e, 0x020000, SET_WSAD_HALF,  0, 118, "1.18", false, "program ROM's high EPROM ic204", "wsad_118_ic204" },
	{ 0x4ad559a6, 0x020000, SET_WSAD_HALF,  1, 118, "1.18", false, "program ROM's low EPROM ic304", "wsad_118_ic304" },
	{ 0x7d2bc4dc, 0x080000, SET_WSAD_WAVE,  0, 0, NULL, false, "base wave ROM ic8", "upd23c4001ec-200.ic8" },
	{ 0x5b7d4bed, 0x080000, SET_WSAD_WAVE,  1, 0, NULL, false, "base wave ROM ic7", "upd23c4001ec-201.ic7" },
	{ 0xbdf3420f, 0x080000, SET_WSAD_WAVE,  2, 0, NULL, false, "base wave ROM ic6", "mb834000a-20p-g-5e5.ic6" },
	{ 0x94c1b15a, 0x080000, SET_WSAD_WAVE,  3, 0, NULL, false, "base wave ROM ic5", "mb834000a-20p-g-5e6.ic5" },
	{ 0xac2e21e3, 0x080000, SET_WSAD_WAVE,  4, 0, NULL, false, "EX wave ROM ic3", "mb834000a-20p-g-3p7.ic3" },
	{ 0x7480bacf, 0x080000, SET_WSAD_WAVE,  5, 0, NULL, false, "EX wave ROM ic2", "mb834000a-20p-g-3p8.ic2" },
	{ 0x80a23b7b, 0x080000, SET_WSAD_WAVE,  6, 0, NULL, false, "EX wave ROM ic4", "mb834000a-20p-g-3p9.ic4" },
	{ 0xadf239cf, 0x080000, SET_WSAD_WAVE,  7, 0, NULL, false, "EX wave ROM ic1", "mb834000a-20p-g-4p0.ic1" },

	{ 0xc0750899, 0x080000, SET_WSSR_CTL,   0, 115, "1.15", false, "program ROM, its two EPROMs interleaved", "" },
	{ 0x8307a5da, 0x040000, SET_WSSR_HALF,  0, 115, "1.15", false, "program ROM's high EPROM ic22", "920305.ic22" },
	{ 0x2d367253, 0x040000, SET_WSSR_HALF,  1, 115, "1.15", false, "program ROM's low EPROM ic23", "920405.ic23" },
	{ 0xb41506f3, 0x100000, SET_WSSR_WAVE,  0, 0, NULL, false, "wave ROM 814 ic1", "814.ic1" },
	{ 0x9acf8ed1, 0x100000, SET_WSSR_WAVE,  1, 0, NULL, false, "wave ROM 815 ic2", "815.ic2" },
	{ 0x6c5987b3, 0x100000, SET_WSSR_WAVE,  2, 0, NULL, false, "wave ROM 816 ic3", "816.ic3" },
	{ 0x78765e22, 0x100000, SET_WSSR_WAVE,  3, 0, NULL, false, "wave ROM 817 ic4", "817.ic4" },

	{ 0x1940d2eb, 0x040000, SET_03RW_CTL,   0, 17, "17", false, "program EPROM 912017 ic29", "912017.ic29" },
	{ 0xdf9185f1, 0x040000, SET_03RW_CTL,   0, 13, "13", false, "program EPROM X-144 ic29", "x-144.ic29" },
	{ 0xb6c879ff, 0x100000, SET_03RW_WAVE,  0, 0, NULL, false, "wave ROM 2B9 ic1, rebuilt", "mb838000-20pf-g-2b9-ef.ic1" },
	{ 0x6ca535e2, 0x100000, SET_03RW_WAVE,  1, 0, NULL, false, "wave ROM 2B8 ic2, rebuilt", "mb838000-20pf-g-2b8-ef.ic2" },
	{ 0x02660088, 0x100000, SET_03RW_WAVE,  2, 0, NULL, false, "wave ROM 3B0 ic3, rebuilt", "mb838000-20pf-g-3b0-ef.ic3" },
	{ 0xb470a651, 0x100000, SET_03RW_WAVE,  3, 0, NULL, false, "wave ROM 3B1 ic6, rebuilt", "mb838000-20pf-g-3b1-ef.ic6" },
	{ 0x5f71b8a5, 0x100000, SET_03RW_WAVE,  4, 0, NULL, false, "wave ROM 3B2 ic7, rebuilt", "mb838000-20pf-g-3b2-ef.ic7" },

	{ 0xca5f8352, 0x004000, SET_S770_CTL,   0, 112, "1.12", false, "monitor ROM ic18", "s770_1.12.ic18" },
	{ 0xd1ed0a5b, 0x004000, SET_S770_CTL,   0, 100, "1.00", false, "monitor ROM ic18", "s770_1.00.ic18" },
	{ 0x29d9ed2d, 0x008000, SET_S750_CTL,   0, 102, "1.02", false, "monitor ROM ic18", "s750_1.02.ic18" },
	{ 0x4f4dcaec, 0x004000, SET_S750_CTL,   0, 1, "1.50", false, "Turbo Kit ROM ic18", "s750turbo_1.50.ic18" },
	{ 0x547d118b, 0x000400, SET_T6963C_CG,  0, 0, NULL, false, "T6963C CG ROM", "t6963c_0101.bin" },

};

#define IMAGE_COUNT ((int)(sizeof(IMAGES) / sizeof(IMAGES[0])))

/* a wave set a model takes: chips, or a descrambled set as one image */
typedef struct wave_option
{
	int set;
	int count;
} wave_option_t;

#define WAVE_OPTIONS 7

typedef struct model_def
{
	const char *name;
	int program;
	wave_option_t waves[WAVE_OPTIONS];   /* its own chips first; a zero count ends the list */
	int boot;             /* the CPU's own ROM on the machines that have one */
	int tone;             /* the SC-8850's tone flash */
	int extra_wave;       /* a wave ROM of the machine's own after the set it shares: the XP-GS's */
	bool joined;          /* a whole set in one file is its chips end to end, not descrambled */
	bool lcd;             /* takes the T6963C's CG ROM where one is found */
	int halves = SET_NONE; /* the program ROM as two EPROMs, the even bytes' (slot 0) and the odd bytes' (slot 1) of a
	                          version, interleaved into the program set's image */
	int factory = SET_NONE; /* the battery memory with the factory sounds, one a program version or one for all, taken where it is found */
	int factory_sequencer = SET_NONE; /* and its sequencer's, whose even bytes follow it */
} model_def_t;

/* the waves every machine on the SC-88Pro's set takes besides its own chips */
#define LATER_WAVES { SET_PRO_WAVE_JOINED, 1 }, { SET_8850_WAVE_JOINED, 1 }, { SET_8850_WAVE, 2 }, \
	{ SET_8820_WAVE_JOINED, 1 }, { SET_8820_WAVE, 2 }
#define NO SET_NONE

static const model_def_t MODELS[] =
{
	{ "sc88pro", SET_PRO_CTL, { { SET_PRO_WAVE, 5 }, { SET_VEGS_WAVE, 3 }, LATER_WAVES }, NO, NO, NO, false },
	{ "sc88", SET_SC88_CTL, { { SET_SC88_WAVE, 4 }, { SET_SC88_WAVE_JOINED, 1 } }, NO, NO, NO, false },
	{ "sc88vl", SET_SC88VL_CTL, { { SET_SC88_WAVE, 4 }, { SET_SC88_WAVE_JOINED, 1 } }, NO, NO, NO, false },
	{ "sc8850", SET_8850_CTL, { { SET_8850_WAVE, 2 }, { SET_8850_WAVE_JOINED, 1 } }, SET_8850_BOOT, SET_8850_TONE, NO, false },
	{ "sc8820", SET_8820_CTL, { { SET_8820_WAVE, 2 }, { SET_8820_WAVE_JOINED, 1 } }, SET_8820_BOOT, NO, NO, false },
	{ "sc55mk2", SET_MK2_CTL, { { SET_MK2_WAVE, 2 }, { SET_MK2_WAVE_JOINED, 1 } }, SET_MK2_BOOT, NO, NO, false },
	{ "sc55", SET_55_CTL, { { SET_55_WAVE, 3 }, { SET_55_WAVE_JOINED, 1 } }, SET_55_BOOT, NO, NO, false },
	{ "vegspro", SET_VEGS_CTL, { { SET_VEGS_WAVE, 3 }, { SET_PRO_WAVE, 5 }, LATER_WAVES }, NO, NO, NO, false },
	{ "xpgs", SET_XPGS_CTL, { { SET_SC88_WAVE, 4 }, { SET_SC88_WAVE_JOINED, 1 } }, NO, NO, SET_XPGS_WAVE, false },
	{ "sc880", SET_880_CTL, { { SET_VEGS_WAVE, 3 }, { SET_PRO_WAVE, 5 }, LATER_WAVES }, NO, NO, NO, false },
	{ "xv3080", SET_XV3080_CTL, { { SET_XV_WAVE, 2 }, { SET_XV_WAVE_JOINED, 1 } }, SET_XV3080_BOOT, NO, NO, false },
	{ "xv5080", SET_XV5080_CTL, { { SET_XV_WAVE, 2 }, { SET_XV_WAVE_JOINED, 1 } }, SET_XV5080_BOOT, NO, NO, false },
	{ "jv880", SET_JV880_CTL, { { SET_JV880_WAVE, 2 } }, SET_JV880_BOOT, NO, NO, true },
	{ "jd990", SET_JD990_CTL, { { SET_JD990_WAVE, 3 } }, NO, NO, NO, true },
	{ "jv1080", SET_JV1080_CTL, { { SET_JV1080_WAVE, 4 } }, SET_JV1080_BOOT, NO, NO, true },
	{ "jv2080", SET_JV2080_CTL, { { SET_JV1080_WAVE, 4 } }, SET_JV2080_BOOT, NO, NO, true },
	{ "sd80", SET_SD80_CTL, { { SET_SD_WAVE, 2 }, { SET_SD_WAVE_JOINED, 1 } }, NO, NO, NO, false },
	{ "sd90", SET_SD90_CTL, { { SET_SD_WAVE, 2 }, { SET_SD_WAVE_JOINED, 1 } }, NO, NO, NO, false },
	{ "fantom", SET_FANTOM_CTL, { { SET_XV_WAVE, 2 }, { SET_XV_WAVE_JOINED, 1 } }, NO, NO, NO, false },
	{ "sp700", SET_SP700_CTL, { { 0 } }, SET_SP700_BOOT, NO, NO, false },
	{ "s760", SET_S760_CTL, { { 0 } }, NO, NO, NO, false },
	{ "s770", SET_S770_CTL, { { 0 } }, NO, NO, NO, false, true },
	{ "m1r", SET_M1R_CTL, { { SET_M1_WAVE, 8 } }, NO, SET_M1_TABLE, NO, true, false, SET_M1R_HALF, SET_M1R_FACTORY },
	{ "01rw", SET_01RW_CTL, { { SET_01WPRO_WAVE, 5 }, { SET_01RW_WAVE, 6 } }, NO, NO, NO, false, true, SET_01RW_HALF, SET_01RW_FACTORY, SET_01RW_FACTORY_SEQ },
	{ "wsad", SET_WSAD_CTL, { { SET_WSAD_WAVE, 8 } }, NO, NO, NO, false, true, SET_WSAD_HALF },
	{ "wssr", SET_WSSR_CTL, { { SET_WSSR_WAVE, 4 } }, NO, NO, NO, false, false, SET_WSSR_HALF },
	{ "03rw", SET_03RW_CTL, { { SET_03RW_WAVE, 5 } }, NO, NO, NO, false, false },
	{ "s750", SET_S750_CTL, { { 0 } }, NO, NO, NO, false, true },
};

#define MODEL_COUNT ((int)(sizeof(MODELS) / sizeof(MODELS[0])))

static const model_def_t *model_def(const char *name)
{
	for (int n = 0; name && n < MODEL_COUNT; n++)
		if (!strcmp(MODELS[n].name, name))
			return &MODELS[n];
	return NULL;
}

bool roms_model_known(const char *model)
{
	return model_def(model) != NULL;
}

/* a set's first image: its size, its name and what it is */
static const rom_image_t *set_image(int set, int slot)
{
	const rom_image_t *best = NULL;
	for (int n = 0; set != SET_NONE && n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == set && IMAGES[n].slot == slot && (!best || IMAGES[n].rank > best->rank))
			best = &IMAGES[n];
	return best;
}

static uint32_t set_size(int set)
{
	const rom_image_t *img = set_image(set, 0);
	return img ? img->size : 0;
}

/* the size of the whole wave set in one file: a descrambled set of the model's, or where joined is set its chips
 * end to end */
static bool wave_file_fits(const model_def_t *d, uint64_t size)
{
	if (d->joined)
	{
		uint64_t total = 0;
		for (int n = 0; n < d->waves[0].count; n++)
			total += set_image(d->waves[0].set, n)->size;
		return size == total;
	}
	for (int w = 0; w < WAVE_OPTIONS && d->waves[w].count; w++)
		if (d->waves[w].count == 1 && set_size(d->waves[w].set) == size)
			return true;
	return false;
}

/* ---------------------------------------------------------------- the files standing in for roles */

typedef struct stand_in
{
	const char *program, *cpu, *tone, *wave;   /* "wave" the whole set in one file */
	const char *even, *odd;                  /* an interleaved program ROM's halves */
	const char *chip[SCEMU_WAVE_CHIPS];       /* "wave1" and on */
	const char *version;
	bool chips;                              /* any chip stood in for */
} stand_in_t;

static void stand_ins(const scemu_rom_path_t *paths, int count, stand_in_t *s)
{
	memset(s, 0, sizeof(*s));
	for (int i = 0; i < count; i++)
	{
		const char *role = paths[i].role, *path = paths[i].path;
		if (!role || !path || !path[0])
			continue;
		int chip;
		if (!strcmp(role, "program"))
			s->program = path;
		else if (!strcmp(role, "cpu"))
			s->cpu = path;
		else if (!strcmp(role, "even"))
			s->even = path;
		else if (!strcmp(role, "odd"))
			s->odd = path;
		else if (!strcmp(role, "tone"))
			s->tone = path;
		else if (!strcmp(role, "wave"))
			s->wave = path;
		else if (!strcmp(role, "version"))
			s->version = path;
		else if (sscanf(role, "wave%d", &chip) == 1 && chip >= 1 && chip <= SCEMU_WAVE_CHIPS)
		{
			s->chip[chip - 1] = path;
			s->chips = true;
		}
	}
}

static int64_t file_size(const char *path)
{
	struct stat st;
	return path && stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (int64_t)st.st_size : -1;
}

/* ---------------------------------------------------------------- the places */

typedef struct found
{
	char path[PATH_LEN];
	bool present, in_zip;
	uint32_t offset, csize, usize, method;
} found_t;

/* a file's or a directory's time, in nanoseconds; and the time now */
static int64_t time_of(const struct stat *st)
{
#if defined(_WIN32)
	return (int64_t)st->st_mtime * 1000000000;
#elif defined(__APPLE__)
	return (int64_t)st->st_mtimespec.tv_sec * 1000000000 + st->st_mtimespec.tv_nsec;
#else
	return (int64_t)st->st_mtim.tv_sec * 1000000000 + st->st_mtim.tv_nsec;
#endif
}

static int64_t time_now(void)
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/* a file changed this close to when it was read may change again within its time's grain unseen: not trusted as read */
#define SETTLED_NS 2000000000LL

/* a file or directory as a scan saw it: a place is scanned again when one of them has changed */
typedef struct stamp
{
	char *path;
	int64_t mtime;
	uint64_t size;
	bool present;
} stamp_t;

/* what one place holds, each image's first copy, and what its scan looked at */
typedef struct place
{
	char path[PATH_LEN];
	bool built, settled;          /* settled: nothing it looked at had changed just before it was scanned */
	unsigned used;
	int64_t scanned;
	found_t *found[IMAGE_COUNT];
	stamp_t *stamps;
	int stamp_count, stamp_room;
} place_t;

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static void record(place_t *c, int index, const char *path, bool in_zip, uint32_t offset, uint32_t csize,
                   uint32_t usize, uint32_t method)
{
	if (c->found[index])
		return;
	found_t *f = (found_t *)malloc(sizeof(*f));
	if (!f)
		return;
	found_t lit = { .present = true, .in_zip = in_zip, .offset = offset, .csize = csize, .usize = usize, .method = method };
	*f = lit;
	c->found[index] = f;
	snprintf(f->path, sizeof(f->path), "%s", path);
}

/* every image with this CRC and size: one image can serve two sets, as the SC-8850's first wave ROM is the SC-8820's */
static int image_indices(uint32_t crc, uint64_t size, int *out, int max)
{
	int count = 0;
	for (int n = 0; n < IMAGE_COUNT && count < max; n++)
		if (IMAGES[n].crc == crc && IMAGES[n].size == size)
			out[count++] = n;
	return count;
}

static bool size_is_known(uint64_t size)
{
	for (int n = 0; n < IMAGE_COUNT; n++)
		if (IMAGES[n].size == size)
			return true;
	return false;
}

/* a zip's images, from its central directory alone; false when it is no zip */
static bool scan_zip(place_t *c, const char *path)
{
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return false;
	long size = 0;
	if (fseek(fp, 0, SEEK_END) == 0)
		size = ftell(fp);
	if (size < 22)
	{
		fclose(fp);
		return false;
	}
	const long tail = size > 66000 ? 66000 : size;
	uint8_t *buf = (uint8_t *)malloc((size_t)tail);
	if (!buf || fseek(fp, size - tail, SEEK_SET) != 0 || fread(buf, 1, (size_t)tail, fp) != (size_t)tail)
	{
		free(buf);
		fclose(fp);
		return false;
	}
	long eocd = -1;
	for (long n = tail - 22; n >= 0 && eocd < 0; n--)
		if (buf[n] == 'P' && buf[n + 1] == 'K' && buf[n + 2] == 5 && buf[n + 3] == 6)
			eocd = n;
	if (eocd < 0)
	{
		free(buf);
		fclose(fp);
		return false;
	}
	const int count = rd16(buf + eocd + 10);
	const uint32_t dir_size = rd32(buf + eocd + 12), dir_offset = rd32(buf + eocd + 16);
	free(buf);
	uint8_t *dir = count > 0 && dir_size >= 46 && (uint64_t)dir_offset + dir_size <= (uint64_t)size ? (uint8_t *)malloc(dir_size) : NULL;
	if (!dir || fseek(fp, (long)dir_offset, SEEK_SET) != 0 || fread(dir, 1, dir_size, fp) != dir_size)
	{
		free(dir);
		fclose(fp);
		return true;
	}
	fclose(fp);
	uint32_t at = 0;
	for (int n = 0; n < count && at + 46 <= dir_size; n++)
	{
		const uint8_t *e = dir + at;
		if (rd32(e) != 0x02014b50)
			break;
		const uint32_t method = rd16(e + 10), crc = rd32(e + 16), csize = rd32(e + 20), usize = rd32(e + 24);
		int indices[4];
		const int found = image_indices(crc, usize, indices, 4);
		for (int k = 0; (method == 0 || method == 8) && k < found; k++)
			record(c, indices[k], path, true, rd32(e + 42), csize, usize, method);
		at += 46u + rd16(e + 28) + rd16(e + 30) + rd16(e + 32);
	}
	free(dir);
	return true;
}

static void stamp_add(place_t *c, const char *path, const struct stat *st)
{
	if (c->stamp_count == c->stamp_room)
	{
		const int room = c->stamp_room ? c->stamp_room * 2 : 16;
		stamp_t *grown = (stamp_t *)realloc(c->stamps, (size_t)room * sizeof(*grown));
		if (!grown)
		{
			c->settled = false;
			return;
		}
		c->stamps = grown;
		c->stamp_room = room;
	}
	stamp_t *t = &c->stamps[c->stamp_count];
	if (!(t->path = strdup(path)))
	{
		c->settled = false;
		return;
	}
	t->present = st != NULL;
	t->mtime = st ? time_of(st) : 0;
	t->size = st ? (uint64_t)st->st_size : 0;
	if (st && t->mtime > c->scanned - SETTLED_NS)
		c->settled = false;
	c->stamp_count++;
}

/* whether every file and directory the place's scan looked at is as it was */
static bool stamps_hold(const place_t *c)
{
	if (!c->settled)
		return false;
	for (int n = 0; n < c->stamp_count; n++)
	{
		const stamp_t *t = &c->stamps[n];
		struct stat st;
		const bool present = stat(t->path, &st) == 0;
		if (present != t->present || (present && (time_of(&st) != t->mtime || (uint64_t)st.st_size != t->size)))
			return false;
	}
	return true;
}

/* the files' CRCs as last read, by path, size and time: one file is read once however many places hold it */
typedef struct crc_memo
{
	char *path;
	int64_t mtime;
	uint64_t size;
	uint32_t crc;
} crc_memo_t;
static crc_memo_t *crcs;
static int crc_count, crc_room;
static std::mutex crc_lock;

static bool crc_known(const char *path, const struct stat *st, uint32_t *crc)
{
	std::lock_guard<std::mutex> held(crc_lock);
	for (int n = 0; n < crc_count; n++)
		if (!strcmp(crcs[n].path, path))
		{
			if (crcs[n].mtime != time_of(st) || crcs[n].size != (uint64_t)st->st_size)
				return false;
			*crc = crcs[n].crc;
			return true;
		}
	return false;
}

static void crc_keep(const char *path, const struct stat *st, uint32_t crc)
{
	if (time_of(st) > time_now() - SETTLED_NS)
		return;
	std::lock_guard<std::mutex> held(crc_lock);
	crc_memo_t *m = NULL;
	for (int n = 0; n < crc_count && !m; n++)
		if (!strcmp(crcs[n].path, path))
			m = &crcs[n];
	if (!m)
	{
		if (crc_count == crc_room)
		{
			const int room = crc_room ? crc_room * 2 : 64;
			crc_memo_t *grown = (crc_memo_t *)realloc(crcs, (size_t)room * sizeof(*grown));
			if (!grown)
				return;
			crcs = grown;
			crc_room = room;
		}
		char *copy = strdup(path);
		if (!copy)
			return;
		m = &crcs[crc_count++];
		m->path = copy;
	}
	m->mtime = time_of(st);
	m->size = (uint64_t)st->st_size;
	m->crc = crc;
}

static bool file_crc(const char *path, uint32_t *crc_out)
{
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return false;
	enum { CHUNK = 1 << 20 };
	uint8_t *buf = (uint8_t *)malloc(CHUNK);
	if (!buf)
	{
		fclose(fp);
		return false;
	}
	uLong crc = crc32(0, NULL, 0);
	size_t got;
	while ((got = fread(buf, 1, CHUNK, fp)) > 0)
		crc = crc32(crc, buf, (uInt)got);
	const bool ok = !ferror(fp);
	fclose(fp);
	free(buf);
	*crc_out = (uint32_t)crc;
	return ok;
}

static void scan_file(place_t *c, const char *path, const struct stat *st)
{
	uint32_t crc;
	const uint64_t size = (uint64_t)st->st_size;
	if (!size_is_known(size))
		return;
	if (!crc_known(path, st, &crc))
	{
		if (!file_crc(path, &crc))
			return;
		crc_keep(path, st, crc);
	}
	int indices[4];
	const int found = image_indices(crc, size, indices, 4);
	for (int k = 0; k < found; k++)
		record(c, indices[k], path, false, 0, 0, (uint32_t)size, 0);
}

static bool ends_zip(const char *name)
{
	const size_t len = strlen(name);
	return len > 4 && !strcasecmp(name + len - 4, ".zip");
}

static int name_compare(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void scan_dir(place_t *c, const char *path, int depth)
{
	struct stat dir_st;
	stamp_add(c, path, stat(path, &dir_st) == 0 ? &dir_st : NULL);
	DIR *d = opendir(path);
	if (!d)
	{
		c->settled = false;
		return;
	}
	char **names = NULL;
	size_t count = 0, room = 0;
	const struct dirent *de;
	while ((de = readdir(d)))
	{
		if (de->d_name[0] == '.')
			continue;
		if (count == room)
		{
			room = room ? room * 2 : 64;
			char **grown = (char * *)(char * *)realloc(names, room * sizeof(*names));
			if (!grown)
				break;
			names = grown;
		}
		if (!(names[count] = strdup(de->d_name)))
			break;
		count++;
	}
	closedir(d);
	if (names)
		qsort(names, count, sizeof(*names), name_compare);
	for (size_t n = 0; n < count; n++)
	{
		char child[PATH_LEN];
		struct stat st;
		snprintf(child, sizeof(child), "%s/%s", path, names[n]);
		if (stat(child, &st) == 0)
		{
			if (S_ISREG(st.st_mode))
			{
				stamp_add(c, child, &st);
				if (!ends_zip(names[n]) || !scan_zip(c, child))
					scan_file(c, child, &st);
			}
			else if (S_ISDIR(st.st_mode) && depth > 0)
				scan_dir(c, child, depth - 1);
		}
		free(names[n]);
	}
	free(names);
}

/* the places, each scanned once and kept while it is unchanged: every call that reads them holds the lock, as a player may load on one thread while
 * its window asks after every model's set on another */
#define PLACES 64
static place_t places[PLACES];
static unsigned place_clock;
static atomic_flag place_lock = ATOMIC_FLAG_INIT;

static void hold(void)
{
	while (atomic_flag_test_and_set_explicit(&place_lock, memory_order_acquire))
		;
}

static void release(void)
{
	atomic_flag_clear_explicit(&place_lock, memory_order_release);
}

static void place_clear(place_t *c)
{
	for (int n = 0; n < IMAGE_COUNT; n++)
		free(c->found[n]);
	for (int n = 0; n < c->stamp_count; n++)
		free(c->stamps[n].path);
	free(c->stamps);
	memset(c, 0, sizeof(*c));
}

/* a place as it is now: kept from its last scan while nothing it looked at has changed, else scanned again (into the
 * slot used least lately, where it is new) */
static const place_t *place_get(const char *path)
{
	place_t *c = NULL;
	for (int n = 0; n < PLACES && !c; n++)
		if (places[n].built && !strcmp(places[n].path, path))
			c = &places[n];
	if (c && stamps_hold(c))
	{
		c->used = ++place_clock;
		return c;
	}
	if (!c)
	{
		c = &places[0];
		for (int n = 1; n < PLACES; n++)
			if (!places[n].built || (c->built && places[n].used < c->used))
				c = &places[n];
	}
	place_clear(c);
	snprintf(c->path, sizeof(c->path), "%s", path);
	c->built = true;
	c->settled = true;
	c->scanned = time_now();
	c->used = ++place_clock;
	struct stat st;
	const bool present = stat(path, &st) == 0;
	if (present && S_ISDIR(st.st_mode))
		scan_dir(c, path, 1);
	else
	{
		stamp_add(c, path, present ? &st : NULL);
		if (present && S_ISREG(st.st_mode) && (!ends_zip(path) || !scan_zip(c, path)))
			scan_file(c, path, &st);
	}
	return c;
}

/* what the directory and the usual places hold, each image from the first of them that has it */
typedef struct view
{
	const found_t *found[IMAGE_COUNT];
} view_t;

static void view_add(view_t *v, const char *path)
{
	if (!path || !path[0])
		return;
	const place_t *c = place_get(path);
	for (int n = 0; n < IMAGE_COUNT; n++)
		if (!v->found[n] && c->found[n])
			v->found[n] = c->found[n];
}

static int find_program(const view_t *v, const model_def_t *d, const stand_in_t *s);
static bool pair_taken(const view_t *v, const model_def_t *d, const stand_in_t *s, int image, int *even, int *odd);
static bool check(const view_t *v, const model_def_t *d, const stand_in_t *s, char *text, size_t size);

/* the places a view is of: the directory given, then the usual ones */
#define VIEW_PLACES 5
static int view_places(const char *dir, char out[VIEW_PLACES][PATH_LEN])
{
	int count = 0;
	if (dir && dir[0] && snprintf(out[count], PATH_LEN, "%s", dir) < PATH_LEN)
		count++;
	if (scgui_roms_dir(out[count], PATH_LEN, false) && (count == 0 || strcmp(out[count], out[0])))
		count++;
	const char *home = getenv("HOME");
	if (home && snprintf(out[count], PATH_LEN, "%s/.mame/roms", home) < PATH_LEN)
		count++;
#ifdef _WIN32
	/* Wine passes no HOME; it names the Unix home as \??\Z:\home\... instead */
	const char *wine = getenv("WINEHOMEDIR");
	if (wine && snprintf(out[count], PATH_LEN, "%s/.mame/roms", strncmp(wine, "\\??\\", 4) ? wine : wine + 4) < PATH_LEN)
		count++;
	const char *profile = getenv("USERPROFILE");
	if (profile && snprintf(out[count], PATH_LEN, "%s/.mame/roms", profile) < PATH_LEN)
		count++;
#endif
	return count;
}

static void view_of(view_t *v, const char *dir)
{
	memset(v, 0, sizeof(*v));
	char paths[VIEW_PLACES][PATH_LEN];
	const int count = view_places(dir, paths);
	for (int n = 0; n < count; n++)
		view_add(v, paths[n]);
}

/* ---------------------------------------------------------------- the sets remembered */

/* a set as a load took it from a directory: the images read and each one's file as it was then */
#define MEMOS 8
#define MEMO_IMAGES (6 + SCEMU_WAVE_CHIPS)
struct memo_image
{
	int index;
	found_t found;
	int64_t mtime;
	uint64_t size;
};

typedef struct memo
{
	bool live;
	char model[16], dir[PATH_LEN];
	int count;
	struct memo_image image[MEMO_IMAGES];
} memo_t;

static memo_t memos[MEMOS];
static int memo_next;
static memo_t *recording;

static bool stamp_of(const char *path, int64_t *mtime, uint64_t *size)
{
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
		return false;
	*mtime = (int64_t)st.st_mtime;
	*size = (uint64_t)st.st_size;
	return true;
}

static memo_t *memo_of(const char *model, const char *dir)
{
	for (int n = 0; n < MEMOS; n++)
		if (memos[n].live && !strcmp(memos[n].model, model) && !strcmp(memos[n].dir, dir ? dir : ""))
			return &memos[n];
	return NULL;
}

static void memo_keep(const memo_t *m)
{
	memo_t *to = memo_of(m->model, m->dir);
	if (!to)
	{
		to = &memos[memo_next];
		memo_next = (memo_next + 1) % MEMOS;
	}
	*to = *m;
	to->live = true;
}

/* an image read, noted for the set being remembered; one that cannot be noted leaves the set unremembered */
static void memo_note(int index, const found_t *f)
{
	memo_t *m = recording;
	if (!m || m->count < 0)
		return;
	struct memo_image *i = m->count < MEMO_IMAGES ? &m->image[m->count] : NULL;
	if (!i || strchr(f->path, '\n') || !stamp_of(f->path, &i->mtime, &i->size))
	{
		m->count = -1;
		return;
	}
	i->index = index;
	i->found = *f;
	m->count++;
}

/* The view of a set remembered, in place of looking through its places: where they have not been looked through
 * yet, its files are as they were and it is the set asked for still.  One whose files have changed is forgotten. */
static bool view_remembered(view_t *v, const model_def_t *d, const char *dir, const stand_in_t *s)
{
	memo_t *m = memo_of(d->name, dir);
	if (!m)
		return false;
	char paths[VIEW_PLACES][PATH_LEN];
	const int count = view_places(dir, paths);
	bool looked = count > 0;
	for (int n = 0; n < count && looked; n++)
	{
		looked = false;
		for (int k = 0; k < PLACES && !looked; k++)
			looked = places[k].built && !strcmp(places[k].path, paths[n]);
	}
	if (looked)
		return false;
	memset(v, 0, sizeof(*v));
	for (int n = 0; n < m->count; n++)
	{
		int64_t mtime;
		uint64_t size;
		if (!stamp_of(m->image[n].found.path, &mtime, &size) || mtime != m->image[n].mtime || size != m->image[n].size)
		{
			m->live = false;
			return false;
		}
		v->found[m->image[n].index] = &m->image[n].found;
	}
	if (s->version && !s->program)
	{
		const int program = find_program(v, d, s);
		int even, odd;
		const char *version = pair_taken(v, d, s, program, &even, &odd) ? (s->even ? NULL : IMAGES[even].version)
		                      : program >= 0 ? IMAGES[program].version : NULL;
		if (!version || strcmp(version, s->version))
			return false;
	}
	return check(v, d, s, NULL, 0);
}

/* the CRCs of the loose files under `path` (a folder one level deep, or a file) read into the memo, the places not
 * held */
static void warm_path(const char *path, int depth)
{
	struct stat st;
	if (stat(path, &st) != 0)
		return;
	if (S_ISREG(st.st_mode))
	{
		uint32_t crc;
		if (!ends_zip(path) && size_is_known((uint64_t)st.st_size) && !crc_known(path, &st, &crc) && file_crc(path, &crc))
			crc_keep(path, &st, crc);
		return;
	}
	DIR *d = S_ISDIR(st.st_mode) ? opendir(path) : NULL;
	if (!d)
		return;
	for (const struct dirent *de; (de = readdir(d));)
	{
		if (de->d_name[0] == '.')
			continue;
		char child[PATH_LEN];
		snprintf(child, sizeof(child), "%s/%s", path, de->d_name);
		struct stat cs;
		if (stat(child, &cs) == 0 && (S_ISREG(cs.st_mode) || (S_ISDIR(cs.st_mode) && depth > 0)))
			warm_path(child, depth - 1);
	}
	closedir(d);
}

void roms_warm(const char *dir)
{
	char paths[VIEW_PLACES][PATH_LEN];
	const int count = view_places(dir, paths);
	for (int n = 0; n < count; n++)
		warm_path(paths[n], 1);
}

void roms_rescan(void)
{
	hold();
	for (int n = 0; n < PLACES; n++)
		place_clear(&places[n]);
	for (int n = 0; n < MEMOS; n++)
		memos[n].live = false;
	release();
}

/* ---------------------------------------------------------------- reading */

static void *read_whole(const char *path, size_t want)
{
	FILE *fp = fopen(path, "rb");
	if (!fp)
		return NULL;
	uint8_t *data = (uint8_t *)malloc(want ? want : 1);
	const size_t got = data ? fread(data, 1, want, fp) : 0;
	const bool extra = fgetc(fp) != EOF;
	fclose(fp);
	if (!data || got != want || extra)
	{
		free(data);
		return NULL;
	}
	return data;
}

static void *read_zip_entry(const found_t *f)
{
	FILE *fp = fopen(f->path, "rb");
	if (!fp)
		return NULL;
	uint8_t head[30];
	if (fseek(fp, (long)f->offset, SEEK_SET) != 0 || fread(head, 1, 30, fp) != 30 || rd32(head) != 0x04034b50
	    || fseek(fp, (long)f->offset + 30 + rd16(head + 26) + rd16(head + 28), SEEK_SET) != 0)
	{
		fclose(fp);
		return NULL;
	}
	uint8_t *out = (uint8_t *)malloc(f->usize ? f->usize : 1);
	if (!out)
	{
		fclose(fp);
		return NULL;
	}
	if (f->method == 0)
	{
		const bool ok = f->csize == f->usize && fread(out, 1, f->usize, fp) == f->usize;
		fclose(fp);
		if (!ok)
		{
			free(out);
			return NULL;
		}
		return out;
	}
	uint8_t *in = (uint8_t *)malloc(f->csize ? f->csize : 1);
	const bool got = in && fread(in, 1, f->csize, fp) == f->csize;
	fclose(fp);
	int rc = Z_DATA_ERROR;
	z_stream s;
	memset(&s, 0, sizeof(s));
	if (got && inflateInit2(&s, -MAX_WBITS) == Z_OK)
	{
		s.next_in = in;
		s.avail_in = f->csize;
		s.next_out = out;
		s.avail_out = f->usize;
		rc = inflate(&s, Z_FINISH);
		if (rc == Z_OK || rc == Z_STREAM_END)
			rc = s.total_out == f->usize ? Z_OK : Z_DATA_ERROR;
		inflateEnd(&s);
	}
	free(in);
	if (rc != Z_OK)
	{
		free(out);
		return NULL;
	}
	return out;
}

/* an image as the library takes it */
static void *image_read(const view_t *v, int index)
{
	const rom_image_t *img = &IMAGES[index];
	const found_t *f = v->found[index];
	uint8_t *data = f->in_zip ? (uint8_t *)read_zip_entry(f) : (uint8_t *)read_whole(f->path, img->size);
	if (data)
		memo_note(index, f);
	for (uint32_t n = 0; data && img->word_swapped && n + 1 < img->size; n += 2)
	{
		const uint8_t t = data[n];
		data[n] = data[n + 1];
		data[n + 1] = t;
	}
	return data;
}

/* ---------------------------------------------------------------- choosing */

/* a set's image found, the newest version where it has several */
static int find_newest(const view_t *v, int set)
{
	int best = -1;
	for (int n = 0; set != SET_NONE && n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == set && v->found[n] && (best < 0 || IMAGES[n].rank > IMAGES[best].rank))
			best = n;
	return best;
}

static int find_chip(const view_t *v, int set, int slot)
{
	for (int n = 0; n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == set && IMAGES[n].slot == slot && v->found[n])
			return n;
	return -1;
}

/* the program ROM: the version asked for where it is found, else the newest */
static int find_program(const view_t *v, const model_def_t *d, const stand_in_t *s)
{
	for (int n = 0; s->version && n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == d->program && v->found[n] && IMAGES[n].version && !strcmp(IMAGES[n].version, s->version))
			return n;
	return find_newest(v, d->program);
}

/* an interleaved pair's two halves of one version found: the version asked where both are found, else the newest */
static bool find_halves(const view_t *v, const model_def_t *d, const stand_in_t *s, int *even, int *odd)
{
	for (int pass = s->version ? 0 : 1; pass < 2; pass++)
	{
		int best = -1, partner = -1;
		for (int e = 0; d->halves != SET_NONE && e < IMAGE_COUNT; e++)
		{
			if (IMAGES[e].set != d->halves || IMAGES[e].slot != 0 || !v->found[e])
				continue;
			if (!pass && (!IMAGES[e].version || strcmp(IMAGES[e].version, s->version)))
				continue;
			for (int o = 0; o < IMAGE_COUNT; o++)
				if (IMAGES[o].set == d->halves && IMAGES[o].slot == 1 && v->found[o] && IMAGES[o].rank == IMAGES[e].rank
				    && (best < 0 || IMAGES[e].rank > IMAGES[best].rank))
				{
					best = e;
					partner = o;
				}
		}
		if (best >= 0)
		{
			*even = best;
			*odd = partner;
			return true;
		}
	}
	return false;
}

/* whether the program ROM is an interleaved pair's halves rather than the program set's image (`image`, -1 for none):
 * both halves standing in, else a pair found, taken over the image where it has the version asked and the image has
 * not, or a newer one */
static bool pair_taken(const view_t *v, const model_def_t *d, const stand_in_t *s, int image, int *even, int *odd)
{
	if (s->program || d->halves == SET_NONE)
		return false;
	if (s->even || s->odd)
		return s->even && s->odd;
	if (!find_halves(v, d, s, even, odd))
		return false;
	if (image < 0)
		return true;
	if (s->version)
	{
		const bool pair_has = IMAGES[*even].version && !strcmp(IMAGES[*even].version, s->version);
		const bool image_has = IMAGES[image].version && !strcmp(IMAGES[image].version, s->version);
		if (pair_has != image_has)
			return pair_has;
	}
	return IMAGES[*even].rank > IMAGES[image].rank;
}

/* the chips of a wave set missing, those standing in for the model's own counted as there */
static int chips_missing(const view_t *v, const wave_option_t *w, const stand_in_t *s, bool own)
{
	int missing = 0;
	for (int n = 0; n < w->count; n++)
		missing += !(own && s->chip[n]) && find_chip(v, w->set, n) < 0;
	return missing;
}

/* the wave set taken: the model's own chips where any stands in, else the first all there; -1 for none */
static int find_waves(const view_t *v, const model_def_t *d, const stand_in_t *s)
{
	if (!d->waves[0].count)
		return 0;
	if (s->chips)
		return chips_missing(v, &d->waves[0], s, true) ? -1 : 0;
	for (int n = 0; n < WAVE_OPTIONS && d->waves[n].count; n++)
		if (!chips_missing(v, &d->waves[n], s, false))
			return n;
	return -1;
}

static const char *size_text(uint64_t size, char *buf, size_t buf_size)
{
	if (size >= 0x100000 && size % 0x100000 == 0)
		snprintf(buf, buf_size, "%u MiB", (unsigned)(size / 0x100000));
	else
		snprintf(buf, buf_size, "%u KiB", (unsigned)(size / 1024));
	return buf;
}

static void append(char *buf, size_t size, size_t *at, const char *fmt, ...)
{
	if (*at >= size)
		return;
	va_list ap;
	va_start(ap, fmt);
	const int n = vsnprintf(buf + *at, size - *at, fmt, ap);
	va_end(ap);
	if (n > 0)
		*at += (size_t)n < size - *at ? (size_t)n : size - *at - 1;
}

/* a file standing in for a role, of the wrong size or not there */
static bool stand_in_bad(const char *path, uint64_t want, const char *what, char *text, size_t size, size_t *at)
{
	const int64_t got = file_size(path);
	if (got == (int64_t)want)
		return false;
	char t[16];
	if (got < 0)
		append(text, size, at, "%s%s %s is not there", *at ? "; " : "", what, path);
	else
		append(text, size, at, "%s%s %s is not a %s file", *at ? "; " : "", what, path, size_text(want, t, sizeof(t)));
	return true;
}

/* an image missing, by what it is, its name in MAME's set, its size and its CRCs */
static void say_missing(int set, int slot, char *text, size_t size, size_t *at)
{
	const rom_image_t *img = set_image(set, slot);
	char t[16];
	append(text, size, at, "%sno %s", *at ? "; " : "", img->label);
	if (img->name[0])
		append(text, size, at, " (%s", img->name);
	else
		append(text, size, at, " (");
	append(text, size, at, "%s%s, crc", img->name[0] ? ", " : "", size_text(img->size, t, sizeof(t)));
	for (int n = 0; n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == set && IMAGES[n].slot == slot)
			append(text, size, at, " %08x", IMAGES[n].crc);
	append(text, size, at, ")");
}

/* an interleaved pair's halves standing in: both of them, each of its size, and where their CRCs are known images, each
 * its own half and both of one version */
static bool halves_stand_in(const model_def_t *d, const stand_in_t *s, char *text, size_t size, size_t *at)
{
	const char *path[2] = { s->even, s->odd }, *what[2] = { "the even EPROM", "the odd EPROM" };
	if (!s->even || !s->odd)
	{
		const int given = s->even ? 0 : 1;
		append(text, size, at, "%s%s %s stands in without the %s", *at ? "; " : "", what[given], path[given],
		       given ? "even EPROM" : "odd EPROM");
		return false;
	}
	bool ok = true;
	for (int h = 0; h < 2; h++)
		ok &= !stand_in_bad(path[h], set_image(d->halves, h)->size, what[h], text, size, at);
	if (!ok)
		return false;
	int known[2] = { -1, -1 };
	for (int h = 0; h < 2; h++)
	{
		uint32_t crc;
		for (int n = 0; file_crc(path[h], &crc) && n < IMAGE_COUNT; n++)
			if (IMAGES[n].set == d->halves && IMAGES[n].crc == crc && IMAGES[n].size == set_image(d->halves, h)->size)
				known[h] = n;
		if (known[h] >= 0 && IMAGES[known[h]].slot != h)
		{
			append(text, size, at, "%s%s %s is the %s", *at ? "; " : "", what[h], path[h], IMAGES[known[h]].label);
			ok = false;
		}
	}
	if (ok && known[0] >= 0 && known[1] >= 0 && IMAGES[known[0]].rank != IMAGES[known[1]].rank)
	{
		append(text, size, at, "%sthe even EPROM %s is %s and the odd %s is %s: the two must be one version", *at ? "; " : "",
		       path[0], IMAGES[known[0]].version, path[1], IMAGES[known[1]].version);
		ok = false;
	}
	return ok;
}

/* an interleaved pair missing: the halves of its newest version not found */
static void say_halves_missing(const view_t *v, const model_def_t *d, char *text, size_t size, size_t *at)
{
	const rom_image_t *even = set_image(d->halves, 0);
	for (int h = 0; h < 2; h++)
	{
		bool found = false;
		for (int n = 0; n < IMAGE_COUNT; n++)
			found |= IMAGES[n].set == d->halves && IMAGES[n].slot == h && IMAGES[n].rank == even->rank && v->found[n];
		if (!found)
			say_missing(d->halves, h, text, size, at);
	}
	char t[16];
	append(text, size, at, " (or the two interleaved in one %s file)", size_text(set_size(d->program), t, sizeof(t)));
}

/* whether the set is all there, what is not said in text (when given) */
static bool check(const view_t *v, const model_def_t *d, const stand_in_t *s, char *text, size_t size)
{
	size_t at = 0;
	char scratch[8];
	if (!text)
	{
		text = scratch;
		size = sizeof(scratch);
	}
	*text = 0;
	bool ok = true;
	int even, odd;
	if (s->program)
		ok &= !stand_in_bad(s->program, set_size(d->program), "the program ROM", text, size, &at);
	else if (d->halves != SET_NONE && (s->even || s->odd))
		ok &= halves_stand_in(d, s, text, size, &at);
	else if (find_program(v, d, s) < 0 && !pair_taken(v, d, s, -1, &even, &odd))
	{
		if (d->halves != SET_NONE)
			say_halves_missing(v, d, text, size, &at);
		else
			say_missing(d->program, 0, text, size, &at);
		ok = false;
	}
	if (d->boot != SET_NONE && s->cpu)
		ok &= !stand_in_bad(s->cpu, set_size(d->boot), "the CPU ROM", text, size, &at);
	else if (d->boot != SET_NONE && find_newest(v, d->boot) < 0)
	{
		say_missing(d->boot, 0, text, size, &at);
		ok = false;
	}
	if (d->tone != SET_NONE && s->tone)
		ok &= !stand_in_bad(s->tone, set_size(d->tone), "the tone flash", text, size, &at);
	else if (d->tone != SET_NONE && find_newest(v, d->tone) < 0)
	{
		say_missing(d->tone, 0, text, size, &at);
		ok = false;
	}
	if (s->wave)
	{
		if (!wave_file_fits(d, (uint64_t)file_size(s->wave)))
		{
			append(text, size, &at, "%sthe wave set %s is not one of the %s's", at ? "; " : "", s->wave, scemu_model_title(d->name));
			ok = false;
		}
	}
	else
	{
		for (int n = 0; s->chips && n < d->waves[0].count; n++)
			if (s->chip[n])
				ok &= !stand_in_bad(s->chip[n], set_image(d->waves[0].set, n)->size, set_image(d->waves[0].set, n)->label,
				                    text, size, &at);
		if (find_waves(v, d, s) < 0)
		{
			for (int n = 0; n < d->waves[0].count; n++)
				if (!s->chip[n] && find_chip(v, d->waves[0].set, n) < 0)
					say_missing(d->waves[0].set, n, text, size, &at);
			ok = false;
		}
	}
	if (d->extra_wave != SET_NONE && find_newest(v, d->extra_wave) < 0)
	{
		say_missing(d->extra_wave, 0, text, size, &at);
		ok = false;
	}
	return ok;
}

/* ---------------------------------------------------------------- loading */

static void *own(roms_found_t *out, void *data)
{
	if (data)
		out->owned[out->owned_count++] = data;
	return data;
}

/* a role's image: the file standing in for it, else the one found; NULL with why */
static void *take(roms_found_t *out, const view_t *v, const char *stand_in, int index, uint32_t size, const char *what,
                  char *err, size_t err_size)
{
	void *data = own(out, stand_in ? read_whole(stand_in, size) : image_read(v, index));
	if (!data)
		snprintf(err, err_size, "cannot read the %s from %s", what, stand_in ? stand_in : v->found[index]->path);
	return data;
}

/* the program ROM as the board takes it: the file standing in for it, the image found, or an interleaved pair's halves
 * joined, the even byte first; NULL with why (err may be NULL), its version NULL for files standing in */
static void *program_read(const view_t *v, const model_def_t *d, const stand_in_t *s, size_t *size, const char **version,
                          char *err, size_t err_size)
{
	*version = NULL;
	*size = 0;
	const int image = s->program ? -1 : find_program(v, d, s);
	int even = -1, odd = -1;
	if (!pair_taken(v, d, s, image, &even, &odd))
	{
		if (!s->program && image < 0)
			return NULL;
		const size_t want = s->program ? set_size(d->program) : IMAGES[image].size;
		void *data = s->program ? read_whole(s->program, want) : image_read(v, image);
		if (!data && err)
			snprintf(err, err_size, "cannot read the program ROM from %s", s->program ? s->program : v->found[image]->path);
		if (data)
		{
			*size = want;
			*version = s->program ? NULL : IMAGES[image].version;
		}
		return data;
	}
	const size_t half = set_image(d->halves, 0)->size;
	uint8_t *e = (uint8_t *)(s->even ? read_whole(s->even, half) : image_read(v, even));
	uint8_t *o = e ? (uint8_t *)(s->odd ? read_whole(s->odd, half) : image_read(v, odd)) : NULL;
	/* an odd EPROM of half the size holds the upper half */
	if (o && odd >= 0 && !s->odd && (size_t)IMAGES[odd].size * 2 == half)
	{
		uint8_t *full = (uint8_t *)malloc(half);
		if (full)
		{
			memset(full, 0xff, half / 2);
			memcpy(full + half / 2, o, half / 2);
		}
		free(o);
		o = full;
	}
	uint8_t *joined = o ? (uint8_t *)malloc(2 * half) : NULL;
	if (joined)
		for (size_t n = 0; n < half; n++)
		{
			joined[2 * n] = e[n];
			joined[2 * n + 1] = o[n];
		}
	else if (err && !o && e)
		snprintf(err, err_size, "cannot read the odd EPROM from %s", s->odd ? s->odd : v->found[odd]->path);
	else if (err && !e)
		snprintf(err, err_size, "cannot read the even EPROM from %s", s->even ? s->even : v->found[even]->path);
	else if (err)
		snprintf(err, err_size, "out of memory");
	free(e);
	free(o);
	if (joined)
	{
		*size = 2 * half;
		*version = s->even ? NULL : IMAGES[even].version;
	}
	return joined;
}

/* the sequencer's memory after the factory's, a byte of each of its words; without it, a blank one */
static void factory_sequencer(roms_found_t *out, const view_t *v, const model_def_t *d)
{
	scemu_roms_t *r = &out->roms;
	const size_t words = set_size(d->factory_sequencer) / 2;
	uint8_t *whole = (uint8_t *)calloc(1, r->factory_ram_size + words);
	if (!whole)
		return;
	memcpy(whole, r->factory_ram, r->factory_ram_size);
	const int image = find_newest(v, d->factory_sequencer);
	uint8_t *sequencer = image < 0 ? NULL : (uint8_t *)image_read(v, image);
	for (size_t n = 0; sequencer && n < words; n++)
		whole[r->factory_ram_size + n] = sequencer[2 * n];
	free(sequencer);
	r->factory_ram = own(out, whole);
	r->factory_ram_size += words;
}

static bool load(roms_found_t *out, const view_t *v, const model_def_t *d, const stand_in_t *s, char *err, size_t err_size)
{
	memset(out, 0, sizeof(*out));
	scemu_roms_t *r = &out->roms;
	const char *version;
	if (!(r->program_rom = own(out, program_read(v, d, s, &r->program_rom_size, &version, err, err_size))))
		return false;
	snprintf(out->version, sizeof(out->version), "%s", version ? version : "");
	if (d->boot != SET_NONE)
	{
		const int boot = s->cpu ? -1 : find_newest(v, d->boot);
		r->boot_rom_size = set_size(d->boot);
		if (!(r->boot_rom = take(out, v, s->cpu, boot, (uint32_t)r->boot_rom_size, "CPU ROM", err, err_size)))
			return false;
	}
	if (d->tone != SET_NONE)
	{
		const int tone = s->tone ? -1 : find_newest(v, d->tone);
		r->tone_rom_size = set_size(d->tone);
		if (!(r->tone_rom = take(out, v, s->tone, tone, (uint32_t)r->tone_rom_size, "tone flash", err, err_size)))
			return false;
	}
	if (d->lcd)
	{
		const int lcd = find_newest(v, SET_T6963C_CG);
		if (lcd >= 0 && (r->lcd_rom = own(out, image_read(v, lcd))))
			r->lcd_rom_size = IMAGES[lcd].size;
	}
	for (int n = 0; d->factory != SET_NONE && version && n < IMAGE_COUNT; n++)
		if (IMAGES[n].set == d->factory && v->found[n] && (!IMAGES[n].version || !strcmp(IMAGES[n].version, version)) &&
			(r->factory_ram = own(out, image_read(v, n))))
		{
			r->factory_ram_size = IMAGES[n].size;
			if (d->factory_sequencer != SET_NONE)
				factory_sequencer(out, v, d);
			break;
		}
	if (s->wave)
	{
		const size_t size = (size_t)file_size(s->wave);
		void *wave = take(out, v, s->wave, -1, (uint32_t)size, "wave set", err, err_size);
		if (!wave)
			return false;
		if (d->joined)
			for (size_t n = 0, at = 0; n < (size_t)d->waves[0].count; at += r->wave_chip_size[n], n++)
			{
				r->wave_chip[n] = (const uint8_t *)wave + at;
				r->wave_chip_size[n] = set_image(d->waves[0].set, (int)n)->size;
				r->wave_chip_count = (int)n + 1;
			}
		else
		{
			r->wave_rom = wave;
			r->wave_rom_size = size;
		}
		return true;
	}
	const wave_option_t *w = &d->waves[find_waves(v, d, s)];
	for (int n = 0; n < w->count; n++)
	{
		const char *stand_in = w == &d->waves[0] ? s->chip[n] : NULL;
		const int index = stand_in ? -1 : find_chip(v, w->set, n);
		const uint32_t size = set_image(w->set, n)->size;
		if (!(r->wave_chip[n] = take(out, v, stand_in, index, size, set_image(w->set, n)->label, err, err_size)))
			return false;
		r->wave_chip_size[n] = size;
		r->wave_chip_count = n + 1;
	}
	if (w->count == 1)
	{
		r->wave_rom = r->wave_chip[0];
		r->wave_rom_size = r->wave_chip_size[0];
		r->wave_chip[0] = NULL;
		r->wave_chip_size[0] = 0;
		r->wave_chip_count = 0;
	}
	if (d->extra_wave != SET_NONE)
	{
		const int n = r->wave_chip_count;
		const int index = find_newest(v, d->extra_wave);
		if (!(r->wave_chip[n] = take(out, v, NULL, index, IMAGES[index].size, IMAGES[index].label, err, err_size)))
			return false;
		r->wave_chip_size[n] = IMAGES[index].size;
		r->wave_chip_count = n + 1;
	}
	return true;
}

void roms_free(roms_found_t *r)
{
	for (int n = 0; n < r->owned_count; n++)
		free(r->owned[n]);
	memset(r, 0, sizeof(*r));
}

bool roms_load(roms_found_t *out, const char *model, const char *dir, const scemu_rom_path_t *paths, int count,
               char *err, size_t err_size)
{
	memset(out, 0, sizeof(*out));
	const model_def_t *d = model_def(model);
	if (!d)
	{
		snprintf(err, err_size, "no ROM set is known for the %s", scemu_model_title(model));
		return false;
	}
	stand_in_t s;
	stand_ins(paths, count, &s);
	hold();
	memo_t *const m = (memo_t *)calloc(1, sizeof(*m));
	if (m)
	{
		snprintf(m->model, sizeof(m->model), "%s", d->name);
		if (snprintf(m->dir, sizeof(m->dir), "%s", dir ? dir : "") >= (int)sizeof(m->dir) || strchr(m->dir, '\n'))
			m->count = -1;
	}
	recording = m;
	view_t v;
	char why[1024];
	/* the set as remembered first; where it will not load after all, its places are looked through */
	bool ok = view_remembered(&v, d, dir, &s) && load(out, &v, d, &s, why, sizeof(why));
	if (!ok)
	{
		roms_free(out);
		memo_t *const old = memo_of(d->name, dir);
		if (old)
			old->live = false;
		if (m)
			m->count = m->count < 0 ? -1 : 0;
		view_of(&v, dir);
		ok = check(&v, d, &s, why, sizeof(why));
		if (!ok)
			snprintf(err, err_size, "the %s's ROM set: %s", scemu_model_title(model), why);
		else if (!(ok = load(out, &v, d, &s, err, err_size)))
			roms_free(out);
	}
	recording = NULL;
	if (ok && m && m->count >= 0)
		memo_keep(m);
	free(m);
	release();
	return ok;
}

bool roms_status(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, char *text, size_t size)
{
	const model_def_t *d = model_def(model);
	if (!d)
	{
		snprintf(text, size, "not emulated");
		return false;
	}
	stand_in_t s;
	stand_ins(paths, count, &s);
	hold();
	view_t v;
	bool ok = view_remembered(&v, d, dir, &s);
	if (ok && size)
		*text = 0;
	if (!ok)
	{
		view_of(&v, dir);
		ok = check(&v, d, &s, text, size);
	}
	release();
	return ok;
}

void *roms_program(const char *model, const char *dir, const scemu_rom_path_t *paths, int count, size_t *size)
{
	const model_def_t *d = model_def(model);
	if (!d)
		return NULL;
	stand_in_t s;
	stand_ins(paths, count, &s);
	hold();
	view_t v;
	if (!view_remembered(&v, d, dir, &s))
		view_of(&v, dir);
	const char *version;
	void *data = program_read(&v, d, &s, size, &version, NULL, 0);
	release();
	return data;
}

/* an interleaved pair's even half found with its odd half of the same version */
static bool pair_half(const view_t *v, const model_def_t *d, int n)
{
	if (d->halves == SET_NONE || IMAGES[n].set != d->halves || IMAGES[n].slot != 0 || !v->found[n])
		return false;
	for (int o = 0; o < IMAGE_COUNT; o++)
		if (IMAGES[o].set == d->halves && IMAGES[o].slot == 1 && IMAGES[o].rank == IMAGES[n].rank && v->found[o])
			return true;
	return false;
}

int roms_versions(const char *model, const char *dir, char (*out)[16], int max)
{
	const model_def_t *d = model_def(model);
	if (!d)
		return 0;
	hold();
	view_t v;
	view_of(&v, dir);
	int count = 0;
	for (int last = 1 << 30; count < max;)
	{
		int best = -1;
		for (int n = 0; n < IMAGE_COUNT; n++)
			if (v.found[n] && (IMAGES[n].set == d->program || pair_half(&v, d, n)) && IMAGES[n].rank < last
			    && IMAGES[n].version && IMAGES[n].version[0] && (best < 0 || IMAGES[n].rank > IMAGES[best].rank))
				best = n;
		if (best < 0)
			break;
		snprintf(out[count++], 16, "%s", IMAGES[best].version);
		last = IMAGES[best].rank;
	}
	release();
	return count;
}

int roms_roles(const char *model, scemu_rom_role_t *out, int max)
{
	static char roles[SCEMU_WAVE_CHIPS][12];
	const model_def_t *d = model_def(model);
	int count = 0;
	const rom_image_t *img;
	if (d && d->boot != SET_NONE && count < max && (img = set_image(d->boot, 0)))
	{
		scemu_rom_role_t lit = { "cpu", img->name, img->size };
		out[count++] = lit;
	}
	if (d && count < max && (img = set_image(d->program, 0)))
	{
		scemu_rom_role_t lit = { "program", img->name, img->size };
		out[count++] = lit;
	}
	for (int h = 0; d && d->halves != SET_NONE && h < 2 && count < max; h++)
		if ((img = set_image(d->halves, h)))
		{
			scemu_rom_role_t lit = { h ? "odd" : "even", img->name, img->size };
			out[count++] = lit;
		}
	const int chips = d ? d->waves[0].count : 0;
	for (int n = 0; n < chips + (d && d->extra_wave != SET_NONE) && n < SCEMU_WAVE_CHIPS && count < max; n++)
	{
		img = n < chips ? set_image(d->waves[0].set, n) : set_image(d->extra_wave, 0);
		snprintf(roles[n], sizeof(roles[n]), "wave%d", n + 1);
		scemu_rom_role_t lit = { roles[n], img->name, img->size };
		out[count++] = lit;
	}
	if (d && d->tone != SET_NONE && count < max && (img = set_image(d->tone, 0)))
	{
		scemu_rom_role_t lit = { "tone", img->name, img->size };
		out[count++] = lit;
	}
	return count;
}

int roms_in_dir(const char *model, const char *dir, scemu_rom_path_t *out, char (*store)[SCEMU_ROM_PATH_LEN], int max)
{
	scemu_rom_role_t roles[5 + SCEMU_WAVE_CHIPS];
	int n_roles = roms_roles(model, roles, 4 + SCEMU_WAVE_CHIPS);
	const model_def_t *d = model_def(model);
	for (int k = 0; d && k < WAVE_OPTIONS && d->waves[k].count; k++)
		if (d->waves[k].count == 1)
		{
			const rom_image_t *img = set_image(d->waves[k].set, 0);
			if (img && img->name[0])
			{
				scemu_rom_role_t lit = { "wave", img->name, img->size };
				roles[n_roles++] = lit;
			}
			break;
		}
	int count = 0;
	for (int n = 0; dir && n < n_roles && count < max; n++)
		if (snprintf(store[count], SCEMU_ROM_PATH_LEN, "%s/%s", dir, roles[n].name) < SCEMU_ROM_PATH_LEN && file_size(store[count]) >= 0)
		{
			scemu_rom_path_t lit = { roles[n].role, store[count] };
			out[count++] = lit;
		}
	return count;
}

void *roms_named(const char *dir, const char *name, size_t *size)
{
	void *data = NULL;
	hold();
	view_t v;
	view_of(&v, dir);
	for (int n = 0; !data && name && n < IMAGE_COUNT; n++)
		if (!strcmp(IMAGES[n].name, name) && v.found[n])
		{
			const found_t *f = v.found[n];
			data = f->in_zip ? read_zip_entry(f) : read_whole(f->path, IMAGES[n].size);
			*size = IMAGES[n].size;
		}
	release();
	return data;
}

size_t roms_found_text(const char *model, const char *dir, char *text, size_t size)
{
	size_t at = 0;
	if (size)
		*text = 0;
	hold();
	const memo_t *m = model ? memo_of(model, dir) : NULL;
	if (m)
	{
		append(text, size, &at, "set %s %s\n", m->model, m->dir);
		for (int n = 0; n < m->count; n++)
		{
			const struct memo_image *i = &m->image[n];
			const found_t *f = &i->found;
			append(text, size, &at, "rom %08x %u %lld %llu %s %u %u %u %s\n", (unsigned)IMAGES[i->index].crc,
			       (unsigned)IMAGES[i->index].size, (long long)i->mtime, (unsigned long long)i->size,
			       f->in_zip ? "zip" : "file", (unsigned)f->offset, (unsigned)f->csize, (unsigned)f->method, f->path);
		}
		/* all of it or none */
		if (at + 1 >= size)
			at = 0;
		if (size)
			text[at] = 0;
	}
	release();
	return at;
}

void roms_found_take(const char *text)
{
	memo_t *const m = (memo_t *)calloc(1, sizeof(*m));
	if (!m)
		return;
	bool open = false;
	hold();
	for (const char *at = text ? text : ""; ; )
	{
		const char *end = strchr(at, '\n');
		const size_t len = end ? (size_t)(end - at) : strlen(at);
		char line[PATH_LEN + 160];
		const bool whole = len < sizeof(line);
		snprintf(line, sizeof(line), "%.*s", (int)(whole ? len : 0), at);
		unsigned crc, size, offset, csize, method;
		long long mtime;
		unsigned long long fsize;
		char kind[8], model[16];
		int path = 0;
		const bool set = sscanf(line, "set %15s %n", model, &path) == 1 && path;
		if (set || !len || !whole)
		{
			/* a set ends: kept where every line of it was taken */
			if (open && m->count >= 0 && model_def(m->model))
				memo_keep(m);
			open = false;
		}
		if (set)
		{
			memset(m, 0, sizeof(*m));
			snprintf(m->model, sizeof(m->model), "%s", model);
			snprintf(m->dir, sizeof(m->dir), "%s", line + path);
			open = true;
		}
		else if (open && len)
		{
			path = 0;
			int indices[4];
			const int found = sscanf(line, "rom %x %u %lld %llu %7s %u %u %u %n", &crc, &size, &mtime, &fsize, kind,
			                         &offset, &csize, &method, &path) == 8 && path && line[path]
			                  ? image_indices(crc, size, indices, 4) : 0;
			if (!found || m->count < 0 || m->count + found > MEMO_IMAGES)
				m->count = -1;
			for (int k = 0; k < found && m->count >= 0; k++)
			{
				struct memo_image *i = &m->image[m->count++];
				i->index = indices[k];
				i->mtime = mtime;
				i->size = fsize;
				found_t lit = { .present = true, .in_zip = !strcmp(kind, "zip"), .offset = offset, .csize = csize,
				                      .usize = size, .method = method };
				i->found = lit;
				snprintf(i->found.path, sizeof(i->found.path), "%s", line + path);
			}
		}
		if (!end)
		{
			if (open && m->count >= 0 && model_def(m->model))
				memo_keep(m);
			break;
		}
		at = end + 1;
	}
	release();
	free(m);
}
}
