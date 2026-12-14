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

using Bytes = std::vector<uint8_t>;
enum { FILE_O_READ, FILE_O_WRITE, NSLOT = 4 };
struct Store {
	std::map<std::string, Bytes> files;
	void remove(std::string p)
	{
		files.erase(p);
	}
	bool rename(std::string p, std::string dest)
	{
		files[dest] = files.at(p);
		remove(p);
		return true;
	}
} InternalFS;
static bool shortWrite, online, playing;
#define INPUT_IDLE_QUIET_MS 2000u
struct File {
	std::string path;
	explicit File(Store &)
	{
	}
	bool open(std::string p, int mode)
	{
		path = p;
		return mode == FILE_O_WRITE || InternalFS.files.count(p);
	}
	size_t write(const uint8_t *p, size_t n)
	{
		if (shortWrite)
			n--;
		InternalFS.files[path] = Bytes(p, p + n);
		return n;
	}
	size_t read(void *p, size_t n)
	{
		auto &v = InternalFS.files.at(path);
		n = std::min(n, v.size());
		memcpy(p, v.data(), n);
		return n;
	}
	void close()
	{
	}
};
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
#include "radio_storage.h"

int main()
{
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
	puts("Five sessions, boot rescue, panel exclusion, reset retention and interrupted clone passed");
}
