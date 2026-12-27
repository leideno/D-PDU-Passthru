#pragma once

#include "ComPrimitive.h"

class J1850ComPrimitive : public ComPrimitive
{
public:
	J1850ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, unsigned long protocolID)
		: ComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, protocolID) {}

	long StartComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;
	long StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;
	long SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;
};
