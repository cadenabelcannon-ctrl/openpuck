#pragma once

// Adafruit LittleFS v1 can leave a split directory containing only a
// fragment of "previous.bin" followed by an embedded radio.tmp entry.
// The metadata CRC passes but the allocator follows the bogus file head.
// Present just this terminal block as empty in RAM. The next normal
// directory append commits through LittleFS's own alternating pair.
namespace sessionVolume
{
enum State : uint8_t { Healthy, Recovered, ReadOnly };
static State state;
static const lfs_config *original;
static lfs_config view;
static uint32_t target;
static uint8_t fragment[44];

static int readBlock(const lfs_config *, uint32_t block, uint32_t off,
		     void *data, uint32_t size)
{
	int rc = original->read(original, block, off, data, size);
	if (!rc && block == target && !off && size == 128 &&
	    !memcmp(data, fragment, sizeof fragment)) {
		auto p = static_cast<uint8_t *>(data);
		uint32_t length = 20;
		memcpy(p + 4, &length, 4);
		uint32_t crc = ~radioCrc(p, 16);
		memcpy(p + 16, &crc, 4);
	}
	return rc;
}

static int checkBlock(void *ctx, uint32_t block)
{
	auto &remaining = *static_cast<unsigned *>(ctx);
	if (block >= 224 || !remaining)
		return LFS_ERR_CORRUPT;
	--remaining;
	return 0;
}

static bool valid(lfs_t *fs)
{
	unsigned remaining = 224;
	return lfs_traverse(fs, checkBlock, &remaining) == 0;
}

static bool knownFragment(lfs_t *fs)
{
	lfs_dir_t dir;
	if (lfs_dir_open(fs, &dir, "/"))
		return false;
	lfs_info info;
	bool found = false;
	for (unsigned i = 0; i < 224 && lfs_dir_read(fs, &dir, &info) > 0;
	     ++i) {
		if (dir.d.size == 44 && dir.off == 45 &&
		    dir.d.tail[0] == UINT32_MAX &&
		    dir.d.tail[1] == UINT32_MAX) {
			target = dir.pair[0];
			found = true;
			break;
		}
	}
	lfs_dir_close(fs, &dir);
	uint8_t raw[128];
	if (!found || target >= 224 ||
	    fs->cfg->read(fs->cfg, target, 0, raw, sizeof raw))
		return false;
	const uint8_t prefix[] = { 0x11, 8, 0, 0x11, 8, 0, 9 };
	if (memcmp(raw + 16, prefix, sizeof prefix) ||
	    memcmp(raw + 31, "radio.tmp", 9) || ~radioCrc(raw, 44) != 0)
		return false;
	memcpy(fragment, raw, sizeof fragment);
	return true;
}

static uint8_t stranded[LS_RECORD_LEN];

static uint32_t word(const uint8_t *p)
{
	uint32_t value;
	memcpy(&value, p, sizeof value);
	return value;
}

// A failed second rename can leave the 602-byte shutdown record behind
// the invalid entry. Follow only the five expected LittleFS v1 blocks.
// Never expose data shared with another file or promote it to Latest.
static int markUsed(void *used, uint32_t block)
{
	if (block >= 224)
		return LFS_ERR_CORRUPT;
	static_cast<bool *>(used)[block] = true;
	return 0;
}
static void recover(lfs_t *fs)
{
	static_assert(LS_RECORD_LEN == 602, "LittleFS v1 snapshot layout");
	if (word(fragment + 27) != LS_RECORD_LEN)
		return;
	bool used[224] = {};
	if (lfs_traverse(fs, markUsed, used))
		return;
	const unsigned start[] = { 0, 128, 252, 372, 496, 602 };
	const unsigned skip[] = { 0, 4, 8, 4, 12 };
	uint32_t blocks[5], block = word(fragment + 23);
	uint32_t back2 = 0, back4 = 0, mid = 0;
	uint8_t raw[128];
	for (int i = 4; i >= 0; --i) {
		if (block < 2 || block >= 224 || used[block] ||
		    original->read(original, block, 0, raw, sizeof raw))
			return;
		used[block] = true;
		blocks[i] = block;
		if (i == 4) {
			back2 = word(raw + 4);
			back4 = word(raw + 8);
		}
		if (i == 2)
			mid = word(raw + 4);
		// The record version is the validity flag. Set it last.
		if (!i && raw[0] != 8)
			return;
		const unsigned first = i ? 0 : 1;
		memcpy(stranded + start[i] + first, raw + skip[i] + first,
		       start[i + 1] - start[i] - first);
		block = word(raw);
	}
	const auto trace = stranded + LS_SNAPSHOT_LEN;
	const auto timeline = stranded + LS_V7_LEN;
	if (back2 == blocks[2] && back4 == blocks[0] && mid == blocks[0] &&
	    stranded[1] < 4 && stranded[2] <= 100 && trace[0] == 4 &&
	    trace[1] <= 8 && stranded[LS_V6_LEN] == 1 && timeline[0] == 1 &&
	    timeline[1] == 1 && timeline[2] == 42)
		stranded[0] = 8;
}

static void inspect(lfs_t *fs)
{
	if (!fs || !fs->cfg || fs->cfg->block_size != 128 ||
	    fs->cfg->block_count != 224 || fs->cfg->read_size != 128 ||
	    fs->cfg == &view)
		return;
	state = Healthy;
	stranded[0] = 0;
	if (valid(fs))
		return;
	original = fs->cfg;
	view = *original;
	fs->cfg = &view;
	if (knownFragment(fs)) {
		view.read = readBlock;
		fs->rcache.block = UINT32_MAX;
		if (valid(fs)) {
			state = Recovered;
			recover(fs);
			return;
		}
	}
	// Leave an unrecognized damaged volume intact for backup. Refuse
	// allocations before they can follow an out-of-range block pointer.
	state = ReadOnly;
	fs->cfg = original;
	fs->rcache.block = UINT32_MAX;
}
}
