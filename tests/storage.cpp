#include <cstring>
#include <cstdio>
#include <cassert>
#include <map>
#include <string>
#include <vector>
#include "config.h"
#include "radio_memory.h"
#include "link_stats.h"
#include "fault_diag.h"

bool storageWritable()
{
	return true;
}
#ifdef WITH_LITTLEFS
#include "littlefs_fixture.h"
#else
using Bytes = std::vector<uint8_t>;
enum { FILE_O_READ, FILE_O_WRITE, NSLOT = 4 };
struct Store {
	std::map<std::string, Bytes> files;
	void remove(std::string p)
	{
		files.erase(p);
	}
} InternalFS;
static bool shortWrite, failArchive, wrongData;
struct File {
	std::string path;
	size_t pos = 0;
	explicit File(Store &)
	{
	}
	bool open(std::string p, int mode)
	{
		path = p;
		pos = 0;
		if (mode == FILE_O_WRITE && failArchive && p == "/previous.bin")
			return false;
		return mode == FILE_O_WRITE || InternalFS.files.count(p);
	}
	bool seek(size_t n)
	{
		pos = n;
		return true;
	}
	size_t size()
	{
		return InternalFS.files[path].size();
	}
	bool truncate(size_t n)
	{
		InternalFS.files[path].resize(n);
		return true;
	}
	size_t write(const uint8_t *p, size_t n)
	{
		if (shortWrite)
			return 0;
		InternalFS.files[path] = Bytes(p, p + n);
		return n;
	}
	int read(void *p, size_t n)
	{
		auto &v = InternalFS.files.at(path);
		n = std::min(n, v.size() - pos);
		memcpy(p, v.data() + pos, n);
		pos += n;
		if (wrongData && n)
			static_cast<uint8_t *>(p)[0] ^= 1;
		return n;
	}
	void close()
	{
	}
};
#endif
#define INPUT_IDLE_QUIET_MS 2000u
static bool online, playing;
static uint8_t reason = RR_POWERON;
uint8_t faultDiagReason()
{
	return reason;
}
static bool dwt_enabled()
{
	return false;
}
static uint32_t now;
static uint32_t millis()
{
	return now;
}
static bool inputIdleQuiet()
{
	return !playing;
}
static bool anySlotLinkUp()
{
	return online;
}
uint8_t g_usbMode = MODE_SW_PRO, g_lastSession[LS_RECORD_LEN];
void linkStatsSnapshot(uint8_t *p, uint8_t k, uint8_t ch, bool)
{
	p[1] = k;
	p[2] = ch;
}
void linkStatsTrace(uint8_t *p, uint8_t)
{
	p[0] = 4;
}
void link5Report(uint8_t *p)
{
	p[0] = 1;
}
uint8_t pollEngineStatus()
{
	return 3;
}
void radioExport(RadioMemory &m)
{
	m = radioMemory;
	m.version = 1;
	m.seal();
}
uint8_t g_channelLock;
static bool writable = true;
bool saveCfg()
{
	return writable;
}
#include "radio_storage.h"

