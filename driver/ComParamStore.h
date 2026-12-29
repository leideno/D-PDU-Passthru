#pragma once

#include "pdu_api.h"
#include "ComPrimitive.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

// Owns a logical link's ComParam state: the active/working parameter
// buffers (ISO 22900-2 Table 24 semantics) and the Unique Response ID
// Tables, all guarded by one lock. Extracted from ComLogicalLink so the
// link class only coordinates sessions/queues/events. Parameters are
// keyed by their MDF shortname when known, or "#<id>" for raw numeric IDs.
// Protocol gating (UniqueResp only on CAN/ISO15765) stays in the link.
class ComParamStore
{
public:
	static std::string KeyForId(UNUM32 id);
	static UNUM32 GetParam(const std::map<std::string, UNUM32>& buffer, const std::string& name, UNUM32 def);

	void InitDefaults(UNUM32 defaultBaud);
	void CopyWorkingToActive();
	void CopyActiveToWorking();

	T_PDU_ERROR GetComParam(UNUM32 paramId, PDU_PARAM_ITEM** pParamItem);
	T_PDU_ERROR SetComParam(PDU_PARAM_ITEM* pParamItem);
	T_PDU_ERROR SetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM* pTable);
	T_PDU_ERROR GetUniqueRespIdTable(PDU_UNIQUE_RESP_ID_TABLE_ITEM** pOut);
	std::vector<ComPrimitive::UniqueRespEntry> UniqueRespSnapshot(bool working) const;

	UNUM32 GetActiveParam(const std::string& name, UNUM32 def) const;
	std::map<std::string, UNUM32> ActiveSnapshot() const;

private:
	struct UniqueRespParam { UNUM32 id; UNUM32 value; };
	struct UniqueRespEntry
	{
		UNUM32 id = PDU_ID_UNDEF;
		std::vector<UniqueRespParam> params;              // as installed (for Get)
		std::map<std::string, UNUM32> paramsByName;     // shortname -> value (for matching)
	};

	mutable std::mutex m_lock;
	std::map<std::string, UNUM32> m_activeComParams;
	std::map<std::string, UNUM32> m_workingComParams;
	std::vector<UniqueRespEntry> m_activeUniqueResp;
	std::vector<UniqueRespEntry> m_workingUniqueResp;
};
