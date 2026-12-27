#include "pch.h"
#include "ComLogicalLink.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"
#include "Logger.h"
#include "Settings.h"
#include "pdu_api.h"
#include "dpdu.h"

#include "ComPrimitive.h"
#include "PassThruChannelManager.h"
#include "CANComPrimitive.h"
#include "ISO14230ComPrimitive.h"
#include "ISO9141ComPrimitive.h"
#include "ISO15765ComPrimitive.h"
#include "KW82ComPrimitive.h"
#include "J1850ComPrimitive.h"
#include "DelayComPrimitive.h"

#include <thread>
#include <string>
#include <sstream>
#include <chrono>
#include <algorithm>

namespace
{
	void DestroyEventItem(PDU_EVENT_ITEM* pEvt)
	{
		if (pEvt != nullptr)
		{
			PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
		}
	}

	T_PDU_ERR_EVT MapJ2534Error(long ret)
	{
		switch (ret)
		{
		case ERR_TIMEOUT:
		case ERR_BUFFER_EMPTY:
			return PDU_ERR_EVT_RX_TIMEOUT;
		case ERR_INVALID_MSG:
			return PDU_ERR_EVT_FRAME_STRUCT;
		default:
			return PDU_ERR_EVT_TX_ERROR;
		}
	}

}

ComLogicalLink::ComLogicalLink(UNUM32 hMod, UNUM32 hCLL, unsigned long deviceID, enum Protocol protocol,
	void* pCllTag, bool rawMode, const PDU_PIN_DATA* pPins, UNUM32 numPins) :
	m_eventCallbackFnc(nullptr),
	m_running(false),
	m_eventQueueLimit(0),
	m_eventQueueMode(PDU_QUE_UNLIMITED),
	m_txSuspended(false),
	m_lockMask(0),
	m_flowControlFilterId(0),
	m_hMod(hMod),
	m_hCLL(hCLL),
	m_pCllTag(pCllTag),
	m_rawMode(rawMode),
	m_status(PDU_CLLST_OFFLINE),
	m_lastError(PDU_ERR_EVT_NOERROR),
	m_protocol(protocol),
	m_j1962Pins(0),
	m_usePinSelect(false),
	m_isSingleWireCan(false),
	m_deviceID(deviceID),
	m_protocolID(0),
	m_j2534ProtocolID(0),
	m_channelID(0),
	m_channelShared(false)
{
	if (pPins != nullptr && numPins > 0)
	{
		m_pins.assign(pPins, pPins + numPins);
	}

	// ISO 22900-2 PINTYPE values observed from Tech2Win:
	// 0x50 = HI, 0x51 = LOW, 0x55 = SINGLE.
	UNUM32 hiPin = 0, loPin = 0, singlePin = 0;
	for (const auto& pin : m_pins)
	{
		if (pin.DLCPinTypeId == 0x50)
		{
			hiPin = pin.DLCPinNumber;
		}
		else if (pin.DLCPinTypeId == 0x51)
		{
			loPin = pin.DLCPinNumber;
		}
		else if (pin.DLCPinTypeId == 0x55)
		{
			singlePin = pin.DLCPinNumber;
		}
	}

	if (m_protocol == CLL_CAN || m_protocol == CLL_ISO15765)
	{
		if (singlePin != 0)
		{
			// Single-wire CAN (e.g. pin 1 / GMLAN).
			m_j1962Pins = (singlePin << 8);
			m_usePinSelect = true;
			m_isSingleWireCan = true;
		}
		else if (hiPin != 0 && loPin != 0)
		{
			// Dual-wire CAN on arbitrary pin pair (6/14, 3/11, 12/13, ...).
			m_j1962Pins = (hiPin << 8) | loPin;
			m_usePinSelect = true;
		}
	}
	else if (m_protocol == CLL_J1850VPW)
	{
		// J1850 VPW: single bus pin (DLC pin 2 on GM Class 2). Pin type IDs
		// vary (Tech2Win uses 0x54), so fall back to the first pin number.
		UNUM32 vpwPin = singlePin != 0 ? singlePin : (m_pins.empty() ? 0 : m_pins.front().DLCPinNumber);
		if (vpwPin != 0)
		{
			m_j1962Pins = (vpwPin << 8);
			m_usePinSelect = true;
		}
	}
	else if (m_protocol == CLL_J1850PWM)
	{
		// J1850 PWM (Ford SCP): differential pair, VPW/PWM+ on pin 2, PWM- on pin 10.
		if (hiPin != 0 && loPin != 0)
		{
			m_j1962Pins = (hiPin << 8) | loPin;
			m_usePinSelect = true;
		}
		else if (m_pins.size() >= 2)
		{
			m_j1962Pins = (m_pins[0].DLCPinNumber << 8) | m_pins[1].DLCPinNumber;
			m_usePinSelect = true;
		}
	}
	else if (m_protocol == CLL_ISO14230 || m_protocol == CLL_ISO9141 || m_protocol == CLL_KW82)
	{
		// K-Line on a non-default pin (default J2534-1 K-line is pin 7).
		UNUM32 kPin = m_pins.empty() ? 0 : m_pins.front().DLCPinNumber;
		if (kPin != 0 && kPin != 7)
		{
			m_j1962Pins = (kPin << 8);
			m_usePinSelect = true;
		}
	}

	switch (protocol)
	{
	case CLL_ISO14230:
		m_protocolID = ISO14230;
		break;
	case CLL_ISO9141:
		m_protocolID = ISO9141;
		break;
	case CLL_KW82:
		m_protocolID = ISO9141;
		break;
	case CLL_CAN:
		m_protocolID = CAN;
		break;
	case CLL_ISO15765:
		m_protocolID = ISO15765;
		break;
	case CLL_J1850VPW:
		m_protocolID = J1850VPW;
		break;
	case CLL_J1850PWM:
		m_protocolID = J1850PWM;
		break;
	default:
		m_protocolID = 0;
		break;
	}
	m_j2534ProtocolID = m_protocolID;

	InitDefaultComParams();
}

ComLogicalLink::~ComLogicalLink()
{
	Disconnect();
}

std::string ComLogicalLink::ComParamKey(UNUM32 id)
{
	std::string name;
	if (GetPduObjectShortname(id, name))
	{
		return name;
	}
	return "#" + std::to_string(id);
}

UNUM32 ComLogicalLink::GetParam(const std::map<std::string, UNUM32>& buffer, const std::string& name, UNUM32 def)
{
	auto it = buffer.find(name);
	return (it != buffer.end()) ? it->second : def;
}

UNUM32 ComLogicalLink::DefaultBaudrate() const
{
	if (m_protocol == CLL_KW82)
	{
		return 8192;
	}
	if (m_protocol == CLL_J1850VPW)
	{
		return 10400; // SAE J1850 VPW
	}
	if (m_protocol == CLL_J1850PWM)
	{
		return 41666; // SAE J1850 PWM
	}
	if (m_protocol == CLL_CAN || m_protocol == CLL_ISO15765)
	{
		// GM GMLAN bus speeds by DLC pin pair (J1962_PINS = primary<<8 | secondary).
		const unsigned long primary = (m_j1962Pins >> 8) & 0xFF;
		const unsigned long secondary = m_j1962Pins & 0xFF;
		if (secondary == 0 && primary == 1)
		{
			return 33333; // SW-CAN (SAE J2411, pin 1)
		}
		if ((primary == 3 && secondary == 11) || (primary == 11 && secondary == 3))
		{
			return 95238; // MS-CAN (pins 3/11)
		}
		return 500000; // HS-CAN (pins 6/14) and unspecified CAN
	}
	return 10400;
}

