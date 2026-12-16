#pragma once
#include <stdint.h>
#include <stddef.h>
#include "channel_policy.h"

// Wire and flash data use octets to avoid padding and byte-order dependencies.
struct ChannelRecord {
	uint8_t worst, mean, confidence, trials, penalty, order;
	uint8_t signal, variance, noise, delivery, retry, freezes, recovery,
		weight;
};
inline uint32_t radioCrc(const void *data, size_t n)
{
	uint32_t v = ~0u;
	auto p = static_cast<const uint8_t *>(data);
	while (n--) {
		v ^= *p++;
		for (int j = 0; j < 8; j++)
			v = (v >> 1) ^ (0xedb88320u & (0u - (v & 1u)));
	}
	return ~v;
}
struct RadioMemory {
	uint8_t version, preferred, slot, provisional, flags, engine, rescue,
		order;
	ChannelRecord band[spectrum::bands];
	uint8_t crc[4];
	void seal()
	{
		uint32_t v = radioCrc(this, offsetof(RadioMemory, crc));
		for (int i = 0; i < 4; i++)
			crc[i] = v >> (8 * i);
	}
	bool valid() const
	{
		if (version != 1 ||
		    (preferred && spectrum::index(preferred) < 0) ||
		    (slot >= 4 && slot != 255) || provisional > 1 ||
		    flags > 63 || (engine != 0 && engine != 3) || rescue > 1)
			return false;
		for (const auto &b : band)
			if (b.worst > 100 || b.mean > 100 || b.signal > 127 ||
			    b.noise > 127 || b.delivery > 100 || b.retry > 100)
				return false;
		uint32_t v = radioCrc(this, offsetof(RadioMemory, crc));
		for (int i = 0; i < 4; i++)
			if (crc[i] != uint8_t(v >> (8 * i)))
				return false;
		return true;
	}
};
static_assert(sizeof(RadioMemory) == 208, "radio backup frame");
struct ChannelSamples {
	uint32_t sent = 0, received = 0, signals = 0, sum = 0, squares = 0;
	uint32_t retries = 0, rescued = 0, freezes = 0, recovery = 0;
	void add(bool fresh, uint8_t db, uint32_t gap, bool retried)
	{
		if (sent >= 200000u)
			*this = ChannelSamples();
		++sent;
		received += fresh;
		if (retried) {
			++retries;
			rescued += fresh;
		}
		if (fresh && db && db <= 127) {
			++signals;
			sum += db;
			squares += db * db;
		}
		if (fresh && gap >= 100 && gap < 2500) {
			++freezes;
			recovery += gap;
		}
	}
	void publish(ChannelRecord &b) const
	{
		if (sent < 250 || !signals)
			return;
		b.signal = sum / signals;
		uint64_t variance =
			(uint64_t(squares) * signals - uint64_t(sum) * sum) /
			(uint64_t(signals) * signals);
		b.variance = variance > 255 ? 255 : variance;
		b.delivery = 100 * received / sent;
		b.retry = retries ? 100 * rescued / retries : 0;
		b.freezes = freezes > 255 ? 255 : freezes;
		b.recovery = freezes ? recovery / freezes / 10 : 0;
		b.weight = sent >= 63750 ? 255 : sent / 250;
	}
};
extern RadioMemory radioMemory;
void radioExport(RadioMemory &out);
bool radioImport(const RadioMemory &in);
void radioBoot();
void radioPanelActive();
void radioStartSafety();
void radioBeat(uint8_t stage, uint8_t slot, uint8_t channel, bool input);
void radioBootInfo(uint8_t *out);
bool readSession(uint8_t age, uint8_t *out);
uint8_t sessionSaveState();
uint8_t sessionVolumeState();
const uint8_t *recoveredSession();
bool captureSession(uint8_t *out, uint8_t slot, uint8_t channel);
