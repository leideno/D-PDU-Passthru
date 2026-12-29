#pragma once

#include "ComPrimitive.h"

// K-Line (ISO 14230 / ISO 9141) primitive. The two protocols share this
// implementation; they differ only in the J2534 init ioctl issued by
// StartComm (FAST_INIT for ISO 14230, FIVE_BAUD_INIT for ISO 9141) and in
// log labelling. KW82 remains separate: different init sequence, RX-first
// SendRecv ordering, and end-session handling.
class KLineComPrimitive : public ComPrimitive
{
public:
	enum class InitMode
	{
		FastInit,    // ISO 14230
		FiveBaudInit // ISO 9141
	};

	KLineComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData,
		void* pCoPTag, unsigned long protocolID, InitMode initMode, const char* protocolName) :
		ComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, protocolID),
		m_initMode(initMode), m_protocolName(protocolName)
	{
	}

	long StartComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;
	long StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;
	long SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) override;

private:
	bool TesterPresentWorkaround(PDU_EVENT_ITEM*& pEvt);
	long CheckDestinationAddress(unsigned long channelID);

	InitMode m_initMode;
	const char* m_protocolName;
};