void ComLogicalLink::InitDefaultComParams()
{
	const UNUM32 defaultBaud = DefaultBaudrate();

	// ISO 22900-2 ComParam defaults keyed by ODX/MDF shortname.
	m_activeComParams["CP_P1Max"] = 50;
	m_activeComParams["CP_P2Min"] = 25;
	m_activeComParams["CP_P2Max"] = 5000;
	m_activeComParams["CP_P3Min"] = 50;
	m_activeComParams["CP_P3Max"] = 5000;
	m_activeComParams["CP_P4Min"] = 5;
	m_activeComParams["CP_P4Max"] = 20;

	m_activeComParams["CP_Baudrate"] = defaultBaud;
	m_activeComParams["CP_ISO15765_BS"] = 0;
	m_activeComParams["CP_ISO15765_STmin"] = 0;
	m_activeComParams["CP_ISO15765_BS_TX"] = 0;
	m_activeComParams["CP_ISO15765_STMIN_TX"] = 0;

	// W0..W4 J2534 timing config defaults (milliseconds).
	m_activeComParams[ComParamKey(0x30)] = 300;
	m_activeComParams[ComParamKey(0x31)] = 300;
	m_activeComParams[ComParamKey(0x32)] = 300;
	m_activeComParams[ComParamKey(0x33)] = 300;
	m_activeComParams[ComParamKey(0x34)] = 300;

	// Legacy numeric ComParam IDs used by the unit tests (when no object name is registered).
	m_activeComParams[ComParamKey(0x10)] = 0;
	m_activeComParams[ComParamKey(0x11)] = 0;
	m_activeComParams[ComParamKey(0x12)] = 100;
	m_activeComParams[ComParamKey(0x13)] = 0;
	m_activeComParams[ComParamKey(0x20)] = 500000;

	m_workingComParams = m_activeComParams;
}

void ComLogicalLink::CopyWorkingToActive()
{
	std::lock_guard<std::mutex> lock(m_paramLock);
	m_activeComParams = m_workingComParams;
	m_activeUniqueResp = m_workingUniqueResp;
}

void ComLogicalLink::CopyActiveToWorking()
{
	std::lock_guard<std::mutex> lock(m_paramLock);
	m_workingComParams = m_activeComParams;
	m_workingUniqueResp = m_activeUniqueResp;
}

