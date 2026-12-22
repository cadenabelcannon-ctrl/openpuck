// Run the production relay rings and haptic reconnect logic with simulated
// time, four physical slots and the real USB mode definitions.
#include "../OpenPuck/config.h"
#include "../OpenPuck/bonds.h"
#include <cassert>
#include <cstdio>
#include <cstring>

static uint32_t now;
static uint8_t held;
int g_curSlot;
uint8_t g_usbMode, g_etype, g_padHaptics, g_rumble = 1, g_ledBright;
bool g_xbox;
Slot g_slot[NSLOT];
unsigned long g_connReplyMs[NSLOT];
static uint32_t millis()
{
	return now;
}
static void puckNotePowerOff(uint8_t slot)
{
	assert(slot < NSLOT);
	held |= 1u << slot;
}
static bool rfConnTx(uint8_t, uint8_t, const uint8_t *, uint8_t, int)
{
	return true;
}
static uint32_t mask;
static uint32_t __get_PRIMASK()
{
	return mask;
}
static void __disable_irq()
{
	mask = 1;
}
static void __set_PRIMASK(uint32_t value)
{
	mask = value;
}
enum {
	FR_OFF,
	FR_RELAY,
	FR_RINGF,
	FR_SUSP,
	FR_RESUME,
	POWER_USBREGSTATUS_VBUSDETECT_Msk = 1
};
static void faultDiagTrace(int, int)
{
}
static void usbTxBoost()
{
}
static void usbTxUnboost()
{
}
static struct {
	bool suspended()
	{
		return false;
	}
} USBDevice;
static struct {
	unsigned USBREGSTATUS;
} power;
static auto *NRF_POWER = &power;
static struct {
	int availableForWrite()
	{
		return 0;
	}
	void printf(const char *, ...)
	{
	}
	void println()
	{
	}
} Serial;
#include "haptics.cpp"

static uint8_t frame[RELAY_FRAME_SIZE];
static unsigned take(unsigned slot, bool combined = false)
{
	g_curSlot = slot;
	unsigned len = rfTakeRelay(frame, true, combined);
	assert(!mask && !g_ringFault);
	return len;
}

static void setup(uint8_t mode)
{
	now = 10000;
	g_usbMode = mode;
	g_xbox = !modeIsPuck(mode);
	g_etype = etypeForMode(mode);
	held = 0;
	for (unsigned s = 0; s < NSLOT; ++s) {
		g_slot[s].used = true;
		g_connReplyMs[s] = s < 2 ? now : s == 2 ? now - 301 : 0;
	}
	hapticInit();
}

static void checkShutdown(unsigned slot)
{
	assert(!take(slot, true));
	assert(take(slot) == 9 && frame[0] == 0xe3 && frame[2] == 1 &&
	       frame[3] == IBEX_CMD_TURN_OFF_CONTROLLER && frame[4] == 4 &&
	       !memcmp(frame + 5, "off!", 4));
}

static void shutdownTest()
{
	// Two live, one quiet, one never connected. A dormant bond has no
	// queued shutdown or Steam disconnect hold when it wakes.
	hapticSendShutdown();
	assert(held == 3 && !take(2) && !take(3));
	checkShutdown(0);
	for (unsigned i = 0; i < HAPTIC_SHUTDOWN_SHOTS; i++) {
		checkShutdown(1);
		now += 4;
	}
	assert(!take(1));
	// The first slot powered off before all copies were sent. The
	// next setup command must survive even when the old burst expires.
	now += 2500;
	hapticOnReconnect(0);
	g_connReplyMs[0] = now;
	if (modeWantsImu(g_usbMode))
		assert(take(0) == 8 &&
		       frame[3] == IBEX_CMD_SET_SETTINGS_VALUES &&
		       frame[5] == SETTING_IMU_MODE);
	assert(!take(0));
}

static void shutdownWrap()
{
	setup(MODE_STEAM);
	now = 0xfffffff0u;
	g_connReplyMs[0] = g_connReplyMs[1] = now;
	hapticSendShutdown(1);
	assert(held == 2 && !take(0));
	// Steam can also send its own feature command after the burst.
	relayEnqueue(IBEX_CMD_TURN_OFF_CONTROLLER,
		     reinterpret_cast<const uint8_t *>("off!"), 4, false, 1);
	now += 299u;
	checkShutdown(1);
	now++;
	assert(!take(1));
	// Even within the first 300 ms of uptime, a slot without a first
	// reply is offline. New commands still work for the active slot.
	held = 0;
	g_connReplyMs[0] = 0;
	g_connReplyMs[1] = now;
	hapticSendShutdown();
	assert(held == 2 && !take(0));
	checkShutdown(1);
}

static void featureTest()
{
	setup(MODE_STEAM);
	uint8_t data[] = { 1, 2, 3, 4 };
	relayEnqueue(0x80, data, 4, true, 0);
	relayEnqueue(IBEX_CMD_SET_DIGITAL_MAPPINGS, data, 4, false, 0);
	relayEnqueue(0x82, data, 4, true, 0);
	relayEnqueue(IBEX_CMD_GET_DIGITAL_MAPPINGS, data, 4, false, 0, true);
	relayEnqueue(0x82, data, 4, true, 1);
	hapticOnReconnect(0);
	assert(!take(0, true));
	assert(take(0) == 9 && frame[2] == 1 && frame[3] == 0x80 &&
	       !memcmp(frame + 5, data, 4));
	assert(take(0) == 12 && frame[2] == 1 && frame[3] == 0x82 &&
	       !memcmp(frame + 9, "\x01\x03\x00", 3));
	assert(!take(0));
	assert(take(1) == 8 && frame[2] == 5 && frame[3] == 0x82);
}

static void rumbleTest()
{
	g_rumbleScale = 100;
	assert(hapticSteamRumble(50, 100, 0));
	assert(hapticSteamRumble(75, 125, 0));
	assert(hapticSteamRumble(0, 0, 0));
	assert(take(0, true) == 13 && frame[2] == 5 && frame[3] == 0x80 &&
	       frame[4] == 4 && frame[5] == 125);
	for (unsigned i = 0; i < RUMBLE_STOP_REPS; ++i) {
		assert(!take(0, true));
		assert(take(0) == 13 && frame[4] == 0);
	}
	assert(!take(0));
}

int main()
{
	for (uint8_t mode = 0; mode <= MODE_MAX; ++mode) {
		setup(mode);
		shutdownTest();
		setup(mode);
		rumbleTest();
	}
	shutdownWrap();
	featureTest();
	puts("Per-mode shutdown, stale burst expiry, Steam queries and rumble stop boundaries passed");
}
