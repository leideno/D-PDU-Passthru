#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "pdu_api.h"
#include "J1850ComPrimitive.h"
#include "Logger.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <sstream>
#include <cstring>

// SAE J1850 (VPW/PWM) pass-through primitive. Unlike ISO14230 there is no
// FAST_INIT handshake: StartComm simply transmits the start frame. Frames
// are passed through in J2534 PASSTHRU_MSG form (no CAN-ID prefix).

namespace
{
	constexpr int POLL_TIMEOUT_MS = 10;
	constexpr int TIMEOUT_MS = 1000;

	void LogFrame(const char* tag, const UNUM8* data, unsigned long size)
	{
		LOGGER.logTraffic(tag, data, size);
		std::stringstream ss;
		ss << tag << ": ";
		for (unsigned long i = 0; i < size; ++i)
		{
			ss << std::hex << (int)data[i] << " ";
		}
		LOGGER.logInfo("ComPrimitive/J1850", ss.str().c_str());
	}
}

long J1850ComPrimitive::StartComm(EventItemPtr& pEvt)
{
	const unsigned long channelID = ResolveChannel();
	long ret = STATUS_NOERROR;

	if (m_CoPData.empty())
	{
		LOGGER.logWarn("ComPrimitive/J1850StartComm", "start request has no payload");
		return ERR_INVALID_MSG;
	}

	if (m_CoPData.size() > sizeof(PASSTHRU_MSG::Data))
	{
		LOGGER.logWarn("ComPrimitive/J1850StartComm", "request too large (%u bytes)", m_CoPData.size());
		return ERR_INVALID_MSG;
	}

	LogFrame("TX", m_CoPData.data(), static_cast<unsigned long>(m_CoPData.size()));

	unsigned long numMsgs = 1;
	unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
	PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, ApplyTxFlags(), 0, dataSize, dataSize, {} };
	memcpy(txMsg.Data, m_CoPData.data(), dataSize);

	ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logError("ComPrimitive/J1850StartComm", "_PassThruWriteMsgs failed %u", ret);
		return ret;
	}

	if (m_CopCtrlData.NumSendCycles != -1)
	{
		--m_CopCtrlData.NumSendCycles;
	}
	if (m_CopCtrlData.NumSendCycles == -1)
	{
		StartPeriodicTx();
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		PASSTHRU_MSG rxMsg = {};
		numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, TIMEOUT_MS);
		if (ret == STATUS_NOERROR)
		{
			if (m_CopCtrlData.NumReceiveCycles != -1)
			{
				--m_CopCtrlData.NumReceiveCycles;
			}
			LogFrame("RX", rxMsg.Data, rxMsg.DataSize);
			GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
		}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/J1850StartComm", "no J1850 response yet");
			ret = STATUS_NOERROR;
		}
	}

	return ret;
}

long J1850ComPrimitive::StopComm()
{
	const unsigned long channelID = ResolveChannel();
	StopPeriodicTx();
	long ret = _PassThruIoctl(channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logWarn("ComPrimitive/J1850StopComm", "CLEAR_RX_BUFFER failed %u", ret);
		return STATUS_NOERROR; // not all J2534 drivers implement it
	}
	return ret;
}

long J1850ComPrimitive::SendRecv(EventItemPtr& pEvt)
{
	const unsigned long channelID = ResolveChannel();
	long ret = STATUS_NOERROR;

	if (m_CopCtrlData.NumSendCycles > 0 || m_CopCtrlData.NumSendCycles == -1)
	{
		if (m_CoPData.size() > sizeof(PASSTHRU_MSG::Data))
		{
			LOGGER.logWarn("ComPrimitive/J1850SendRecv", "request too large (%u bytes)", m_CoPData.size());
			return ERR_INVALID_MSG;
		}

		LogFrame("TX", m_CoPData.data(), static_cast<unsigned long>(m_CoPData.size()));

		unsigned long numMsgs = 1;
		unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
		PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, ApplyTxFlags(), 0, dataSize, dataSize, {} };
		memcpy(txMsg.Data, m_CoPData.data(), dataSize);

		ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
		if (ret == STATUS_NOERROR)
		{
			if (m_CopCtrlData.NumSendCycles != -1)
			{
				--m_CopCtrlData.NumSendCycles;
			}
		}
		else
		{
			LOGGER.logError("ComPrimitive/J1850SendRecv", "_PassThruWriteMsgs failed %u", ret);
			return ret;
		}
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		PASSTHRU_MSG rxMsg = {};
		unsigned long numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, POLL_TIMEOUT_MS);
		if (ret == STATUS_NOERROR)
		{
			LogFrame("RX", rxMsg.Data, rxMsg.DataSize);
			if (m_CopCtrlData.NumReceiveCycles != -1)
			{
				--m_CopCtrlData.NumReceiveCycles;
			}
			GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
		}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/J1850SendRecv", "no J1850 response yet");
			ret = STATUS_NOERROR;
		}
	}

	return ret;
}