T_PDU_ERROR ComLogicalLink::GetComParam(UNUM32 paramId, PDU_PARAM_ITEM** pParamItem)
{
	if (pParamItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pParamItem = nullptr;

	std::string key = ComParamKey(paramId);
	UNUM32 value = 0;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		auto it = m_workingComParams.find(key);
		if (it == m_workingComParams.end())
		{
			return PDU_ERR_COMPARAM_NOT_SUPPORTED;
		}
		value = it->second;
	}

	// PDU_PARAM_ITEM is freed by PDUDestroyItem (PDU_IT_PARAM), which deletes[] pComParamData.
	auto* data = new UNUM8[sizeof(UNUM32)];
	memcpy(data, &value, sizeof(value));

	auto* item = new PDU_PARAM_ITEM;
	item->ItemType = PDU_IT_PARAM;
	item->ComParamId = paramId;
	item->ComParamClass = PDU_PC_COM;
	item->ComParamDataType = PDU_PT_UNUM32;
	item->pComParamData = data;

	LOGGER.logInfo("ComLogicalLink/GetComParam", "ParamId 0x%x (%s) = %u", paramId, key.c_str(), value);
	*pParamItem = item;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::SetComParam(PDU_PARAM_ITEM* pParamItem)
{
	if (pParamItem == nullptr || pParamItem->pComParamData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	// ISO 22900-2: PDU_PC_UNIQUE_ID ComParams may only be used with the
	// Unique Response ID Table functions, never PDUSetComParam.
	if (pParamItem->ComParamClass == PDU_PC_UNIQUE_ID)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	UNUM32 value = 0;
	if (pParamItem->ComParamDataType == PDU_PT_UNUM32)
	{
		value = *static_cast<UNUM32*>(pParamItem->pComParamData);
	}
	else if (pParamItem->ComParamDataType == PDU_PT_UNUM16)
	{
		value = *static_cast<UNUM16*>(pParamItem->pComParamData);
	}
	else if (pParamItem->ComParamDataType == PDU_PT_UNUM8)
	{
		value = *static_cast<UNUM8*>(pParamItem->pComParamData);
	}
	else
	{
		return PDU_ERR_COMPARAM_NOT_SUPPORTED;
	}

	std::string key = ComParamKey(pParamItem->ComParamId);
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		m_workingComParams[key] = value;
	}

	LOGGER.logInfo("ComLogicalLink/SetComParam", "ParamId 0x%x (%s) = %u (working buffer)",
		pParamItem->ComParamId, key.c_str(), value);

	// Physical ComParams take effect on PDUConnect / PDU_COPT_UPDATEPARAM; do not push them to
	// the J2534 channel on every SetComParam while communication is running.
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::SetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM* pTable)
{
	if (m_protocol != CLL_CAN && m_protocol != CLL_ISO15765)
	{
		return PDU_ERR_ID_NOT_SUPPORTED;
	}
	if (pTable == nullptr || pTable->ItemType != PDU_IT_UNIQUE_RESP_ID_TABLE ||
		(pTable->NumEntries > 0 && pTable->pUniqueData == nullptr))
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	std::vector<UniqueRespEntry> working;
	working.reserve(pTable->NumEntries);
	for (UNUM32 i = 0; i < pTable->NumEntries; ++i)
	{
		const PDU_ECU_UNIQUE_RESP_DATA& src = pTable->pUniqueData[i];
		if (src.NumParamItems > 0 && src.pParams == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		UniqueRespEntry entry;
		entry.id = src.UniqueRespIdentifier;
		for (UNUM32 j = 0; j < src.NumParamItems; ++j)
		{
			const PDU_PARAM_ITEM& param = src.pParams[j];
			if (param.ComParamClass != PDU_PC_UNIQUE_ID || param.pComParamData == nullptr)
			{
				return PDU_ERR_INVALID_PARAMETERS;
			}
			UNUM32 value = 0;
			if (param.ComParamDataType == PDU_PT_UNUM32)
			{
				value = *static_cast<const UNUM32*>(param.pComParamData);
			}
			else if (param.ComParamDataType == PDU_PT_UNUM16)
			{
				value = *static_cast<const UNUM16*>(param.pComParamData);
			}
			else if (param.ComParamDataType == PDU_PT_UNUM8)
			{
				value = *static_cast<const UNUM8*>(param.pComParamData);
			}
			else
			{
				return PDU_ERR_INVALID_PARAMETERS;
			}
			entry.params.push_back({ param.ComParamId, value });
			entry.paramsByName[ComParamKey(param.ComParamId)] = value;
		}
		working.push_back(std::move(entry));
	}

	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		m_workingUniqueResp = std::move(working);
	}
	LOGGER.logInfo("ComLogicalLink/SetUniqueRespIdTable", "stored %u entries (working buffer)", pTable->NumEntries);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::GetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM** pOut)
{
	if (pOut == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pOut = nullptr;
	if (m_protocol != CLL_CAN && m_protocol != CLL_ISO15765)
	{
		return PDU_ERR_ID_NOT_SUPPORTED;
	}

	// Deep copy of the working table, freed by PDUDestroyItem
	// (PDU_IT_UNIQUE_RESP_ID_TABLE). Before any Set call, spec requires a
	// single entry with UniqueRespIdentifier = PDU_ID_UNDEF.
	auto* item = new PDU_UNIQUE_RESP_ID_TABLE_ITEM;
	item->ItemType = PDU_IT_UNIQUE_RESP_ID_TABLE;

	std::lock_guard<std::mutex> lock(m_paramLock);
	if (m_workingUniqueResp.empty())
	{
		item->NumEntries = 1;
		item->pUniqueData = new PDU_ECU_UNIQUE_RESP_DATA[1];
		item->pUniqueData[0] = { PDU_ID_UNDEF, 0, nullptr };
	}
	else
	{
		item->NumEntries = static_cast<UNUM32>(m_workingUniqueResp.size());
		item->pUniqueData = new PDU_ECU_UNIQUE_RESP_DATA[item->NumEntries];
		for (UNUM32 i = 0; i < item->NumEntries; ++i)
		{
			const UniqueRespEntry& src = m_workingUniqueResp[i];
			item->pUniqueData[i].UniqueRespIdentifier = src.id;
			item->pUniqueData[i].NumParamItems = static_cast<UNUM32>(src.params.size());
			item->pUniqueData[i].pParams = item->pUniqueData[i].NumParamItems
				? new PDU_PARAM_ITEM[item->pUniqueData[i].NumParamItems] : nullptr;
			for (UNUM32 j = 0; j < item->pUniqueData[i].NumParamItems; ++j)
			{
				PDU_PARAM_ITEM& dst = item->pUniqueData[i].pParams[j];
				auto* data = new UNUM8[sizeof(UNUM32)];
				memcpy(data, &src.params[j].value, sizeof(UNUM32));
				dst.ItemType = PDU_IT_PARAM;
				dst.ComParamId = src.params[j].id;
				dst.ComParamDataType = PDU_PT_UNUM32;
				dst.ComParamClass = PDU_PC_UNIQUE_ID;
				dst.pComParamData = data;
			}
		}
	}

	*pOut = item;
	return PDU_STATUS_NOERROR;
}

std::vector<ComPrimitive::UniqueRespEntry> ComLogicalLink::UniqueRespSnapshot(bool working) const
{
	std::vector<ComPrimitive::UniqueRespEntry> out;
	std::lock_guard<std::mutex> lock(m_paramLock);
	const auto& srcTable = working ? m_workingUniqueResp : m_activeUniqueResp;
	out.reserve(srcTable.size());
	for (const auto& e : srcTable)
	{
		ComPrimitive::UniqueRespEntry dst;
		dst.Id = e.id;
		auto usdt = e.paramsByName.find("CP_CanRespUSDTId");
		if (usdt != e.paramsByName.end()) { dst.HasUsdtId = true; dst.UsdtId = usdt->second; }
		auto uudt = e.paramsByName.find("CP_CanRespUUDTId");
		if (uudt != e.paramsByName.end()) { dst.HasUudtId = true; dst.UudtId = uudt->second; }
		out.push_back(dst);
	}
	return out;
}

long ComLogicalLink::Connect()
{
	if (m_status.load() != PDU_CLLST_OFFLINE)
	{
		// Already connected (e.g. StartMsgFilters auto-connected, or the
		// host calls PDUConnect twice). Tech2Win expects success here.
		LOGGER.logInfo("ComLogicalLink/Connect", "already connected on channel %u, returning success", m_channelID);
		return STATUS_NOERROR;
	}

	// ISO 22900-2 Table 24: PDUConnect copies working ComParams into the active buffer.
	CopyWorkingToActive();

	UNUM32 baud = 0;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		baud = GetParam(m_activeComParams, "CP_Baudrate", DefaultBaudrate());
	}

	auto connectChannel = [&](bool usePinSelect) -> long
	{
		unsigned long proto = m_protocolID;
		unsigned long flags = 0;

		switch (m_protocol)
		{
		case CLL_ISO14230:
		case CLL_ISO9141:
		case CLL_KW82:
			proto = (usePinSelect && m_j1962Pins != 0)
				? ((m_protocol == CLL_ISO14230) ? ISO14230_PS : ISO9141_PS)
				: m_protocolID;
			flags = ISO9141_NO_CHECKSUM;
			break;
		case CLL_J1850VPW:
			proto = (usePinSelect && m_j1962Pins != 0) ? J1850VPW_PS : m_protocolID;
			flags = 0;
			break;
		case CLL_J1850PWM:
			proto = (usePinSelect && m_j1962Pins != 0) ? J1850PWM_PS : m_protocolID;
			flags = 0;
			break;
		case CLL_CAN:
		case CLL_ISO15765:
			if (usePinSelect && m_j1962Pins != 0)
			{
				bool singleWire = ((m_j1962Pins & 0xFF00) != 0) && ((m_j1962Pins & 0x00FF) == 0);
				if (m_protocol == CLL_ISO15765)
				{
					proto = singleWire ? SW_ISO15765_PS : ISO15765_PS;
				}
				else
				{
					proto = singleWire ? SW_CAN_PS : CAN_PS;
				}
				flags = 0;
			}
			else
			{
				proto = m_protocolID;
				flags = CAN_ID_BOTH;
			}
			break;
		default:
			return ERR_INVALID_PROTOCOL_ID;
		}

		// All physical channels are owned by PassThruChannelManager: identical
		// keys share one channel (refcounted), and acquiring a different
		// pin-select CAN bus parks the previously open one (dormant) so
		// single-transceiver adapters can switch buses on demand.
		const bool pinSelectCan = usePinSelect && m_j1962Pins != 0 &&
			(m_protocol == CLL_CAN || m_protocol == CLL_ISO15765);

		PassThruChannelManager::ChannelKey key;
		key.deviceId = m_deviceID;
		key.protocolId = proto;
		key.familyId = pinSelectCan ? PassThruChannelManager::kCanFamily : proto;
		key.baud = baud;
		key.j1962Pins = (usePinSelect && m_j1962Pins != 0) ? m_j1962Pins : 0;
		key.pinSelect = usePinSelect && m_j1962Pins != 0;

		auto lease = PassThruChannelManager::Instance().Acquire(key, flags);
		if (lease.status != STATUS_NOERROR)
		{
			return lease.status;
		}

		m_channelKey = key;
		m_channelFlags = flags;
		m_channelManaged = true;
		m_channelID = lease.channelId;
		m_channelShared = lease.shared;
		m_j2534ProtocolID = proto;

		if (pinSelectCan)
		{
			LOGGER.logInfo("ComLogicalLink/Connect",
				"%s J2534 channel %u for J1962_PINS=0x%04x (ProtocolID=0x%x%s)",
				lease.shared ? "Sharing" : "Opened", m_channelID, m_j1962Pins, proto,
				lease.physicalOpen ? ", physical bus switched" : "");
		}

		if (m_protocol == CLL_ISO15765 && (!m_channelShared || lease.physicalOpen))
		{
			SetupIso15765();
		}
		return STATUS_NOERROR;
	};

	long ret = ERR_FAILED;
	if (m_usePinSelect)
	{
		ret = connectChannel(true);
		if (ret != STATUS_NOERROR && m_isSingleWireCan && !Settings::AllowSwCanPinFallback)
		{
			// SW-CAN lives only on pin 1 via pin selection; the hardwired
			// fallback would silently talk on pins 6/14 instead. Fail loudly
			// (override with AllowSwCanPinFallback=1 in DPDUPassthru.ini).
			LOGGER.logError("ComLogicalLink/Connect",
				"J2534-2 pin selection for SW-CAN (pin 1) failed (%u); not falling back to wrong pins", ret);
		}
		else if (ret != STATUS_NOERROR && m_isSingleWireCan)
		{
			LOGGER.logWarn("ComLogicalLink/Connect",
				"J2534-2 pin selection for SW-CAN (pin 1) failed (%u), AllowSwCanPinFallback=1: falling back to default pins", ret);
			ret = connectChannel(false);
		}
		else if (ret != STATUS_NOERROR)
		{
			LOGGER.logWarn("ComLogicalLink/Connect", "J2534-2 pin selection failed (%u), falling back to default pins", ret);
			ret = connectChannel(false);
		}
	}
	else
	{
		ret = connectChannel(false);
	}

	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		if (_PassThruGetLastError != nullptr)
		{
			_PassThruGetLastError(err);
		}
		LOGGER.logError("ComLogicalLink/Connect", "_PassThruConnect failed %u, %s", ret, err);
		m_channelID = 0;
		SetLastError(MapJ2534Error(ret));
		return ret;
	}

	m_running.store(true);
	m_runLoop = std::thread(&ComLogicalLink::run, this);

	ApplyJ2534Config();
	LogDiscoveryInfo();
	m_status.store(PDU_CLLST_ONLINE);

	auto* statusEvt = new PDU_EVENT_ITEM;
	statusEvt->hCop = PDU_HANDLE_UNDEF;
	statusEvt->ItemType = PDU_IT_STATUS;
	statusEvt->pCoPTag = nullptr;
	statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
	SignalEvent(statusEvt);

	return ret;
}

