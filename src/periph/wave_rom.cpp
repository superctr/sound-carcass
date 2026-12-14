#include <cstdlib>
#include <cstring>
#include "periph/wave_rom.h"

namespace scemu::periph
{
using namespace scemu::core;


static const uint8_t SRJV80_LINES[19] = { 2, 0, 3, 4, 1, 9, 13, 10, 18, 17, 6, 15, 11, 16, 8, 5, 12, 7, 14 };
static const uint8_t SRX_LINES[18] = { 0, 4, 2, 3, 1, 13, 7, 12, 5, 10, 16, 9, 6, 8, 14, 17, 11, 15 };
/* the SRX permutation wired the other way round */
static const uint8_t ADDRESS_LINES_SC8850[18] = { 0, 4, 2, 3, 1, 8, 12, 6, 13, 11, 9, 16, 7, 5, 14, 17, 10, 15 };

constexpr int DESCRAMBLE_MAX_GROUPS = 4;

static void descramble_lines(uint8_t *out, const uint8_t *in, size_t size, const uint8_t *address_lines, int bits)
{
	static const uint8_t data_lines[8] = { 2, 0, 4, 5, 7, 6, 3, 1 };
	const int groups = (bits + 5) / 6;
	uint32_t address_of[DESCRAMBLE_MAX_GROUPS][64];
	uint8_t data_of[256];

	for (int part = 0; part < groups; part++)
		for (int v = 0; v < 64; v++)
		{
			uint32_t address = 0;
			for (int b = 0; b < 6 && part * 6 + b < bits; b++)
				if ((v >> b) & 1)
					address |= 1u << address_lines[part * 6 + b];
			address_of[part][v] = address;
		}
	for (int v = 0; v < 256; v++)
	{
		uint8_t data = 0;
		for (int b = 0; b < 8; b++)
			if ((v >> data_lines[b]) & 1)
				data |= 1u << b;
		data_of[v] = data;
	}

	for (size_t i = 0; i < size; i++)
	{
		size_t address = i & ~(((size_t)1 << bits) - 1);
		for (int part = 0; part < groups; part++)
			address |= address_of[part][(i >> (part * 6)) & 63];
		out[i] = data_of[in[address]];
	}
}

void wave_descramble(uint8_t *out, const uint8_t *in, size_t size, WaveWiring wiring)
{
	if (wiring == WaveWiring::SRX)
		descramble_lines(out, in, size, SRX_LINES, 18);
	else if (wiring == WaveWiring::SC8850)
		descramble_lines(out, in, size, ADDRESS_LINES_SC8850, 18);
	else
		descramble_lines(out, in, size, SRJV80_LINES, 19);
}

constexpr uint32_t mb(uint32_t n) { return n << 20; }

static const WaveDump DUMP_SC55 = { WaveWiring::SRJV80, { mb(1), mb(1), mb(1) } };
static const WaveDump DUMP_SC55MK2 = { WaveWiring::SRJV80, { mb(2), mb(1) } };
static const WaveDump DUMP_SC88 = { WaveWiring::SRX, { mb(2), mb(2), mb(2), mb(2) } };
static const WaveDump DUMP_SC88PRO = { WaveWiring::SRX, { mb(4), mb(4), mb(4), mb(4), mb(4) } };
static const WaveDump DUMP_VEGSPRO = { WaveWiring::SRX, { mb(8), mb(8), mb(4) } };
static const WaveDump DUMP_SC8820 = { WaveWiring::SC8850, { mb(16), mb(8) } };
static const WaveDump DUMP_SC8850 = { WaveWiring::SC8850, { mb(16), mb(16) } };
static const WaveDump DUMP_JV880 = { WaveWiring::SRJV80, { mb(2), mb(2) } };
static const WaveDump DUMP_JD990 = { WaveWiring::SRJV80, { mb(2), mb(2), mb(2) } };
static const WaveDump DUMP_JV1080 = { WaveWiring::SRX, { mb(2), mb(2), mb(2), mb(2) } };
static const WaveDump DUMP_XV = { WaveWiring::SRX, { mb(16), mb(16) } };

/* the SC-55s: each chip on a 2 MB select without A20; the SC-88Pro's and the VE-GS Pro's set is the first 20 MB of
 * the SC-8850's and the SC-8820's, on their wiring */
const WaveSet WAVE_SET_SC55 = { mb(6), mb(2), { &DUMP_SC55 } };
const WaveSet WAVE_SET_SC55MK2 = { mb(4), mb(2), { &DUMP_SC55MK2 } };
const WaveSet WAVE_SET_SC88 = { mb(8), 0, { &DUMP_SC88 } };
const WaveSet WAVE_SET_SC88PRO = { mb(20), 0, { &DUMP_SC88PRO, &DUMP_VEGSPRO, &DUMP_SC8850, &DUMP_SC8820 } };
const WaveSet WAVE_SET_VEGSPRO = { mb(20), 0, { &DUMP_VEGSPRO, &DUMP_SC88PRO, &DUMP_SC8850, &DUMP_SC8820 } };
const WaveSet WAVE_SET_SC8820 = { mb(24), 0, { &DUMP_SC8820 } };
const WaveSet WAVE_SET_SC8850 = { mb(32), 0, { &DUMP_SC8850 } };
const WaveSet WAVE_SET_JV880 = { mb(4), 0, { &DUMP_JV880 } };
const WaveSet WAVE_SET_JD990 = { mb(6), 0, { &DUMP_JD990 } };
const WaveSet WAVE_SET_JV1080 = { mb(8), 0, { &DUMP_JV1080 } };
const WaveSet WAVE_SET_XV = { mb(32), 0, { &DUMP_XV } };
const WaveSet WAVE_SET_SD = { mb(32), 0, { &DUMP_XV } };

static size_t dump_size(const WaveDump *d)
{
	size_t size = 0;
	for (int n = 0; n < WAVE_DUMP_CHIPS && d->chip[n]; n++)
		size += d->chip[n];
	return size;
}

static bool dump_matches(const WaveDump *d, const scemu_roms_t *roms)
{
	int n = 0;
	for (; n < WAVE_DUMP_CHIPS && d->chip[n]; n++)
		if (n >= roms->wave_chip_count || !roms->wave_chip[n] || roms->wave_chip_size[n] != d->chip[n])
			return false;
	return n == roms->wave_chip_count;
}

/* the dump the images are, as chips or descrambled; nullptr for none */
static const WaveDump *find_dump(const WaveSet *set, const scemu_roms_t *roms, bool *descrambled)
{
	*descrambled = roms->wave_chip_count == 0;
	for (int n = 0; n < WAVE_SET_DUMPS && set->dumps[n]; n++)
	{
		const WaveDump *d = set->dumps[n];
		if (*descrambled ? roms->wave_rom && roms->wave_rom_size == dump_size(d) : dump_matches(d, roms))
			return d;
	}
	return nullptr;
}

const char *WaveSet::check(const scemu_roms_t *roms) const
{
	bool descrambled;
	if (find_dump(this, roms, &descrambled))
		return nullptr;
	if (descrambled)
		return roms->wave_rom ? "the descrambled wave set has the wrong size" : "no wave ROMs";
	return "the wave ROMs do not make a set";
}

const uint8_t *WaveSet::take(const scemu_roms_t *roms, uint8_t **owned) const
{
	*owned = nullptr;
	bool descrambled;
	const WaveDump *d = find_dump(this, roms, &descrambled);
	if (!d)
		return nullptr;
	// always a copy: the caller may free roms once the machine is made (scemu_open_files does), and the Sound
	// Canvas boards keep this image for the machine's life
	if (!(*owned = static_cast<uint8_t *>(malloc(size))))
		return nullptr;
	size_t at = 0, from = 0;
	for (int n = 0; n < WAVE_DUMP_CHIPS && d->chip[n] && at < size; n++)
	{
		const size_t chip = d->chip[n];
		const size_t piece = chip < size - at ? chip : size - at;
		if (descrambled)
			memcpy(*owned + at, static_cast<const uint8_t *>(roms->wave_rom) + from, piece);
		else
			wave_descramble(*owned + at, static_cast<const uint8_t *>(roms->wave_chip[n]), piece, d->wiring);
		from += chip;
		const size_t span = select ? select : piece;
		for (size_t fill = piece; fill < span; fill += piece)
			memcpy(*owned + at + fill, *owned + at, piece);
		at += span;
	}
	return *owned;
}

uint64_t wave_hash_add(uint64_t h, const void *data, size_t size)
{
	const uint8_t *p = static_cast<const uint8_t *>(data);
	for (size_t n = 0; n + 8 <= size; n += 8)
	{
		uint64_t v;
		memcpy(&v, p + n, 8);
		h = (h ^ v) * 0x100000001b3ull;
	}
	for (size_t n = size & ~(size_t)7; n < size; n++)
		h = (h ^ p[n]) * 0x100000001b3ull;
	return h ^ (uint64_t)size;
}

void wave_map_selects(Space *space, const uint8_t *image, size_t size, uint32_t piece)
{
	for (size_t at = 0, n = 0; at < size; at += piece, n++)
		space->map_memory(n << 24, 1u << 24, image + at, size - at < piece ? size - at : piece);
}

bool wave_map_board(Space *space, uint32_t first, uint32_t cells, uint8_t *image, size_t size, bool srx)
{
	if (srx)
	{
		uint16_t *words = reinterpret_cast<uint16_t *>(image);
		for (size_t n = 0; n < size / 2; n++)
			words[n] = image[2 * n] | (image[2 * n + 1] << 8);
		return space->map_memory(first, cells, words, size / 2, false);
	}
	const Space::Region region = { first, cells, image, (uint32_t)size, 8, nullptr, nullptr, nullptr, nullptr };
	return space->map(&region);
}
}
