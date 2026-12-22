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
// One radio profile follows the receiver across USB modes. Older builds
// wrote only the extension bytes. Keep using their explicit A or D choice
// when the versioned tail is missing, incomplete or invalid.
static inline void loadRadioSettings(const RadioSettings &saved, bool complete,
				     const uint8_t *ext, int extBytes)
{
	if (complete && saved.schema == 1 && saved.length == sizeof settings &&
	    saved.checksum ==
		    radioCrc(&saved, offsetof(RadioSettings, checksum))) {
		settings = saved;
		return;
	}
	memset(&settings, 255, sizeof settings);
	for (int i = 0; i <= CFG_EXT_RESCUE && i < extBytes; ++i)
		cfgExtWrite(i, ext[i]);
}
// Adafruit LittleFS v1 can lose the rename target when an append
// splits a 128-byte directory block. Use its file-level copy-on-write
// instead. FILE_O_WRITE opens at EOF and close() hides sync errors.
static bool writeVerified(const char *path, const void *data, size_t len)
{
	if (!storageWritable())
		return false;
	const auto *src = static_cast<const uint8_t *>(data);
	File f(InternalFS);
	if (!f.open(path, FILE_O_WRITE))
		return false;
	bool ok = f.seek(0) && f.write(src, len) == len;
	if (ok && f.size() > len)
		ok = f.truncate(len);
	f.close();
	if (!ok || !f.open(path, FILE_O_READ))
		return false;
	uint8_t buf[64];
	ok = f.size() == len;
	while (ok && len) {
		const size_t n = len < sizeof buf ? len : sizeof buf;
		ok = f.read(buf, n) == (int)n && !memcmp(buf, src, n);
		src += n;
		len -= n;
	}
	f.close();
	return ok;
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
	if (!writeVerified(radioFile, &copy, sizeof copy))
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
		writeVerified(path, faultLog, sizeof faultLog);
	} else if (f.open(path, FILE_O_READ)) {
		if (f.read(faultLog, sizeof faultLog) != sizeof faultLog)
			memset(faultLog, 0, sizeof faultLog);
		f.close();
	}
	if (storageWritable() && f.open(marker, FILE_O_READ)) {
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
	if (!storageWritable())
		return;
	auto &sched = transport::scheduler();
	if (!sched.rescue || !modeValid(g_usbMode) ||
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
		armedForBoot = writeVerified(marker, &why, 1);
	}
}
void radioStartSafety()
{
	auto &sched = transport::scheduler();
	bool crash = prior.valid() && prior.stage &&
		     (faultDiagReason() == RR_WATCHDOG ||
		      faultDiagReason() == RR_HARDFAULT ||
		      faultDiagReason() == RR_LOCKUP);
	if (sched.rescue && modeValid(g_usbMode) &&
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
static uint8_t attempts;
static bool sessionPending;
uint8_t configuredChannelLock()
{
	return spectrum::index(settings.lockChannel) >= 0 ?
		       settings.lockChannel :
		       0;
}
// Unused bytes on older boards were zero or erased.
uint8_t crcPolicy()
{
	const uint8_t v = settings.reserved[0];
	return v >= 0xc0 && v <= 0xc2 ? v - 0xc0 : 1;
}
bool setCrcPolicy(uint8_t mode)
{
	if (mode > 2 || !modeValid(g_usbMode) || sessionPending ||
	    anySlotLinkUp() || !inputIdleQuiet() || !storageWritable())
		return false;
	if (crcPolicy() == mode)
		return true;
	const auto old = settings.reserved[0];
	settings.reserved[0] = 0xc0 + mode;
	if (saveCfg())
		return true;
	settings.reserved[0] = old;
	return false;
}

bool setChannelLock(uint8_t ch)
{
	if (!modeValid(g_usbMode) || (ch && spectrum::index(ch) < 0) ||
	    sessionPending || anySlotLinkUp() || !inputIdleQuiet() ||
	    !storageWritable())
		return false;
	if (configuredChannelLock() == ch)
		return true;
	const auto old = settings.lockChannel;
	settings.lockChannel = ch;
	if (saveCfg())
		return true;
	settings.lockChannel = old;
	return false;
}

enum class SaveState : uint8_t {
	None,
	Waiting,
	Retrying,
	Failed,
	Verified,
	HistoryFailed
};
static SaveState saveState;
uint8_t sessionSaveState()
{
	return static_cast<uint8_t>(saveState);
}

bool captureSession(uint8_t *out, uint8_t slot, uint8_t channel)
{
	if (slot >= NSLOT || !modeValid(g_usbMode))
		return false;
	linkStatsSnapshot(out, slot, channel,
			  !g_channelLock &&
				  cfgExtRead(CFG_EXT_HITCH_MOVES) != 0);
	linkStatsTrace(out + LS_SNAPSHOT_LEN, slot);
	// v8 trace byte 7 was reserved and always zero on Switch-only builds.
	// Tag the mode here so Steam (0) is distinct from a legacy run, even
	// when the panel opens after a reboot into a different USB mode.
	static_assert(MODE_MAX <= 15, "USB mode tag");
	out[LS_SNAPSHOT_LEN + 7] = 0xa0 | g_usbMode;
	link5Report(out + LS_V6_LEN);
	transport::report(out + LS_V7_LEN, slot, g_channelLock, channel);
	out[0] = 8;
	out[3] |= pollEngineStatus() << 1;
	return true;
}

void queueSwitchSummary(uint8_t slot, uint8_t channel)
{
	if (!captureSession(pendingSession, slot, channel))
		return;
	shutdownMs = millis();
	attempts = 0;
	sessionPending = true;
	saveState = SaveState::Waiting;
}

static void saveSwitchSummary()
{
	// Keep the snapshot until all controllers are quiet, even if
	// another controller continues playing past the shutdown window.
	if (!sessionPending || millis() - shutdownMs < 1000u ||
	    anySlotLinkUp() || !inputIdleQuiet())
		return;
	static Archive next;
	const bool rotate = g_lastSession[0] != 0;
	if (rotate) {
		memcpy(next.data[1], archive.data[0], 3 * LS_RECORD_LEN);
		memcpy(next.data[0], g_lastSession, LS_RECORD_LEN);
		next.checksum = radioCrc(next.data, sizeof next.data);
	}

	// A full archive must never prevent saving the newest run.
	if (!writeVerified(sessionFile, pendingSession, LS_RECORD_LEN)) {
		sessionPending = ++attempts < 3;
		shutdownMs = millis();
		saveState = sessionPending ? SaveState::Retrying :
					     SaveState::Failed;
		return;
	}
	sessionPending = false;
	memcpy(g_lastSession, pendingSession, LS_RECORD_LEN);
	saveState = SaveState::Verified;
	if (rotate) {
		if (writeVerified(archiveFile, &next, sizeof next))
			archive = next;
		else
			saveState = SaveState::HistoryFailed;
	}
	RadioMemory saved;
	radioExport(saved);
	if (writeVerified(radioFile, &saved, sizeof saved))
		radioMemory = saved;
}