long ComLogicalLink::Disconnect()
{
	if (m_status.load() == PDU_CLLST_OFFLINE && !m_running.load() && m_channelID == 0)
	{
		return STATUS_NOERROR;
	}

	m_running.store(false);
	{
		std::lock_guard<std::mutex> lock(m_runMutex);
		m_runCv.notify_all();
	}

	// Cancel all CoPs (spec 9.4.17.2.1 d): emit CANCELLED for each active/queued CoP.
	std::vector<std::shared_ptr<ComPrimitive>> cops;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		cops = m_copQueue;
		m_copQueue.clear();
	}
	for (const auto& cop : cops)
	{
		PDU_EVENT_ITEM* evt = nullptr;
		cop->Cancel(evt);
		SignalEvent(evt);
		cop->Destroy();
	}

	if (m_runLoop.joinable())
	{
		m_runLoop.join();
	}

	if (!m_channelShared)
	{
		ClearMsgFilters();
	}

	m_status.store(PDU_CLLST_OFFLINE);
	auto* statusEvt = new PDU_EVENT_ITEM;
	statusEvt->hCop = PDU_HANDLE_UNDEF;
	statusEvt->ItemType = PDU_IT_STATUS;
	statusEvt->pCoPTag = nullptr;
	statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
	SignalEvent(statusEvt);

	long ret = STATUS_NOERROR;
	if (m_channelManaged)
	{
		ret = PassThruChannelManager::Instance().Release(m_channelKey);
		m_channelManaged = false;
	}
	else if (m_channelID != 0 && _PassThruDisconnect != nullptr)
	{
		ret = _PassThruDisconnect(m_channelID);
		if (ret != STATUS_NOERROR)
		{
			LOGGER.logWarn("ComLogicalLink/Disconnect", "_PassThruDisconnect failed %u", ret);
		}
	}
	m_channelShared = false;
	m_channelID = 0;
	m_lockMask.store(0);
	return ret;
}

long ComLogicalLink::EnsureChannelActive()
{
	if (!m_channelManaged)
	{
		return ERR_INVALID_CHANNEL_ID;
	}

	PassThruChannelManager::Lease lease;
	long r = PassThruChannelManager::Instance().EnsureActive(m_channelKey, m_channelFlags, lease);
	if (r != STATUS_NOERROR)
	{
		return r;
	}

	m_channelID = lease.channelId;
	m_channelShared = lease.shared;

	if (lease.physicalOpen)
	{
		// Physical channel was closed/reopened (bus switch): message filters
		// and channel config were lost, so re-apply them.
		LOGGER.logInfo("ComLogicalLink/EnsureChannelActive",
			"Physical bus switched, re-applying channel config on channel %u", m_channelID);
		if (m_protocol == CLL_ISO15765)
		{
			SetupIso15765();
		}
		ApplyJ2534Config();
	}
	return STATUS_NOERROR;
}

// SAE J2534-2 s25 Discovery: log device/protocol capabilities once per
// connect (diagnostic only; failures are expected on J2534-1-only devices).
// GET_DEVICE_INFO/GET_PROTOCOL_INFO are called with ChannelID = DeviceID.
// Protocol-support values are packed 0xPPQQRRSS: QQ = _CHx count,
// RR = _PS count, SS = base protocol supported.
void ComLogicalLink::LogDiscoveryInfo()
{
	SPARAM devParams[3] = {
		{ DISCOVERY_ISO14230_SUPPORTED, 0, 0 },
		{ DISCOVERY_CAN_SUPPORTED, 0, 0 },
		{ DISCOVERY_ISO15765_SUPPORTED, 0, 0 },
	};
	SPARAM_LIST devList = { 3, devParams };
	long r = _PassThruIoctl(m_deviceID, GET_DEVICE_INFO, nullptr, &devList);
	if (r != STATUS_NOERROR)
	{
		LOGGER.logInfo("ComLogicalLink/Discovery", "GET_DEVICE_INFO failed %ld (J2534-1 device?)", r);
	}
	else
	{
		LOGGER.logInfo("ComLogicalLink/Discovery",
			"DeviceID %u: ISO14230 supported=%u value=0x%x, CAN supported=%u value=0x%x, ISO15765 supported=%u value=0x%x",
			m_deviceID,
			devParams[0].Supported, devParams[0].Value,
			devParams[1].Supported, devParams[1].Value,
			devParams[2].Supported, devParams[2].Value);
	}

	SPARAM protoParams[3] = {
		{ CAN_11_29_IDS_SUPPORTED, 0, 0 },
		{ CAN_MIXED_FORMAT_SUPPORTED, 0, 0 },
		{ MAX_FLOW_CONTROL_FILTER, 0, 0 },
	};
	SPARAM_LIST protoList = { 3, protoParams };
	unsigned long protoId = m_j2534ProtocolID;
	r = _PassThruIoctl(m_deviceID, GET_PROTOCOL_INFO, &protoId, &protoList);
	if (r != STATUS_NOERROR)
	{
		LOGGER.logInfo("ComLogicalLink/Discovery", "GET_PROTOCOL_INFO(proto=0x%x) failed %ld", protoId, r);
		return;
	}
	LOGGER.logInfo("ComLogicalLink/Discovery",
		"Protocol 0x%x: CAN 11/29-bit=%u (%u), CAN_MIXED_FORMAT=%u (%u), maxFlowFilters=%u (%u)",
		protoId,
		protoParams[0].Supported, protoParams[0].Value,
		protoParams[1].Supported, protoParams[1].Value,
		protoParams[2].Supported, protoParams[2].Value);
}