#ifdef WITH_LITTLEFS
#include "session_volume.h"
#include "littlefs_replay.h"
#else
static void modeCoverage()
{
	static_assert(LS_RECORD_LEN == 602, "preserve v8 archive layout");
	const unsigned tag = LS_SNAPSHOT_LEN + 7;
	uint8_t buf[LS_RECORD_LEN] = {};
	// A pre-Link14 Switch run has no tag. Rotating it must not stamp it
	// with the mode of the next controller session.
	g_lastSession[0] = 8;
	g_lastSession[tag] = 0;
	auto &sched = transport::scheduler();
	for (unsigned mode = 0; mode <= MODE_MAX; ++mode) {
		g_usbMode = mode;
		uint8_t ext[10] = { 52, 1, 1, 0, POLL_CONTROL, 31, 0 };
		RadioSettings saved = {};
		saved.schema = 1;
		saved.length = sizeof saved;
		saved.engine = POLL_ASYNC;
		saved.rescue = 1;
		saved.lockChannel = 74;
		saved.reserved[0] = 0xc2;
		saved.checksum =
			radioCrc(&saved, offsetof(RadioSettings, checksum));
		loadRadioSettings(saved, false, ext, -1);
		assert(pollMode(settings.engine) == POLL_ASYNC &&
		       cfgExtRead(CFG_EXT_ENGINE) == 255);
		loadRadioSettings(saved, false, ext, sizeof ext);
		assert(settings.engine == POLL_CONTROL && settings.rescue == 0);
		assert(!configuredChannelLock() && crcPolicy() == 1);
		auto bad = saved;
		bad.checksum ^= 1;
		loadRadioSettings(bad, true, ext, sizeof ext);
		assert(settings.engine == POLL_CONTROL && settings.rescue == 0);
		loadRadioSettings(saved, true, ext, sizeof ext);
		assert(!memcmp(&settings, &saved, sizeof saved));
		assert(configuredChannelLock() == 74 && crcPolicy() == 2);
		online = true;
		assert(!setCrcPolicy(1) && !setChannelLock(0));
		online = false;
		assert(setCrcPolicy(1) && setChannelLock(0));
		// Three hardware faults trigger a single rescue boot. D-only
		// and explicit A do not arm recovery.
		sched.rescue = true;
		sched.reset();
		radioBoot();
		radioStartSafety();
		assert(!sched.tripped);
		for (unsigned i = 0; i < 3; ++i)
			sched.fault(4);
		bootSafetyTask(false);
		assert(armedForBoot);
		sched.reset();
		radioBoot();
		radioStartSafety();
		assert(sched.tripped && sched.reason == 6);
		sched.reset();
		radioBoot();
		radioStartSafety();
		assert(!sched.tripped);
		sched.rescue = false;
		current.polls = 2500;
		bootSafetyTask(false);
		assert(!armedForBoot);
		sched.rescue = true;
		settings.engine = POLL_CONTROL;
		bootSafetyTask(false);
		assert(!armedForBoot);
		settings.engine = POLL_ASYNC;

		assert(captureSession(buf, 2, 74) && buf[1] == 2 &&
		       buf[tag] == (0xa0 | mode));
		assert(!captureSession(buf, NSLOT, 74));
		queueSwitchSummary(2, 74);
		assert(!setCrcPolicy(2) && !setChannelLock(74));
		now += 1100;
		saveSwitchSummary();
		g_usbMode = MODE_STEAM;
		assert(readSession(0, buf) && buf[tag] == (0xa0 | mode));
		assert(readSession(1, buf));
		assert(buf[tag] == (mode ? 0xa0 + mode - 1 : 0));
	}
	puts("All USB modes passed settings migration, rescue and session tags");
}
int main()
{
	static_assert(sizeof(RadioSettings) == 20, "settings layout");
	assert(crcPolicy() == 1 && !setCrcPolicy(3));
	assert(setCrcPolicy(2) && crcPolicy() == 2);
	assert(setCrcPolicy(0) && crcPolicy() == 0);
	assert(setCrcPolicy(1));
	settings.lockChannel = 255;
	assert(!configuredChannelLock() && !setChannelLock(2) &&
	       !setChannelLock(79));
	assert(setChannelLock(74) && configuredChannelLock() == 74 &&
	       !g_channelLock);
	online = true;
	assert(!setChannelLock(80));
	online = false;
	playing = true;
	assert(!setChannelLock(80));
	playing = false;
	sessionPending = true;
	assert(!setChannelLock(80));
	sessionPending = false;
	writable = false;
	assert(!setChannelLock(80) && configuredChannelLock() == 74);
	writable = true;
	g_usbMode = 255;
	assert(!setChannelLock(80) && !setCrcPolicy(2));
	queueSwitchSummary(0, 52);
	assert(!sessionPending);
	g_usbMode = MODE_SW_PRO;
	g_channelLock = 74;
	assert(setChannelLock(80) && configuredChannelLock() == 80);
	uint8_t run[LS_RECORD_LEN] = {};
	auto &t = transport::stats().slot[0];
	assert(captureSession(run, 0, 74) &&
	       run[LS_V7_LEN + 167] == (74 | 128));
	t.observe(74);
	t.count = 8;
	assert(captureSession(run, 0, 74) && run[LS_RECORD_LEN - 3] == 3 &&
	       run[LS_RECORD_LEN - 2] == 1 && run[LS_RECORD_LEN - 1] == 74);
	assert(captureSession(run, 0, 80) &&
	       run[LS_RECORD_LEN - 1] == (74 | 128));
	t.observe(80);
	t.observe(74);
	assert(captureSession(run, 0, 74) &&
	       run[LS_RECORD_LEN - 1] == (74 | 128));
	t = transport::Timeline();
	assert(setChannelLock(0) && !configuredChannelLock());
	g_channelLock = 0;
	auto &s = transport::scheduler();
	settings.engine = 3;
	s.rescue = true;
	radioBoot();
	radioStartSafety();
	for (int i = 0; i < 2499; i++)
		radioBeat(1, 1, 52, false);
	bootSafetyTask(false);
	assert(!armedForBoot);
	radioBeat(1, 1, 52, false);
	bootSafetyTask(false);
	assert(armedForBoot);
	radioPanelActive();
	bootSafetyTask(false);
	assert(!armedForBoot);
	radioBoot();
	radioStartSafety();
	assert(!s.tripped);
	for (int i = 0; i < 2500; i++)
		radioBeat(1, 1, 52, false);
	bootSafetyTask(false);
	radioBoot();
	radioStartSafety();
	assert(s.tripped && s.reason == 5);
	s.reset();
	radioBoot();
	radioStartSafety();
	assert(!s.tripped);
	radioBeat(3, 2, 52, false);
	reason = RR_WATCHDOG;
	radioBoot();
	radioStartSafety();
	assert(s.tripped && s.reason == 7);
	s.reset();
	reason = RR_POWERON;
	radioBoot();
	radioStartSafety();
	uint8_t info[14];
	radioBootInfo(info);
	assert(!s.tripped && info[8] == RR_WATCHDOG && info[12] == 52);
	for (int i = 0; i < 2500; i++)
		radioBeat(1, 1, 52, false);
	bootSafetyTask(false);
	now = 0xfffffff0u;
	online = true;
	for (unsigned i = 0; i < 500; ++i) {
		radioBeat(2, 1, 52, true);
		bootSafetyTask(false);
		assert(armedForBoot && InternalFS.files.count(marker));
		now += 4;
	}
	playing = true;
	radioBeat(2, 1, 52, true);
	bootSafetyTask(false);
	assert(armedForBoot);
	now += 2000;
	playing = false;
	bootSafetyTask(false);
	assert(armedForBoot);
	for (unsigned i = 0; i <= 500; ++i) {
		radioBeat(2, 1, 52, true);
		bootSafetyTask(false);
		assert(armedForBoot == (i < 500));
		now += 4;
	}
	assert(!InternalFS.files.count(marker));
	radioBoot();
	for (int i = 0; i < 2500; i++)
		radioBeat(1, 1, 52, false);
	bootSafetyTask(false);
	radioBeat(2, 1, 52, true);
	bootSafetyTask(true);
	assert(armedForBoot);
	online = false;
	now += 2100;
	bootSafetyTask(true);
	assert(!armedForBoot);
	for (unsigned i = 0; i < 8; i++) {
		queueSwitchSummary(0, 52 + i);
		now += 1100;
		saveSwitchSummary();
	}
	uint8_t buf[LS_RECORD_LEN];
	for (uint8_t i = 0; i < 5; i++)
		assert(readSession(i, buf) && buf[2] == 59 - i);
	assert(!readSession(5, buf));
	assert(InternalFS.files.at(archiveFile).size() == sizeof archive);
	assert(archive.checksum == radioCrc(archive.data, sizeof archive.data));
	RadioMemory m;
	radioExport(m);
	online = true;
	assert(!radioImport(m));
	online = false;
	assert(radioImport(m) && radioMemory.provisional);
	shortWrite = true;
	m.slot = 2;
	m.seal();
	assert(!radioImport(m) && radioMemory.slot != 2);
	queueSwitchSummary(0, 80);
	now += 1100;
	saveSwitchSummary();
	assert(readSession(0, buf) && buf[2] == 59 &&
	       InternalFS.files.at(sessionFile)[2] == 59);
	assert(readSession(1, buf) && buf[2] == 58);
	assert(saveState == SaveState::Retrying);
	shortWrite = false;
	now += 1100;
	saveSwitchSummary();
	assert(saveState == SaveState::Verified && g_lastSession[2] == 80);
	online = true;
	queueSwitchSummary(0, 42);
	now += 9000;
	saveSwitchSummary();
	assert(sessionPending && saveState == SaveState::Waiting);
	online = false;
	failArchive = true;
	saveSwitchSummary();
	assert(saveState == SaveState::HistoryFailed && g_lastSession[2] == 42);
	assert(InternalFS.files.at(sessionFile)[2] == 42);
	failArchive = false;
	wrongData = true;
	queueSwitchSummary(0, 18);
	for (unsigned t = 0; t < 3; t++) {
		now += 1200;
		saveSwitchSummary();
	}
	assert(!sessionPending && saveState == SaveState::Failed &&
	       g_lastSession[2] == 42);
	wrongData = false;
	assert(captureSession(buf, 0, 70) && buf[2] == 70 &&
	       g_lastSession[2] == 42);
	modeCoverage();
	puts("Five sessions, boot rescue, panel exclusion, reset retention and interrupted clone passed");
}
#endif
