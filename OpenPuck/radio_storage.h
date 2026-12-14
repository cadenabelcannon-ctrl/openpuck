#pragma once
static RadioSettings settings;
static uint8_t *field(uint8_t key)
{
	switch (key) {
	case CFG_CHANNEL:
		return &settings.channel;
	case CFG_SAVED:
		return &settings.saved;
	case CFG_SYNC:
		return &settings.sync;
	case CFG_EXT_HITCH_MOVES:
		return &settings.moves;
	case CFG_EXT_ENGINE:
		return &settings.engine;
	case CFG_EXT_LINK5:
		return &settings.features;
	case CFG_EXT_RESCUE:
		return &settings.rescue;
	default:
		return nullptr;
	}
}
uint8_t cfgExtRead(uint8_t key)
{
	const auto p = field(key);
	return p ? *p : 255;
}
void cfgExtWrite(uint8_t key, uint8_t v)
{
	auto p = field(key);
	if (p)
		*p = v;
}
static bool atomicFile(const char *path, const void *data, size_t len)
{
	const char tmp[] = "/radio.tmp";
	InternalFS.remove(tmp);
	File f(InternalFS);
	if (!f.open(tmp, FILE_O_WRITE))
		return false;
	size_t n = f.write((const uint8_t *)data, len);
	f.close();
	if (n == len && InternalFS.rename(tmp, path))
		return true;
	InternalFS.remove(tmp);
	return false;
}
RadioMemory radioMemory;
static const char radioFile[] = "/learn.bin";
bool radioImport(const RadioMemory &in)
{
	if (!in.valid() || anySlotLinkUp())
		return false;
	auto copy = in;
	copy.provisional = 1;
	copy.seal();
	if (!atomicFile(radioFile, &copy, sizeof copy))
		return false;
	radioMemory = copy;
	return true;
}
struct BootRecord {
	uint32_t check;
	uint8_t stage, slot, channel, reason;
	uint32_t polls;
	bool valid() const
	{
		return check ==
		       (0x729ea011u ^ stage ^ (slot << 8) ^ (channel << 16) ^
			(uint32_t(reason) << 24) ^ polls);
	}
};
__attribute__((section(".noinit"))) static BootRecord current;
static BootRecord prior;
static bool coreDwt, armedForBoot, freshSeen;
static uint8_t diskReason;
static bool panelOpen;
static uint32_t quietStart, latestInput;
static uint8_t faultLog[6];
void radioPanelActive()
{
	panelOpen = true;
}
static const char marker[] = "/safety.bin";
void radioBoot()
{
	coreDwt = dwt_enabled();
	diskReason = 0;
	prior = {};
	panelOpen = freshSeen = armedForBoot = false;
	if (current.valid() && faultDiagReason() != RR_POWERON)
		prior = current;
	current = {};
	File f(InternalFS);
	const char path[] = "/lastfault.bin";
	uint8_t cause = faultDiagReason();
	if (cause == RR_WATCHDOG || cause == RR_HARDFAULT ||
	    cause == RR_LOCKUP) {
		faultLog[0] = cause;
		faultLog[1] = prior.valid();
		faultLog[2] = prior.stage;
		faultLog[3] = prior.slot;
		faultLog[4] = prior.channel;
		faultLog[5] = prior.reason;
		atomicFile(path, faultLog, sizeof faultLog);
	} else if (f.open(path, FILE_O_READ)) {
		if (f.read(faultLog, sizeof faultLog) != sizeof faultLog)
			memset(faultLog, 0, sizeof faultLog);
		f.close();
	}
	if (f.open(marker, FILE_O_READ)) {
		f.read(&diskReason, 1);
		f.close();
		InternalFS.remove(marker);
	}
}
void radioBeat(uint8_t stage, uint8_t slot, uint8_t channel, bool input)
{
	auto &sched = transport::scheduler();
	current.stage = stage;
	current.slot = slot;
	current.channel = channel;
	if (stage == 1 && current.polls < 0xffffffffu)
		++current.polls;
	if (input) {
		uint32_t now = millis();
		// A radio fade is not proof that the player let go of the controls.
		if (!freshSeen || now - latestInput >= LS_STUTTER_MS)
			quietStart = now;
		latestInput = now;
		freshSeen = true;
	}
	current.reason = sched.reason;
	current.check = 0x729ea011u ^ stage ^ (slot << 8) ^ (channel << 16) ^
			(uint32_t(current.reason) << 24) ^ current.polls;
}
void radioBootInfo(uint8_t *out)
{
	out[0] = faultDiagReason();
	out[1] = prior.valid();
	out[2] = prior.stage;
	out[3] = prior.slot;
	out[4] = prior.channel;
	out[5] = prior.reason;
	out[6] = coreDwt;
	out[7] = diskReason;
	memcpy(out + 8, faultLog, sizeof faultLog);
}
static void bootSafetyTask(bool shutdown)
{
	auto &sched = transport::scheduler();
	if (!sched.rescue || g_usbMode != MODE_SW_PRO ||
	    pollMode(settings.engine) != POLL_ASYNC) {
		if (armedForBoot) {
			InternalFS.remove(marker);
			armedForBoot = false;
		}
		return;
	}
	// Only erase a search marker after sustained idle reports or an
	// explicit shutdown. The panel may cancel a search before first input.
	if (armedForBoot && (freshSeen || panelOpen) && !sched.tripped) {
		if (freshSeen) {
			const uint32_t now = millis();
			const bool settled = now - quietStart >=
						     INPUT_IDLE_QUIET_MS &&
					     now - latestInput < LS_STUTTER_MS;
			if (!inputIdleQuiet() ||
			    (!settled && !(shutdown && !anySlotLinkUp())))
				return;
		}
		InternalFS.remove(marker);
		armedForBoot = false;
	} else if (!armedForBoot && !diskReason &&
		   (sched.tripped ||
		    (!freshSeen && !panelOpen && current.polls >= 2500))) {
		uint8_t why = sched.tripped ? 6 : 5;
		armedForBoot = atomicFile(marker, &why, 1);
	}
}
void radioStartSafety()
{
	auto &sched = transport::scheduler();
	bool crash = prior.valid() && prior.stage &&
		     (faultDiagReason() == RR_WATCHDOG ||
		      faultDiagReason() == RR_HARDFAULT ||
		      faultDiagReason() == RR_LOCKUP);
	if (sched.rescue && g_usbMode == MODE_SW_PRO &&
	    pollMode(settings.engine) == POLL_ASYNC &&
	    (crash || diskReason == 5 || diskReason == 6)) {
		sched.reason = crash ? 7 : diskReason;
		sched.tripped = true;
	}
}
// Keep diagnostics out of cfg.bin: a failed write must not risk settings.
// Steam+Y queues a single snapshot. Never touch flash from the poll path.
static const char sessionFile[] = "/switch.bin";
static const char archiveFile[] = "/previous.bin";
struct Archive {
	uint8_t data[4][LS_RECORD_LEN];
	uint32_t checksum;
};
static Archive archive;
bool readSession(uint8_t age, uint8_t *out)
{
	if (age > 4)
		return false;
	const auto src = age ? archive.data[age - 1] : g_lastSession;
	if (!src[0] || src[0] > 8)
		return false;
	memcpy(out, src, LS_RECORD_LEN);
	return true;
}
static uint8_t pendingSession[LS_RECORD_LEN];
static uint32_t shutdownMs;
static bool sessionPending;