void ComLogicalLink::SetupIso15765()
{
	if (m_protocol != CLL_ISO15765)
	{
		return;
	}

	// SAE J2534-2 s8 Mixed Format Frames: allow raw CAN frames alongside
	// ISO15765 messages on this channel, so a CLL_CAN sharing this physical
	// channel (same pins/baud) does not get ERR_MSG_PROTOCOL_ID. Setting the
	// parameter clears the queues and deletes PASS/BLOCK filters, so do it
	// before any filter is created. Devices without the feature return
	// ERR_NOT_SUPPORTED here; that is expected on J2534-1-only interfaces.
	{
		SCONFIG mixedCfg = { CAN_MIXED_FORMAT, CAN_MIXED_FORMAT_ON };
		SCONFIG_LIST mixedList = { 1, &mixedCfg };
		long mr = _PassThruIoctl(m_channelID, SET_CONFIG, &mixedList, nullptr);
		if (mr == STATUS_NOERROR)
		{
			LOGGER.logInfo("ComLogicalLink/SetupIso15765", "CAN_MIXED_FORMAT_ON enabled on channel %u", m_channelID);
		}
		else
		{
			LOGGER.logInfo("ComLogicalLink/SetupIso15765",
				"CAN_MIXED_FORMAT_ON unavailable (%ld), raw CAN sharing may fail with ERR_MSG_PROTOCOL_ID", mr);
		}
	}

	SCONFIG config[4];
	config[0].Parameter = ISO15765_BS;
	config[0].Value = 0;
	config[1].Parameter = ISO15765_STMIN;
	config[1].Value = 0;
	config[2].Parameter = BS_TX;
	config[2].Value = 0;
	config[3].Parameter = STMIN_TX;
	config[3].Value = 0;

	SCONFIG_LIST configList;
	configList.NumOfParams = 4;
	configList.ConfigPtr = config;

	long ret = _PassThruIoctl(m_channelID, SET_CONFIG, &configList, nullptr);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/SetupIso15765", "SET_CONFIG failed %u, %s", ret, err);
	}

	// J2534 requires the associated CAN protocol ID and identical DataSize/TxFlags
	// in all three filter messages (J2534-2: CAN_PS / SW_CAN_PS for _PS channels).
	// Zero mask/pattern matches any CAN ID and satisfies 11-bit filter ID limits (0..0x7FF).
	unsigned long filterProto = CAN;
	if (m_j2534ProtocolID == ISO15765_PS)
	{
		filterProto = CAN_PS;
	}
	else if (m_j2534ProtocolID == SW_ISO15765_PS)
	{
		filterProto = SW_CAN_PS;
	}
	// All three messages must carry identical DataSize/TxFlags, and (without
	// ISO15765_ADDR_TYPE) DataSize must be 4: Data[0..3] is only the CAN ID
	// field. The device constructs the 0x30 flow-control frame itself from
	// the ISO15765_BS/STMIN config. Zero mask/pattern matches any CAN ID;
	// zero flow-control ID lets the device derive the FC ID from the matched
	// request. (An 0x30 byte at Data[0] reads as CAN ID 0x30000000 BE and
	// strict devices reject it: "Data[0:3] must be 0x00000000..0x000007FF".)
	PASSTHRU_MSG mask = { filterProto, 0, 0, 0, 4, 4, {0, 0, 0, 0} };
	PASSTHRU_MSG pattern = { filterProto, 0, 0, 0, 4, 4, {0, 0, 0, 0} };
	PASSTHRU_MSG flowControlMsg = { filterProto, 0, 0, 0, 4, 4, {0x00, 0x00, 0x00, 0x00} };

	m_flowControlFilterId = 0;
	ret = _PassThruStartMsgFilter(m_channelID, FLOW_CONTROL_FILTER, &mask, &pattern, &flowControlMsg, &m_flowControlFilterId);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/SetupIso15765", "FLOW_CONTROL_FILTER failed %u, %s", ret, err);
	}
	else
	{
		LOGGER.logInfo("ComLogicalLink/SetupIso15765", "ISO15765 configured with FLOW_CONTROL_FILTER (id=%u)", m_flowControlFilterId);
	}
}

long ComLogicalLink::ApplyJ2534Config()
{
	if (m_channelID == 0)
	{
		return ERR_INVALID_CHANNEL_ID;
	}

	std::map<std::string, UNUM32> params;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		params = m_activeComParams;
	}

	const UNUM32 defaultBaud = DefaultBaudrate();

	SCONFIG config[8];
	int configCount = 0;

	config[configCount].Parameter = DATA_RATE;
	config[configCount].Value = GetParam(params, "CP_Baudrate", defaultBaud);
	++configCount;

	if (m_protocol == CLL_ISO15765)
	{
		config[configCount].Parameter = ISO15765_BS;
		config[configCount].Value = GetParam(params, "CP_ISO15765_BS", GetParam(params, ComParamKey(0x10), 0));
		++configCount;
		config[configCount].Parameter = ISO15765_STMIN;
		config[configCount].Value = GetParam(params, "CP_ISO15765_STmin", GetParam(params, ComParamKey(0x11), 0));
		++configCount;
		config[configCount].Parameter = BS_TX;
		config[configCount].Value = GetParam(params, "CP_ISO15765_BS_TX", GetParam(params, ComParamKey(0x12), 0));
		++configCount;
		config[configCount].Parameter = STMIN_TX;
		config[configCount].Value = GetParam(params, "CP_ISO15765_STMIN_TX", GetParam(params, ComParamKey(0x13), 0));
		++configCount;
	}

	if (m_protocol == CLL_ISO14230 || m_protocol == CLL_KW82 || m_protocol == CLL_ISO9141)
	{
		// W0..W4 timing config (kept on legacy keys for proven hardware compatibility).
		const unsigned long wParams[] = { W0, W1, W2, W3, W4 };
		const std::string wKeys[] = { ComParamKey(0x30), ComParamKey(0x31),
			ComParamKey(0x32), ComParamKey(0x33), ComParamKey(0x34) };
		for (int i = 0; i < 5 && configCount < 8; ++i)
		{
			config[configCount].Parameter = wParams[i];
			config[configCount].Value = GetParam(params, wKeys[i].c_str(), 300);
			++configCount;
		}
		if (configCount < 8)
		{
			config[configCount].Parameter = FIVE_BAUD_MOD;
			config[configCount].Value = 1;
			++configCount;
		}
	}

	if (configCount == 0)
	{
		return STATUS_NOERROR;
	}

	SCONFIG_LIST configList;
	configList.NumOfParams = static_cast<UNUM32>(configCount);
	configList.ConfigPtr = config;

	long ret = _PassThruIoctl(m_channelID, SET_CONFIG, &configList, nullptr);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/ApplyJ2534Config", "SET_CONFIG failed %u, %s", ret, err);
		SetLastError(MapJ2534Error(ret));
	}
	else
	{
		LOGGER.logInfo("ComLogicalLink/ApplyJ2534Config", "Applied %d config params (DATA_RATE=%u)", configCount, config[0].Value);
	}

	return ret;
}

