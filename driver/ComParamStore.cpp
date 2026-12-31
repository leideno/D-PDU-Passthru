#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "ComParamStore.h"
#include "Logger.h"
#include "dpdu.h" // GetPduObjectShortname

#include <cstring>

std::string ComParamStore::KeyForId(UNUM32 id)
{
	std::string name;
	if (GetPduObjectShortname(id, name))
	{
		return name;
	}
	return "#" + std::to_string(id);
}

UNUM32 ComParamStore::GetParam(const std::map<std::string, UNUM32>& buffer, const std::string& name, UNUM32 def)
{
	auto it = buffer.find(name);
	return (it != buffer.end()) ? it->second : def;
}

void ComParamStore::InitDefaults(UNUM32 defaultBaud)
{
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
	m_activeComParams[KeyForId(0x30)] = 300;
	m_activeComParams[KeyForId(0x31)] = 300;
	m_activeComParams[KeyForId(0x32)] = 300;
	m_activeComParams[KeyForId(0x33)] = 300;
	m_activeComParams[KeyForId(0x34)] = 300;

	// Legacy numeric ComParam IDs used by the unit tests (when no object name is registered).
	m_activeComParams[KeyForId(0x10)] = 0;
	m_activeComParams[KeyForId(0x11)] = 0;
	m_activeComParams[KeyForId(0x12)] = 100;
	m_activeComParams[KeyForId(0x13)] = 0;
	m_activeComParams[KeyForId(0x20)] = 500000;

	m_workingComParams = m_activeComParams;
}

void ComParamStore::CopyWorkingToActive()
{
	std::lock_guard<std::mutex> lock(m_lock);
	m_activeComParams = m_workingComParams;
	m_activeUniqueResp = m_workingUniqueResp;
}

void ComParamStore::CopyActiveToWorking()
{
	std::lock_guard<std::mutex> lock(m_lock);
	m_workingComParams = m_activeComParams;
	m_workingUniqueResp = m_activeUniqueResp;
}

T_PDU_ERROR ComParamStore::GetComParam(UNUM32 paramId, PDU_PARAM_ITEM** pParamItem)
{
	if (pParamItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pParamItem = nullptr;

	std::string key = KeyForId(paramId);
	UNUM32 value = 0;
	{
		std::lock_guard<std::mutex> lock(m_lock);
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

T_PDU_ERROR ComParamStore::SetComParam(PDU_PARAM_ITEM* pParamItem)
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

	std::string key = KeyForId(pParamItem->ComParamId);
	{
		std::lock_guard<std::mutex> lock(m_lock);
		m_workingComParams[key] = value;
	}

	LOGGER.logInfo("ComLogicalLink/SetComParam", "ParamId 0x%x (%s) = %u (working buffer)",
		pParamItem->ComParamId, key.c_str(), value);

	// Physical ComParams take effect on PDUConnect / PDU_COPT_UPDATEPARAM; do not push them to
	// the J2534 channel on every SetComParam while communication is running.
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComParamStore::SetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM* pTable)
{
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
			entry.paramsByName[KeyForId(param.ComParamId)] = value;
		}
		working.push_back(std::move(entry));
	}

	{
		std::lock_guard<std::mutex> lock(m_lock);
		m_workingUniqueResp = std::move(working);
	}
	LOGGER.logInfo("ComLogicalLink/SetUniqueRespIdTable", "stored %u entries (working buffer)", pTable->NumEntries);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComParamStore::GetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM** pOut)
{
	if (pOut == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pOut = nullptr;

	// Deep copy of the working table, freed by PDUDestroyItem
	// (PDU_IT_UNIQUE_RESP_ID_TABLE). Before any Set call, spec requires a
	// single entry with UniqueRespIdentifier = PDU_ID_UNDEF.
	auto* item = new PDU_UNIQUE_RESP_ID_TABLE_ITEM;
	item->ItemType = PDU_IT_UNIQUE_RESP_ID_TABLE;

	std::lock_guard<std::mutex> lock(m_lock);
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

std::vector<ComPrimitive::UniqueRespEntry> ComParamStore::UniqueRespSnapshot(bool working) const
{
	std::vector<ComPrimitive::UniqueRespEntry> out;
	std::lock_guard<std::mutex> lock(m_lock);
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

UNUM32 ComParamStore::GetActiveParam(const std::string& name, UNUM32 def) const
{
	std::lock_guard<std::mutex> lock(m_lock);
	return GetParam(m_activeComParams, name, def);
}

std::map<std::string, UNUM32> ComParamStore::ActiveSnapshot() const
{
	std::lock_guard<std::mutex> lock(m_lock);
	return m_activeComParams;
}
