#pragma once

#include "ComPrimitive.h"

class J1850ComPrimitive : public ComPrimitive
{
public:
	J1850ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, unsigned long protocolID)
		: ComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, protocolID) {}

	long StartComm(EventItemPtr& pEvt) override;
	long StopComm(EventItemPtr& pEvt) override;
	long SendRecv(EventItemPtr& pEvt) override;
};