T_PDU_ERROR ComLogicalLink::GetStatus(T_PDU_STATUS& status)
{
	status = m_status.load();
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::GetStatus(UNUM32 hCoP, T_PDU_STATUS& status)
{
	std::shared_ptr<ComPrimitive> cop;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		for (const auto& entry : m_copQueue)
		{
			if (entry->getHandle() == hCoP)
			{
				cop = entry;
				break;
			}
		}
	}

	if (cop == nullptr || cop->getHandle() == 0)
	{
		status = PDU_COPST_FINISHED;
		return PDU_ERR_INVALID_HANDLE;
	}

	status = cop->GetStatus();
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::Cancel(UNUM32 hCoP)
{
	std::shared_ptr<ComPrimitive> cop;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		for (const auto& entry : m_copQueue)
		{
			if (entry->getHandle() == hCoP)
			{
				cop = entry;
				break;
			}
		}
	}

	if (cop == nullptr || cop->getHandle() == 0)
	{
		return PDU_ERR_INVALID_HANDLE;
	}

	PDU_EVENT_ITEM* evt = nullptr;
	cop->Cancel(evt);
	SignalEvent(evt);
	return PDU_STATUS_NOERROR;
}

UNUM32 ComLogicalLink::StartComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag)
{
	if (m_status.load() == PDU_CLLST_OFFLINE || m_channelID == 0)
	{
		LOGGER.logWarn("ComLogicalLink/StartComPrimitive", "CLL is not connected");
		return 0;
	}

	// Snapshot the Unique Response ID Table for this CoP before any buffer
	// juggling below: TempParamUpdate=1 attaches the working table, else active.
	const bool useWorkingUnique = pCopCtrlData != nullptr && pCopCtrlData->TempParamUpdate == 1;
	auto uniqueSnapshot = UniqueRespSnapshot(useWorkingUnique);

	// ISO 22900-2 9.4.17.2: TempParamUpdate attaches the working buffer to the CoP and
	// immediately restores the working buffer to the active buffer.
	if (pCopCtrlData != nullptr && pCopCtrlData->TempParamUpdate == 1)
	{
		CopyActiveToWorking();
	}

	std::shared_ptr<ComPrimitive> cop;

	switch (CoPType)
	{
	case PDU_COPT_DELAY:
	case PDU_COPT_UPDATEPARAM:
	case PDU_COPT_RESTORE_PARAM:
		cop = std::make_shared<DelayComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
		break;
	default:
		switch (m_protocol)
		{
		case CLL_ISO14230:
			cop = std::make_shared<ISO14230ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_ISO9141:
			cop = std::make_shared<ISO9141ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_KW82:
			cop = std::make_shared<KW82ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_CAN:
			cop = std::make_shared<CANComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_ISO15765:
			cop = std::make_shared<ISO15765ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_J1850VPW:
		case CLL_J1850PWM:
			cop = std::make_shared<J1850ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		default:
			LOGGER.logError("ComLogicalLink/StartComPrimitive", "Invalid protocol %u", m_protocol);
			return 0;
		}
		break;
	}

	cop->SetRawMode(m_rawMode);
	cop->SetJ2534ProtocolId(m_j2534ProtocolID);
	cop->SetUniqueRespTable(std::move(uniqueSnapshot));
	cop->SetChannelResolver([this]() -> unsigned long {
		return EnsureChannelActive() == STATUS_NOERROR ? static_cast<unsigned long>(m_channelID) : 0ul;
	});

	// ComParam buffer operations are executed when the UPDATEPARAM/RESTORE_PARAM CoP is queued.
	if (CoPType == PDU_COPT_UPDATEPARAM)
	{
		CopyWorkingToActive();
		ApplyJ2534Config();
	}
	else if (CoPType == PDU_COPT_RESTORE_PARAM)
	{
		CopyActiveToWorking();
	}

	{
		std::lock_guard<std::mutex> lock(m_copLock);
		m_copQueue.push_back(cop);
	}

	return cop->getHandle();
}

long ComLogicalLink::StartMsgFilter(unsigned long filterType)
{
	PDU_IO_FILTER_DATA filter = {};
	filter.FilterType = (filterType == PDU_FLT_BLOCK) ? PDU_FLT_BLOCK : PDU_FLT_PASS;
	filter.FilterNumber = 1;
	filter.FilterCompareSize = 4;

	PDU_IO_FILTER_LIST list = {};
	list.NumFilterEntries = 1;
	list.pFilterData = &filter;
	return StartMsgFilters(&list);
}

long ComLogicalLink::StartMsgFilters(const PDU_IO_FILTER_LIST* pFilters)
{
	if (pFilters == nullptr || (pFilters->NumFilterEntries > 0 && pFilters->pFilterData == nullptr))
	{
		return ERR_NULL_PARAMETER;
	}

	// Serialize against CoP execution on other CLLs (bus may switch).
	std::lock_guard<std::recursive_mutex> ioLock(ComPrimitive::IoMutex());

	if (!m_running.load() || m_channelID == 0)
	{
		// D-PDU host might not call PDUConnect before starting a message filter.
		long ret = Connect();
		if (ret != STATUS_NOERROR)
		{
			return ret;
		}
	}
	else
	{
		// Filters must be created on the currently active physical bus.
		long ret = EnsureChannelActive();
		if (ret != STATUS_NOERROR)
		{
			return ret;
		}
	}

	for (UNUM32 i = 0; i < pFilters->NumFilterEntries; ++i)
	{
		const PDU_IO_FILTER_DATA& filter = pFilters->pFilterData[i];
		unsigned long j2534FilterType = PASS_FILTER;
		if (filter.FilterType == PDU_FLT_BLOCK || filter.FilterType == PDU_FLT_BLOCK_UUDT)
		{
			j2534FilterType = BLOCK_FILTER;
		}
		else if (filter.FilterType != PDU_FLT_PASS && filter.FilterType != PDU_FLT_PASS_UUDT)
		{
			LOGGER.logWarn("StartMsgFilters", "Unsupported filterType 0x%x, defaulting to PASS_FILTER", filter.FilterType);
		}

		UNUM32 compareSize = std::min<UNUM32>(filter.FilterCompareSize, 12);
		unsigned long filterProtoId = (m_protocol == CLL_ISO15765)
			? ((m_j2534ProtocolID == ISO15765_PS) ? CAN_PS :
				((m_j2534ProtocolID == SW_ISO15765_PS) ? SW_CAN_PS : CAN))
			: m_j2534ProtocolID;
		PASSTHRU_MSG mask = { filterProtoId, 0, 0, 0, compareSize, compareSize, {} };
		PASSTHRU_MSG pattern = { filterProtoId, 0, 0, 0, compareSize, compareSize, {} };
		memcpy(mask.Data, filter.FilterMaskMessage, compareSize);
		memcpy(pattern.Data, filter.FilterPatternMessage, compareSize);

		unsigned long filterId = 0;
		long ret = _PassThruStartMsgFilter(m_channelID, j2534FilterType, &mask, &pattern, nullptr, &filterId);
		if (ret != STATUS_NOERROR)
		{
			char err[256] = { 0 };
			_PassThruGetLastError(err);
			LOGGER.logWarn("StartMsgFilters", "_PassThruStartMsgFilter ret: %d, %s", ret, err);
			SetLastError(MapJ2534Error(ret));
			return ret;
		}

		{
			std::lock_guard<std::mutex> lock(m_eventLock);
			if (filter.FilterNumber >= 1 && filter.FilterNumber <= 64)
			{
				m_filterIds[filter.FilterNumber] = filterId;
			}
		}
		LOGGER.logInfo("StartMsgFilters", "FilterNumber %u -> J2534 filterId %u", filter.FilterNumber, filterId);
	}

	return STATUS_NOERROR;
}

