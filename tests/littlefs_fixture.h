// In-memory block adapter for the unmodified Adafruit nRF52 LittleFS C source.
// Match its 7 pages, 128-byte logical blocks and append-on-open file API.
#include <cstdio>
#include <cassert>
#include <cstring>
#include <cstdint>
#include "lfs.h"
static uint8_t disk[224][128];
static lfs_t fs;
static lfs_config cfg;

static int rd(const lfs_config *, lfs_block_t b, lfs_off_t o, void *buf,
	      lfs_size_t n)
{
	assert(b < 224 && o + n <= 128);
	memcpy(buf, disk[b] + o, n);
	return 0;
}
static int wr(const lfs_config *, lfs_block_t b, lfs_off_t o, const void *buf,
	      lfs_size_t n)
{
	assert(b < 224 && o + n <= 128);
	memcpy(disk[b] + o, buf, n);
	return 0;
}
static int erase(const lfs_config *, lfs_block_t b)
{
	assert(b < 224);
	memset(disk[b], 255, 128);
	return 0;
}
static int syncdisk(const lfs_config *)
{
	return 0;
}
enum { FILE_O_READ, FILE_O_WRITE, NSLOT = 4 };
struct Store {
	void remove(const char *p)
	{
		lfs_remove(&fs, p);
	}
	bool rename(const char *a, const char *b)
	{
		return lfs_rename(&fs, a, b) == 0;
	}
} InternalFS;
struct File {
	lfs_file_t f;
	File(Store &)
	{
	}
	bool open(const char *p, int mode)
	{
		if (lfs_file_open(&fs, &f, p,
				  mode == FILE_O_WRITE ?
					  (LFS_O_RDWR | LFS_O_CREAT) :
					  LFS_O_RDONLY))
			return false;
		if (mode == FILE_O_WRITE)
			lfs_file_seek(&fs, &f, 0, LFS_SEEK_END);
		return true;
	}
	size_t write(const uint8_t *b, size_t n)
	{
		int k = lfs_file_write(&fs, &f, b, n);
		return k < 0 ? 0 : k;
	}
	bool seek(unsigned n)
	{
		return lfs_file_seek(&fs, &f, n, LFS_SEEK_SET) >= 0;
	}
	uint32_t size()
	{
		return lfs_file_size(&fs, &f);
	}
	bool truncate(unsigned n)
	{
		return !lfs_file_truncate(&fs, &f, n);
	}
	int read(void *b, size_t n)
	{
		return lfs_file_read(&fs, &f, b, n);
	}
	void close()
	{
		lfs_file_close(&fs, &f);
	}
};
static void init()
{
	cfg.read = rd;
	cfg.prog = wr;
	cfg.erase = erase;
	cfg.sync = syncdisk;
	cfg.read_size = cfg.prog_size = cfg.block_size = 128;
	cfg.block_count = 224;
	cfg.lookahead = 128;
	memset(disk, 255, sizeof disk);
	assert(!lfs_format(&fs, &cfg));
	assert(!lfs_mount(&fs, &cfg));
}
#include <cstdlib>
extern "C" void *pvPortMalloc(size_t size)
{
	return malloc(size);
}
extern "C" void vPortFree(void *p)
{
	free(p);
}
