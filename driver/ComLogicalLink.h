#pragma once

#include "pdu_api.h"
#include "ComPrimitive.h"
#include "PassThruChannelManager.h"

#include <thread>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <memory>
#include <map>
#include <string>
#include <vector>
#include <atomic>

enum Protocol
{
	CLL_ISO14230 = 0x01,
	CLL_KW82 = 0x02,
	CLL_CAN = 0x03,
	CLL_ISO15765 = 0x04,
	CLL_ISO9141 = 0x05,
	CLL_J1850VPW = 0x06,
	CLL_J1850PWM = 0x07
};

class ComLogicalLink
{
public:
	ComLogicalLink(UNUM32 hMod, UNUM32 hCLL, unsigned long deviceID, enum Protocol protocol,
		void* pCllTag = nullptr, bool rawMode = false,
		const PDU_PIN_DATA* pPins = nullptr, UNUM32 numPins = 0);
	~ComLogicalLink();

	long Connect();
	long Disconnect();
	unsigned long GetJ2534ProtocolId() const { return m_j2534ProtocolID; }

	T_PDU_ERROR GetStatus(T_PDU_STATUS& status);
	T_PDU_ERROR GetStatus(UNUM32 hCoP, T_PDU_STATUS& status);
	T_PDU_ERROR Cancel(UNUM32 hCoP);
	T_PDU_ERR_EVT GetLastError() const { return m_lastError.load(); }
	void SetLastError(T_PDU_ERR_EVT error) { m_lastError.store(error); }

	UNUM32 StartComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag);

	long StartMsgFilter(unsigned long filterType);
	long StartMsgFilters(const PDU_IO_FILTER_LIST* pFilters);
	long StopMsgFilter(UNUM32 filterNumber);
	long ClearMsgFilters();
	long ClearRxBuffer();
	void ClearEventQueue();
	void ClearCopQueue();
	void SetTxQueueSuspended(bool suspended);
	void SetEventQueueProperties(UNUM32 queueSize, UNUM32 queueMode);
	T_PDU_ERROR LockPduResource(UNUM32 lockMask);
	T_PDU_ERROR UnlockPduResource(UNUM32 lockMask);

	void RegisterEventCallback(CALLBACKFNC cb);
	bool GetEvent(PDU_EVENT_ITEM* & pEvt);
	void SignalEvent(PDU_EVENT_ITEM* pEvt);

	// ComParam management (active and working buffers per ISO 22900-2)
	T_PDU_ERROR GetComParam(UNUM32 paramId, PDU_PARAM_ITEM** pParamItem);
	T_PDU_ERROR SetComParam(PDU_PARAM_ITEM* pParamItem);

	// Unique Response ID Table (ISO 22900-2 s9.4.27/28), CAN/ISO15765 subset
	T_PDU_ERROR SetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM* pTable);
	T_PDU_ERROR GetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM** pOut);

private:
	void QueueEvent(std::unique_ptr<PDU_EVENT_ITEM> pEvt);
	void QueueErrorEvent(UNUM32 hCoP, void* pCoPTag, T_PDU_ERR_EVT error);
	void SignalEvents(CALLBACKFNC cb);
	void NotifyEventAvailable();

	void run();
	bool WaitRunLoop(UNUM32 milliseconds);
	void ProcessCop(std::shared_ptr<ComPrimitive> cop);
	long StartComm(std::shared_ptr<ComPrimitive> cop);
	long StopComm(std::shared_ptr<ComPrimitive> cop);
	long SendRecv(std::shared_ptr<ComPrimitive> cop);

	void SetupIso15765();
	long ApplyJ2534Config();
	void LogDiscoveryInfo();
	UNUM32 DefaultBaudrate() const;
	long EnsureChannelActive();
	void InitDefaultComParams();
	void CopyWorkingToActive();
	void CopyActiveToWorking();
	static std::string ComParamKey(UNUM32 id);
	static UNUM32 GetParam(const std::map<std::string, UNUM32>& buffer, const std::string& name, UNUM32 def);

	mutable std::mutex m_paramLock;
	// ComParams are keyed by their MDF shortname when known, or "#<id>" for raw numeric IDs.
	std::map<std::string, UNUM32> m_activeComParams;
	std::map<std::string, UNUM32> m_workingComParams;

	// Unique Response ID Table entries (guarded by m_paramLock).
	struct UniqueRespParam { UNUM32 id; UNUM32 value; };
	struct UniqueRespEntry
	{
		UNUM32 id = PDU_ID_UNDEF;
		std::vector<UniqueRespParam> params;              // as installed (for Get)
		std::map<std::string, UNUM32> paramsByName;     // shortname -> value (for matching)
	};
	std::vector<UniqueRespEntry> m_activeUniqueResp;
	std::vector<UniqueRespEntry> m_workingUniqueResp;
	std::vector<ComPrimitive::UniqueRespEntry> UniqueRespSnapshot(bool working) const;

	std::mutex m_callbackLock;
	CALLBACKFNC m_eventCallbackFnc;

	std::atomic<bool> m_running;
	std::thread m_runLoop;
	std::mutex m_runMutex;
	std::condition_variable m_runCv;

	std::mutex m_eventLock;
	std::queue<std::unique_ptr<PDU_EVENT_ITEM>> m_eventQueue;
	UNUM32 m_eventQueueLimit;
	UNUM32 m_eventQueueMode;

	std::mutex m_copLock;
	std::vector<std::shared_ptr<ComPrimitive>> m_copQueue;
	std::atomic<bool> m_txSuspended;
	std::atomic<UNUM32> m_lockMask;
	std::map<UNUM32, unsigned long> m_filterIds;
	unsigned long m_flowControlFilterId;

	UNUM32 m_hMod;
	UNUM32 m_hCLL;
	void* m_pCllTag;
	bool m_rawMode;
	std::atomic<T_PDU_STATUS> m_status;
	std::atomic<T_PDU_ERR_EVT> m_lastError;

	Protocol m_protocol;
	std::vector<PDU_PIN_DATA> m_pins;
	unsigned long m_j1962Pins;
	bool m_usePinSelect;
	bool m_isSingleWireCan;

	// J2534 specific
	unsigned long m_deviceID;
	unsigned long m_protocolID;
	unsigned long m_j2534ProtocolID;
	unsigned long m_channelID;
	bool m_channelShared;
	PassThruChannelManager::ChannelKey m_channelKey;
	unsigned long m_channelFlags = 0;
	bool m_channelManaged = false;
};