void queueSwitchSummary(uint8_t slot, uint8_t channel)
{
	if (slot >= NSLOT || g_usbMode != MODE_SW_PRO)
		return;
	linkStatsSnapshot(pendingSession, slot, channel,
			  cfgExtRead(CFG_EXT_HITCH_MOVES) != 0);
	linkStatsTrace(pendingSession + LS_SNAPSHOT_LEN, slot);
	link5Report(pendingSession + LS_V6_LEN);
	transport::report(pendingSession + LS_V7_LEN, slot);
	pendingSession[0] = 8;
	pendingSession[3] |= pollEngineStatus() << 1;
	shutdownMs = millis();
	sessionPending = true;
}

static void saveSwitchSummary()
{
	const uint32_t age = millis() - shutdownMs;
	if (age >= 5000u) {
		sessionPending = false;
		return;
	}
	if (age < 1000u || anySlotLinkUp() || !inputIdleQuiet())
		return;
	sessionPending = false;
	static Archive next;
	if (g_lastSession[0]) {
		memcpy(next.data[1], archive.data[0], 3 * LS_RECORD_LEN);
		memcpy(next.data[0], g_lastSession, LS_RECORD_LEN);
		next.checksum = radioCrc(next.data, sizeof next.data);
		if (!atomicFile(archiveFile, &next, sizeof next))
			return;
	}
	if (atomicFile(sessionFile, pendingSession, LS_RECORD_LEN)) {
		if (g_lastSession[0])
			archive = next;
		memcpy(g_lastSession, pendingSession, LS_RECORD_LEN);
		RadioMemory saved;
		radioExport(saved);
		if (atomicFile(radioFile, &saved, sizeof saved))
			radioMemory = saved;
	}
}
