#pragma once

#include <map>
#include <mutex>

// Central owner of physical J2534 channels.
//
// ComLogicalLinks acquire a logical channel by ChannelKey instead of calling
// _PassThruConnect themselves. Identical keys (same device/protocol/baud/
// J1962 pins) share one physical channel, refcounted.
//
// Single-transceiver adapters (e.g. Scanmatik SM2/SM3) cannot hold SW-CAN
// (pin 1) and HS-CAN (pins 6/14) open at the same time, so pin-select CAN
// buses are mutually exclusive: acquiring/activating a different CAN bus
// disconnects the currently open one and leaves its logical entry dormant
// (channelId = 0). EnsureActive() reopens it on demand when that CLL next
// processes a ComPrimitive, switching the physical bus back.
class PassThruChannelManager
{
public:
	// Pin-select CAN protocols (CAN_PS / ISO15765_PS / SW_*_PS) form one
	// sharing family: raw-CAN and ISO15765 CLLs on the same pins/baud share
	// a single physical channel (protocolId of the first opener is used to
	// connect; each CLL still tags its messages with its own protocol).
	static constexpr unsigned long kCanFamily = 0xFFFFFF00ul;

	struct ChannelKey
	{
		unsigned long deviceId = 0;
		unsigned long protocolId = 0; // J2534 protocol used when (re)opening the physical channel
		unsigned long familyId = 0;   // kCanFamily for pin-select CAN, else protocolId
		unsigned long baud = 0;
		unsigned long j1962Pins = 0; // 0 when not pin-select
		bool pinSelect = false;

		bool operator<(const ChannelKey& o) const
		{
			if (deviceId != o.deviceId) return deviceId < o.deviceId;
			if (familyId != o.familyId) return familyId < o.familyId;
			if (familyId != kCanFamily && protocolId != o.protocolId) return protocolId < o.protocolId;
			if (baud != o.baud) return baud < o.baud;
			if (j1962Pins != o.j1962Pins) return j1962Pins < o.j1962Pins;
			return pinSelect < o.pinSelect;
		}
		bool operator==(const ChannelKey& o) const
		{
			return deviceId == o.deviceId && familyId == o.familyId &&
				(familyId == kCanFamily || protocolId == o.protocolId) &&
				baud == o.baud && j1962Pins == o.j1962Pins && pinSelect == o.pinSelect;
		}
	};

	struct Lease
	{
		long status = 0;
		unsigned long channelId = 0;
		bool shared = false;     // refcount > 1 after acquire
		bool physicalOpen = false; // this call (re)opened the physical channel (filters/config lost)
	};

	static PassThruChannelManager& Instance();

	Lease Acquire(const ChannelKey& key, unsigned long flags);
	long EnsureActive(const ChannelKey& key, unsigned long flags, Lease& out);
	long Release(const ChannelKey& key);
	void Reset();

	// Serializes all J2534 IO across CLLs (single physical device; bus
	// switching must not race another CLL's in-flight read/write). Recursive
	// so primitives can yield between read slices while the owning
	// ProcessCop holds its level. Device-level, hence owned here rather
	// than by ComPrimitive.
	std::recursive_mutex& IoMutex() { return m_ioMutex; }

	PassThruChannelManager(const PassThruChannelManager&) = delete;
	PassThruChannelManager& operator=(const PassThruChannelManager&) = delete;

private:
	PassThruChannelManager() = default;

	struct Entry
	{
		ChannelKey key;
		unsigned long channelId = 0; // 0 = dormant (physical bus switched away)
		unsigned long flags = 0;
		int refCount = 0;
	};

	static bool IsPinSelectCan(const ChannelKey& key);
	long OpenPhysicalLocked(Entry& entry);      // _PassThruConnect + J1962_PINS; m_mutex held
	void DormantOtherCanBusesLocked(const ChannelKey& active);
	void ClosePhysicalLocked(Entry& entry);

	std::mutex m_mutex;
	std::recursive_mutex m_ioMutex;
	std::map<ChannelKey, Entry> m_entries;
};
