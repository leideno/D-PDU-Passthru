#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "PassThruChannelManager.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"
#include "Logger.h"

#include <chrono>
#include <thread>

PassThruChannelManager& PassThruChannelManager::Instance()
{
	static PassThruChannelManager s_instance;
	return s_instance;
}

bool PassThruChannelManager::IsPinSelectCan(const ChannelKey& key)
{
	return key.pinSelect && key.familyId == kCanFamily;
}

void PassThruChannelManager::ClosePhysicalLocked(Entry& entry)
{
	if (entry.channelId != 0 && _PassThruDisconnect != nullptr)
	{
		_PassThruDisconnect(entry.channelId);
		LOGGER.logInfo("PassThruChannelManager", "Closed physical channel %u (proto=0x%x baud=%u pins=0x%x)",
			entry.channelId, entry.key.protocolId, entry.key.baud, entry.key.j1962Pins);
	}
	entry.channelId = 0;
}

void PassThruChannelManager::DormantOtherCanBusesLocked(const ChannelKey& active)
{
	if (!IsPinSelectCan(active))
	{
		return;
	}
	for (auto& kv : m_entries)
	{
		Entry& e = kv.second;
		if (e.key == active || e.key.deviceId != active.deviceId || !IsPinSelectCan(e.key))
		{
			continue;
		}
		if (e.channelId != 0)
		{
			LOGGER.logInfo("PassThruChannelManager",
				"Switching physical bus: parking pins=0x%x proto=0x%x dormant for pins=0x%x proto=0x%x",
				e.key.j1962Pins, e.key.protocolId, active.j1962Pins, active.protocolId);
			ClosePhysicalLocked(e);
			// Transceiver/relay settle time on multiplexed adapters.
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
	}
}

long PassThruChannelManager::OpenPhysicalLocked(Entry& entry)
{
	DormantOtherCanBusesLocked(entry.key);

	unsigned long channelId = 0;
	long r = _PassThruConnect(entry.key.deviceId, entry.key.protocolId, entry.flags,
		entry.key.baud, &channelId);
	if (r != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		if (_PassThruGetLastError != nullptr) _PassThruGetLastError(err);
		LOGGER.logError("PassThruChannelManager", "_PassThruConnect failed %ld proto=0x%x baud=%u: %s",
			r, entry.key.protocolId, entry.key.baud, err);
		return r;
	}
	entry.channelId = channelId;

	if (entry.key.pinSelect && entry.key.j1962Pins != 0)
	{
		SCONFIG cfg = { J1962_PINS, entry.key.j1962Pins };
		SCONFIG_LIST cfgList = { 1, &cfg };
		for (int attempt = 0; attempt < 5; ++attempt)
		{
			r = _PassThruIoctl(channelId, SET_CONFIG, &cfgList, nullptr);
			if (r != ERR_PIN_IN_USE || attempt == 4)
			{
				break;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
		}
		if (r != STATUS_NOERROR)
		{
			char err[256] = { 0 };
			if (_PassThruGetLastError != nullptr) _PassThruGetLastError(err);
			LOGGER.logWarn("PassThruChannelManager", "SET_CONFIG J1962_PINS=0x%x failed %ld: %s",
				entry.key.j1962Pins, r, err);
			ClosePhysicalLocked(entry);
			return r;
		}
	}

	LOGGER.logInfo("PassThruChannelManager", "Opened physical channel %u (proto=0x%x baud=%u pins=0x%x pinSelect=%d)",
		entry.channelId, entry.key.protocolId, entry.key.baud, entry.key.j1962Pins, (int)entry.key.pinSelect);
	return STATUS_NOERROR;
}

PassThruChannelManager::Lease PassThruChannelManager::Acquire(const ChannelKey& key, unsigned long flags)
{
	Lease lease;
	std::lock_guard<std::mutex> lock(m_mutex);

	auto it = m_entries.find(key);
	if (it == m_entries.end())
	{
		Entry entry;
		entry.key = key;
		entry.flags = flags;
		entry.refCount = 1;
		it = m_entries.insert({ key, entry }).first;
		lease.status = OpenPhysicalLocked(it->second);
		if (lease.status != STATUS_NOERROR)
		{
			m_entries.erase(it);
			return lease;
		}
		lease.physicalOpen = true;
	}
	else
	{
		it->second.refCount++;
		if (it->second.channelId == 0)
		{
			lease.status = OpenPhysicalLocked(it->second);
			if (lease.status != STATUS_NOERROR)
			{
				it->second.refCount--;
				return lease;
			}
			lease.physicalOpen = true;
		}
	}

	lease.channelId = it->second.channelId;
	lease.shared = it->second.refCount > 1;
	return lease;
}

long PassThruChannelManager::EnsureActive(const ChannelKey& key, unsigned long flags, Lease& out)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_entries.find(key);
	if (it == m_entries.end())
	{
		out.status = ERR_INVALID_CHANNEL_ID;
		return out.status;
	}
	it->second.flags = flags;
	out.shared = it->second.refCount > 1;
	out.physicalOpen = false;
	if (it->second.channelId == 0)
	{
		LOGGER.logInfo("PassThruChannelManager", "Reactivating dormant bus pins=0x%x proto=0x%x (physical switch)",
			key.j1962Pins, key.protocolId);
		out.status = OpenPhysicalLocked(it->second);
		if (out.status != STATUS_NOERROR)
		{
			return out.status;
		}
		out.physicalOpen = true;
	}
	out.channelId = it->second.channelId;
	return STATUS_NOERROR;
}

long PassThruChannelManager::Release(const ChannelKey& key)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_entries.find(key);
	if (it == m_entries.end())
	{
		return STATUS_NOERROR;
	}
	if (--it->second.refCount <= 0)
	{
		ClosePhysicalLocked(it->second);
		m_entries.erase(it);
	}
	return STATUS_NOERROR;
}

void PassThruChannelManager::Reset()
{
	std::lock_guard<std::mutex> lock(m_mutex);
	for (auto& kv : m_entries)
	{
		ClosePhysicalLocked(kv.second);
	}
	m_entries.clear();
}
