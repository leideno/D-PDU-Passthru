#pragma once

#include "pdu_api.h"
#include <memory>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <functional>

// Owning handle for internally-generated PDU_EVENT_ITEMs. Destruction
// deep-frees via PDUDestroyItem (event pData is type-dependent heap data),
// so discarded events cannot leak their payloads. Hand-off to the host
// (ComLogicalLink::GetEvent) releases ownership to a raw pointer.
struct PduEventItemDeleter
{
	void operator()(PDU_EVENT_ITEM* p) const;
};
using EventItemPtr = std::unique_ptr<PDU_EVENT_ITEM, PduEventItemDeleter>;

class ComPrimitive
{
public:
	ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, unsigned long m_protocolID);
	virtual ~ComPrimitive();

	ComPrimitive(const ComPrimitive&) = delete;
	ComPrimitive& operator=(const ComPrimitive&) = delete;

	UNUM32 getHandle();
	UNUM32 getType();
	void* GetTag() const { return m_pCoPTag; }

	virtual long StartComm(EventItemPtr& pEvt) = 0;
	virtual long StopComm() = 0;
	virtual long SendRecv(EventItemPtr& pEvt) = 0;

	T_PDU_STATUS GetStatus();
	T_PDU_ERR_EVT GetLastError() const;

	void Execute(EventItemPtr& pEvt);
	void Finish(EventItemPtr& pEvt);
	void ForceFinish(EventItemPtr& pEvt);
	void Cancel(EventItemPtr& pEvt);
	void Destroy();

	// Channel resolution (unified Dec 2026): virtuals no longer take a
	// snapshot channelID. ResolveChannel() prefers the CLL resolver (which
	// re-ensures the physical bus, so bus switches cannot redirect frames,
	// periodic TX included); SetChannelId is the direct-use fallback.
	void SetChannelResolver(std::function<unsigned long()> resolver) { m_channelResolver = std::move(resolver); }
	void SetChannelId(unsigned long id) { m_channelId = id; }
	unsigned long ResolveChannel() const { return m_channelResolver ? m_channelResolver() : m_channelId; }

	// Periodic TX support
	void StartPeriodicTx();
	void StopPeriodicTx();
	void SetRawMode(bool rawMode) { m_rawMode = rawMode; }
	void SetJ2534ProtocolId(unsigned long id) { m_j2534ProtocolID = id; }

	// Unique Response ID Table snapshot (CAN response IDs to match on).
	struct UniqueRespEntry
	{
		UNUM32 Id = PDU_ID_UNDEF;
		bool HasUsdtId = false;
		UNUM32 UsdtId = 0;
		bool HasUudtId = false;
		UNUM32 UudtId = 0;
	};
	void SetUniqueRespTable(std::vector<UniqueRespEntry> table) { m_uniqueRespTable = std::move(table); }

protected:
	void GenerateStatusEvent(EventItemPtr& pEvt);
	void GenerateResultEvent(EventItemPtr& pEvt, const UNUM8* pData, UNUM32 dataSize);
	// Shared K-Line style single-message receive (KLineComPrimitive after
	// TX, KW82ComPrimitive before TX): SOM poll + full read + RX logging +
	// cycle decrement + result event. Returns false without touching ret
	// when no receive cycles remain, preserving callers' return flow.
	bool ReceiveKLineMessage(EventItemPtr& pEvt, long& ret);
	// GMLAN SW-CAN: Tech2Win signals a high-voltage wakeup with payload 00 00 01 00.
	bool IsGmlanHighVoltageWakeup() const;
	long SendGmlanHighVoltageWakeup();
	void SetLastError(T_PDU_ERR_EVT error) { m_lastError.store(error); }
	unsigned long ApplyTxFlags() const;
	bool MatchExpectedResponse(const UNUM8* pData, UNUM32 dataSize, UNUM32& acceptanceId) const;
	UNUM32 MatchUniqueRespId(const UNUM8* pData, UNUM32 dataSize) const;

	// Periodic TX thread function
	void PeriodicTxThread();

	std::atomic<T_PDU_STATUS> m_state;

	UNUM32 m_hCoP;
	UNUM32 m_CoPType;
	std::vector<UNUM8> m_CoPData;
	PDU_COP_CTRL_DATA m_CopCtrlData;
	void* m_pCoPTag;

	unsigned long m_protocolID;
	unsigned long m_j2534ProtocolID;
	bool m_rawMode;
	std::atomic<T_PDU_ERR_EVT> m_lastError;

	UNUM8 m_destAddr;

	// Deep-copied copies of caller-owned control data (expected responses, TxFlag bytes)
	std::vector<UNUM8> m_txFlagData;
	struct OwnedExpectedResponse
	{
		UNUM32 AcceptanceId;
		std::vector<UNUM8> Mask;
		std::vector<UNUM8> Pattern;
		std::vector<UNUM32> UniqueRespIds;
	};
	std::vector<OwnedExpectedResponse> m_expectedResponses;
	std::vector<UniqueRespEntry> m_uniqueRespTable;

	std::function<unsigned long()> m_channelResolver;
	unsigned long m_channelId = 0;

	// Periodic TX
	std::mutex m_periodicMutex;
	std::condition_variable m_periodicCv;
	std::thread m_periodicTxThread;
	std::atomic<bool> m_periodicTxRunning{ false };

	static std::atomic<UNUM32> m_hCoPCtr;
};
