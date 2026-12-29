#pragma once

#include "ComPrimitive.h"

class DelayComPrimitive : public ComPrimitive
{
public:
	DelayComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData,
		void* pCoPTag, unsigned long protocolID) :
		ComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, protocolID)
	{
	}

	virtual long StartComm(EventItemPtr& pEvt);
	virtual long StopComm(EventItemPtr& pEvt);
	virtual long SendRecv(EventItemPtr& pEvt);
};