long ComLogicalLink::StopMsgFilter(UNUM32 filterNumber)
{
	unsigned long filterId = 0;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		auto it = m_filterIds.find(filterNumber);
		if (it == m_filterIds.end())
		{
			return ERR_INVALID_FILTER_ID;
		}
		filterId = it->second;
		m_filterIds.erase(it);
	}

	long ret = (m_channelID != 0) ? _PassThruStopMsgFilter(m_channelID, filterId) : STATUS_NOERROR;
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logWarn("StopMsgFilter", "_PassThruStopMsgFilter(%u) failed %u", filterId, ret);
	}
	return ret;
}

long ComLogicalLink::ClearMsgFilters()
{
	std::map<UNUM32, unsigned long> filters;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		filters.swap(m_filterIds);
	}

	long ret = STATUS_NOERROR;
	for (const auto& entry : filters)
	{
		if (m_channelID != 0)
		{
			long single = _PassThruStopMsgFilter(m_channelID, entry.second);
			if (single != STATUS_NOERROR)
			{
				ret = single;
			}
		}
	}
	return ret;
}

long ComLogicalLink::ClearRxBuffer()
{
	if (m_channelID == 0)
	{
		return STATUS_NOERROR;
	}
	return _PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
}

void ComLogicalLink::ClearEventQueue()
{
	std::queue<std::unique_ptr<PDU_EVENT_ITEM>> discarded;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		discarded.swap(m_eventQueue);
	}
	while (!discarded.empty())
	{
		DestroyEventItem(discarded.front().release());
		discarded.pop();
	}
}

void ComLogicalLink::ClearCopQueue()
{
	std::vector<std::shared_ptr<ComPrimitive>> cops;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		cops.swap(m_copQueue);
	}
	for (const auto& cop : cops)
	{
		PDU_EVENT_ITEM* evt = nullptr;
		cop->Cancel(evt);
		SignalEvent(evt);
		cop->Destroy();
	}
}

void ComLogicalLink::SetTxQueueSuspended(bool suspended)
{
	m_txSuspended.store(suspended);
	{
		std::lock_guard<std::mutex> lock(m_runMutex);
		m_runCv.notify_all();
	}
}

void ComLogicalLink::SetEventQueueProperties(UNUM32 queueSize, UNUM32 queueMode)
{
	std::lock_guard<std::mutex> lock(m_eventLock);
	m_eventQueueLimit = queueSize;
	m_eventQueueMode = queueMode;
}

T_PDU_ERROR ComLogicalLink::LockPduResource(UNUM32 lockMask)
{
	UNUM32 current = m_lockMask.load();
	if ((current & lockMask) != 0)
	{
		return PDU_ERR_RSC_LOCKED;
	}
	m_lockMask.store(current | lockMask);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::UnlockPduResource(UNUM32 lockMask)
{
	UNUM32 current = m_lockMask.load();
	if ((current & lockMask) != lockMask)
	{
		return PDU_ERR_RSC_NOT_LOCKED;
	}
	m_lockMask.store(current & ~lockMask);
	return PDU_STATUS_NOERROR;
}

void ComLogicalLink::RegisterEventCallback(CALLBACKFNC cb)
{
	std::lock_guard<std::mutex> lock(m_callbackLock);
	m_eventCallbackFnc = cb;
}

void ComLogicalLink::SignalEvents(CALLBACKFNC cb)
{
	if (cb != nullptr)
	{
		cb(PDU_EVT_DATA_AVAILABLE, m_hMod, m_hCLL, m_pCllTag, GetPduApiTag());
	}
}

void ComLogicalLink::NotifyEventAvailable()
{
	CALLBACKFNC cb = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_callbackLock);
		cb = m_eventCallbackFnc;
	}
	SignalEvents(cb);
}

void ComLogicalLink::QueueEvent(std::unique_ptr<PDU_EVENT_ITEM> pEvt)
{
	if (pEvt == nullptr)
	{
		return;
	}

	auto now = std::chrono::high_resolution_clock::now();
	pEvt->Timestamp = static_cast<UNUM32>(std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());

	std::unique_ptr<PDU_EVENT_ITEM> dropped;
	bool wasEmpty = false;
	bool dataLost = false;

	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		wasEmpty = m_eventQueue.empty();

		if (m_eventQueueMode == PDU_QUE_LIMITED && m_eventQueueLimit > 0 &&
			m_eventQueue.size() >= m_eventQueueLimit)
		{
			dataLost = true;
		}
		else if (m_eventQueueMode == PDU_QUE_CIRCULAR && m_eventQueueLimit > 0 &&
			m_eventQueue.size() >= m_eventQueueLimit)
		{
			dropped = std::move(m_eventQueue.front());
			m_eventQueue.pop();
			dataLost = true;
		}

		if (!dataLost)
		{
			LOGGER.logInfo("ComLogicalLink/QueueEvent", "Queued event %p", pEvt.get());
			m_eventQueue.push(std::move(pEvt));
		}
	}

	DestroyEventItem(dropped.release());

	if (dataLost)
	{
		CALLBACKFNC cb = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_callbackLock);
			cb = m_eventCallbackFnc;
		}
		if (cb != nullptr)
		{
			cb(PDU_EVT_DATA_LOST, m_hMod, m_hCLL, m_pCllTag, GetPduApiTag());
		}
	}
	else if (wasEmpty)
	{
		// ISO 22900-2 9.4.22 NOTE 1: callback on empty -> non-empty transition only.
		NotifyEventAvailable();
	}
}

void ComLogicalLink::QueueErrorEvent(UNUM32 hCoP, void* pCoPTag, T_PDU_ERR_EVT error)
{
	SetLastError(error);
	auto* evt = new PDU_EVENT_ITEM;
	evt->hCop = hCoP;
	evt->ItemType = PDU_IT_ERROR;
	evt->pCoPTag = pCoPTag;
	auto* data = new PDU_ERROR_DATA;
	data->ErrorCodeId = error;
	data->ExtraErrorInfoId = 0;
	evt->pData = data;
	SignalEvent(evt);
}

