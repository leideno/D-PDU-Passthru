#include "pch.h"
#include "pdu_api.h"
#include "DelayComPrimitive.h"
#include "Logger.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <chrono>
#include <thread>

long DelayComPrimitive::StartComm(EventItemPtr& pEvt)
{
	return STATUS_NOERROR;
}

long DelayComPrimitive::StopComm(EventItemPtr& pEvt)
{
	return STATUS_NOERROR;
}

long DelayComPrimitive::SendRecv(EventItemPtr& pEvt)
{
	if (m_CopCtrlData.Time > 0)
	{
		LOGGER.logInfo("ComPrimitive/Delay", "Delaying for %u ms", m_CopCtrlData.Time);
		std::this_thread::sleep_for(std::chrono::milliseconds(m_CopCtrlData.Time));
	}
	return STATUS_NOERROR;
}