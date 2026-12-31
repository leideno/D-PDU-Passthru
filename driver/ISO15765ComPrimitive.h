#pragma once

#include "ComPrimitive.h"

class ISO15765ComPrimitive : public ComPrimitive
{
public:
	ISO15765ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData,
		void* pCoPTag, unsigned long protocolID) :
		ComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, protocolID)
	{
	}

	virtual long StartComm(EventItemPtr& pEvt);
	virtual long StopComm();
	virtual long SendRecv(EventItemPtr& pEvt);
};