void ComLogicalLink::SignalEvent(PDU_EVENT_ITEM* pEvt)
{
	QueueEvent(std::unique_ptr<PDU_EVENT_ITEM>(pEvt));
}

bool ComLogicalLink::GetEvent(PDU_EVENT_ITEM* & pEvt)
{
	std::unique_ptr<PDU_EVENT_ITEM> evt;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		if (m_eventQueue.empty())
		{
			return false;
		}
		evt = std::move(m_eventQueue.front());
		m_eventQueue.pop();
	}

	std::shared_ptr<ComPrimitive> finishedCop;
	if (evt->ItemType == PDU_IT_STATUS && evt->pData != nullptr)
	{
		PDU_STATUS_DATA state = *static_cast<PDU_STATUS_DATA*>(evt->pData);
		if (state == PDU_COPST_FINISHED || state == PDU_COPST_CANCELLED)
		{
			std::lock_guard<std::mutex> lock(m_copLock);
			for (auto it = m_copQueue.begin(); it != m_copQueue.end(); ++it)
			{
				if ((*it)->getHandle() == evt->hCop)
				{
					finishedCop = *it;
					m_copQueue.erase(it);
					break;
				}
			}
		}
	}

	// ISO 22900-2 9.4.17.1: destroy the CoP when its final status item is read.
	if (finishedCop != nullptr)
	{
		finishedCop->Destroy();
	}

	pEvt = evt.release();
	return true;
}

bool ComLogicalLink::WaitRunLoop(UNUM32 milliseconds)
{
	std::unique_lock<std::mutex> lock(m_runMutex);
	m_runCv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this]() {
		return !m_running.load() || m_txSuspended.load();
	});
	return m_running.load() && !m_txSuspended.load();
}

void ComLogicalLink::run()
{
	LOGGER.logInfo("ComLogicalLink/run", "ChannelId %u RunLoop started...", m_channelID);

	while (m_running.load())
	{
		if (!WaitRunLoop(10))
		{
			continue;
		}

		std::vector<std::shared_ptr<ComPrimitive>> cops;
		{
			std::lock_guard<std::mutex> lock(m_copLock);
			for (auto it = m_copQueue.begin(); it != m_copQueue.end();)
			{
				if ((*it)->getHandle() == 0 || (*it)->GetStatus() == PDU_COPST_FINISHED ||
					(*it)->GetStatus() == PDU_COPST_CANCELLED)
				{
					it = m_copQueue.erase(it);
				}
				else
				{
					++it;
				}
			}
			cops = m_copQueue;
		}

		for (const auto& cop : cops)
		{
			if (!m_running.load())
			{
				break;
			}
			LOGGER.logInfo("ComLogicalLink/run", "Processing cop %u", cop->getHandle());
			ProcessCop(cop);
		}
	}

	LOGGER.logInfo("ComLogicalLink/run", "ChannelId %u RunLoop stopped", m_channelID);
}

void ComLogicalLink::ProcessCop(std::shared_ptr<ComPrimitive> cop)
{
	long ret = STATUS_NOERROR;
	PDU_EVENT_ITEM* pEvt = nullptr;

	cop->Execute(pEvt);
	SignalEvent(pEvt);
	pEvt = nullptr;

	// Serialize J2534 IO across all CLLs: EnsureChannelActive may disconnect
	// and reopen the physical channel (bus switch), which must not race
	// another CLL's in-flight read/write on the shared device. The lock is
	// released before ForceFinish (which joins the periodic-TX thread that
	// also takes this mutex).
	{
		std::unique_lock<std::recursive_mutex> ioLock;
		const bool ioCop = cop->getType() == PDU_COPT_STARTCOMM || cop->getType() == PDU_COPT_STOPCOMM ||
			cop->getType() == PDU_COPT_SENDRECV;
		if (ioCop)
		{
			ioLock = std::unique_lock<std::recursive_mutex>(ComPrimitive::IoMutex());
			// If another CLL switched the physical CAN bus away (single-
			// transceiver adapter), reopen this CLL's bus first.
			ret = EnsureChannelActive();
		}

		if (ret == STATUS_NOERROR)
		{
			switch (cop->getType())
			{
			case PDU_COPT_STARTCOMM:
				ret = StartComm(cop);
				break;
			case PDU_COPT_STOPCOMM:
				ret = StopComm(cop);
				break;
			case PDU_COPT_SENDRECV:
				ret = SendRecv(cop);
				break;
			case PDU_COPT_DELAY:
			case PDU_COPT_UPDATEPARAM:
			case PDU_COPT_RESTORE_PARAM:
				break;
			default:
				ret = ERR_FAILED;
				break;
			}
		}
	}
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		if (_PassThruGetLastError != nullptr)
		{
			_PassThruGetLastError(err);
		}
		LOGGER.logError("ComLogicalLink/ProcessCop", "Failed processing cop %u coptype %u, ret %u, %s",
			cop->getHandle(), cop->getType(), ret, err);

		// Report an asynchronous error and finish the CoP instead of retrying indefinitely.
		QueueErrorEvent(cop->getHandle(), cop->GetTag(), MapJ2534Error(ret));
	}

	cop->ForceFinish(pEvt);
	SignalEvent(pEvt);
}

long ComLogicalLink::StartComm(std::shared_ptr<ComPrimitive> cop)
{
	// Not all J2534 drivers implement CLEAR_RX_BUFFER; ignore failure here.
	_PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);

	long ret = STATUS_NOERROR;
	PDU_EVENT_ITEM* pEvt = nullptr;
	ret = cop->StartComm(m_channelID, pEvt);
	if (ret == STATUS_NOERROR)
	{
		QueueEvent(std::unique_ptr<PDU_EVENT_ITEM>(pEvt));

		m_status.store(PDU_CLLST_COMM_STARTED);
		auto* statusEvt = new PDU_EVENT_ITEM;
		statusEvt->hCop = PDU_HANDLE_UNDEF;
		statusEvt->ItemType = PDU_IT_STATUS;
		statusEvt->pCoPTag = nullptr;
		statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
		SignalEvent(statusEvt);
	}
	else
	{
		DestroyEventItem(pEvt);
	}

	return ret;
}

long ComLogicalLink::StopComm(std::shared_ptr<ComPrimitive> cop)
{
	PDU_EVENT_ITEM* pEvt = nullptr;
	long ret = cop->StopComm(m_channelID, pEvt);
	DestroyEventItem(pEvt);

	if (ret == STATUS_NOERROR)
	{
		m_status.store(PDU_CLLST_ONLINE);
		auto* statusEvt = new PDU_EVENT_ITEM;
		statusEvt->hCop = PDU_HANDLE_UNDEF;
		statusEvt->ItemType = PDU_IT_STATUS;
		statusEvt->pCoPTag = nullptr;
		statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
		SignalEvent(statusEvt);

		ret = _PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
	}

	return ret;
}

long ComLogicalLink::SendRecv(std::shared_ptr<ComPrimitive> cop)
{
	PDU_EVENT_ITEM* pEvt = nullptr;
	long ret = cop->SendRecv(m_channelID, pEvt);
	if (ret == STATUS_NOERROR)
	{
		SignalEvent(pEvt);
	}
	else
	{
		DestroyEventItem(pEvt);
	}

	return ret;
}
