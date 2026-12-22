
static bool direct(const char *p, const void *data, int n)
{
	File f(InternalFS);
	if (!f.open(p, FILE_O_WRITE))
		return false;
	bool ok = f.write((const uint8_t *)data, n) == size_t(n);
	f.close();
	return ok;
}
static bool oldSave(const char *dest, const void *data, size_t len)
{
	InternalFS.remove("/radio.tmp");
	File f(InternalFS);
	if (!f.open("/radio.tmp", FILE_O_WRITE))
		return false;
	auto n = f.write((const uint8_t *)data, len);
	f.close();
	if (n == len && InternalFS.rename("/radio.tmp", dest))
		return true;
	InternalFS.remove("/radio.tmp");
	return false;
}
static void remount()
{
	assert(!lfs_unmount(&fs));
	assert(!lfs_mount(&fs, &cfg));
	sessionVolume::inspect(&fs);
}
static void verify(const char *name, const uint8_t *expected, unsigned len)
{
	uint8_t b[2500];
	File f(InternalFS);
	assert(f.open(name, FILE_O_READ) && f.size() == len);
	assert(f.read(b, len) == (int)len && !memcmp(b, expected, len));
	f.close();
}
static void exercise(bool old)
{
	init();
	memset(g_lastSession, 0, LS_RECORD_LEN);
	archive = {};
	uint8_t temp[sizeof archive] = {};
	for (unsigned i = 0; i < sizeof temp; i++)
		temp[i] = i;
	assert(direct("/cfg.bin", temp, 200));
	assert(direct("/paddles.bin", temp, 68));
	assert(direct("/bonds.bin", temp, 100));
	g_lastSession[0] = 5;
	assert(direct(sessionFile, g_lastSession, 158));
	remount();
	assert(sessionVolume::state == sessionVolume::Healthy);
	if (old) {
		// Four existing names put the temporary entry at the end
		// of the directory. The longer archive name forces a split.
		assert(oldSave(archiveFile, temp, sizeof archive));
		uint8_t strandedRun[LS_RECORD_LEN] = {};
		assert(captureSession(strandedRun, 0, 70));
		assert(!oldSave(sessionFile, strandedRun, LS_RECORD_LEN));
		{
			unsigned char before[sizeof disk];
			memcpy(before, disk, sizeof disk);
			remount();
			assert(!memcmp(before, disk, sizeof disk));
			assert(sessionVolume::state ==
			       sessionVolume::Recovered);
			verify(sessionFile, g_lastSession, 158);
			assert(!memcmp(sessionVolume::stranded, strandedRun,
				       LS_RECORD_LEN));
			puts("Reproduced stale session and recognized split directory");
			// A valid metadata checksum alone is insufficient. An
			// unrelated malformed entry must not trigger recovery.
			auto raw = disk[sessionVolume::target];
			raw[31] = 'x';
			uint32_t crc = ~radioCrc(raw, 40);
			memcpy(raw + 40, &crc, 4);
			remount();
			assert(sessionVolume::state == sessionVolume::ReadOnly);
			assert(!sessionVolume::stranded[0]);
			memcpy(disk, before, sizeof disk);
			remount();
			assert(sessionVolume::state ==
			       sessionVolume::Recovered);
		}
	}
	for (unsigned i = 0; i < 80; i++) {
		g_usbMode = i % (MODE_MAX + 1);
		queueSwitchSummary(0, 18 + i);
		now += 2200;
		bootSafetyTask(sessionPending);
		saveSwitchSummary();
		assert(saveState == SaveState::Verified &&
		       g_lastSession[2] == 18 + i);
		assert(g_lastSession[LS_SNAPSHOT_LEN + 7] ==
		       (0xa0 | g_usbMode));
		if (i)
			assert(archive.data[0][LS_SNAPSHOT_LEN + 7] ==
			       (0xa0 | ((i - 1) % (MODE_MAX + 1))));
		remount();
		assert(sessionVolume::state == sessionVolume::Healthy);
		verify(sessionFile, g_lastSession, LS_RECORD_LEN);
		verify(archiveFile, (const uint8_t *)&archive, sizeof archive);
		verify("/cfg.bin", temp, 200);
		verify("/paddles.bin", temp, 68);
		verify("/bonds.bin", temp, 100);
	}
	assert(!lfs_unmount(&fs));
}
int main()
{
	exercise(false);
	exercise(true);
	puts("160 session writes, remounts, archives and unchanged user files passed");
}
