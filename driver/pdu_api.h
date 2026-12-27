/* This header defines the D-PDU API (ISO 22900-2) interface types and constants used by this project. */


#ifndef __PDU_API_H
#define __PDU_API_H

// Elementary scalar types

typedef unsigned char      UNUM8;  // 8-bit unsigned integer
typedef signed char        SNUM8;  // 8-bit signed integer
typedef unsigned short     UNUM16;  // 16-bit unsigned integer
typedef signed short       SNUM16;  // 16-bit signed integer
typedef unsigned long      UNUM32;  // 32-bit unsigned integer
typedef signed long        SNUM32;  // 32-bit signed integer
typedef char               CHAR8;  // Single-byte character (Latin-1)


// ---- Named constants ----

// Item-kind codes for PDU data items
typedef enum E_PDU_IT
{
   PDU_IT_IO_UNUM32                = 0x1000,  // Control item carrying a 32-bit value
   PDU_IT_IO_PROG_VOLTAGE          = 0x1001,  // Control item for programming voltage
   PDU_IT_IO_BYTEARRAY             = 0x1002,  // Control item carrying a byte buffer
   PDU_IT_IO_FILTER                = 0x1003,  // Control item for message filtering
   PDU_IT_IO_EVENT_QUEUE_PROPERTY  = 0x1004,  // Control item describing the event queue
   PDU_IT_RSC_STATUS               = 0x1100,  // Item reporting resource state
   PDU_IT_PARAM                    = 0x1200,  // Item holding communication parameters
   PDU_IT_RESULT                   = 0x1300,  // Item holding a primitive's result
   PDU_IT_STATUS                   = 0x1301,  // Item notifying a status change
   PDU_IT_ERROR                    = 0x1302,  // Item notifying an error
   PDU_IT_INFO                     = 0x1303,  // Item conveying information
   PDU_IT_RSC_ID                   = 0x1400,  // Item listing resource identifiers
   PDU_IT_RSC_CONFLICT             = 0x1500,  // Item naming a resource conflict
   PDU_IT_MODULE_ID                = 0x1600,  // Item identifying a module
   PDU_IT_UNIQUE_RESP_ID_TABLE     = 0x1700,  // Item holding the unique-response table
   PDU_IT_IO_VEHICLE_ID_REQUEST    = 0x1800,  // Control item: ask DoIP entities to identify themselves
   PDU_IT_IO_ETH_SWITCH_STATE      = 0x1801,  // Control item: drive the Ethernet wake/activation line
   PDU_IT_IO_ENTITY_ADDRESS 	     = 0x1802,  // DoIP item carrying an entity address
   PDU_IT_IO_ENTITY_STATUS 	     = 0x1803  // DoIP item reporting entity state
} T_PDU_IT;

// Kinds of communication primitives
typedef enum E_PDU_COPT
{
   PDU_COPT_STARTCOMM            = 0x8001,  // Optionally begins talking to an ECU; details vary by protocol
   PDU_COPT_STOPCOMM             = 0x8002,  // Optionally ends talking to an ECU; details vary by protocol
   PDU_COPT_UPDATEPARAM          = 0x8003,  // Promotes a link's working parameters to its active set (set them first via PDUSetComParam)
   PDU_COPT_SENDRECV             = 0x8004,  // Transmits a request and collects any matching reply; see the PDU_COP_CTRL_DATA layout (11.1.3.17)
   PDU_COPT_DELAY                = 0x8005,  // Pause for the given interval before the next primitive runs
   PDU_COPT_RESTORE_PARAM        = 0x8006  // Inverse of the update operation: restores working values from the active set
} T_PDU_COPT;

// MDF object-kind codes
typedef enum E_PDU_OBJT
{
   PDU_OBJT_PROTOCOL  = 0x8021,  // Code for the PROTOCOL object
   PDU_OBJT_BUSTYPE   = 0x8022,  // Code for the BUSTYPE object
   PDU_OBJT_IO_CTRL   = 0x8023,  // Code for the IO_CTRL object
   PDU_OBJT_COMPARAM  = 0x8024,  // Code for the COMPARAM object
   PDU_OBJT_PINTYPE   = 0x8025,  // Code for the PINTYPE object
   PDU_OBJT_RESOURCE  = 0x8026  // Code for the RESOURCE object
} T_PDU_OBJT;

// State codes
typedef enum E_PDU_STATUS
{
/* Primitive states */
   PDU_COPST_IDLE         = 0x8010,  /* Primitive queued on its link, not yet started */
   PDU_COPST_EXECUTING    = 0x8011,  /* Primitive dequeued and currently running */
   PDU_COPST_FINISHED     = 0x8012,  /* Primitive completed; no more events for it */
   PDU_COPST_CANCELLED    = 0x8013,  /* Primitive aborted via PDUCancelComPrimitive; no more events for it */
   PDU_COPST_WAITING      = 0x8014,  /* Cyclic send primitive between cycles, awaiting its next slot */

/* Logical-link states */
   PDU_CLLST_OFFLINE      = 0x8050,  /* Link offline */
   PDU_CLLST_ONLINE       = 0x8051,  /* Link online */
   PDU_CLLST_COMM_STARTED = 0x8052,  /* Link communication begun (start-comm issued); now in transfer state */

/* Module states */
   PDU_MODST_READY     = 0x8060,  /* Module connected in this session and usable */
   PDU_MODST_NOT_READY = 0x8061,  /* Module connected but not yet usable; extra detail may appear in pExtraInfo (see PDUGetStatus), e.g. still busy after a reset IOCTL */
   PDU_MODST_NOT_AVAIL = 0x8062,  /* Module cannot be connected now, e.g. taken by another session or lost after being ready */
   PDU_MODST_AVAIL     = 0x8063  /* Module free to connect (not yet attached to any session; see PDUModuleConnect/Disconnect) */
} T_PDU_STATUS;


// Information-event codes
typedef enum E_PDU_INFO
{
   PDU_INFO_MODULE_LIST_CHG   = 0x8070,  /* Module roster changed; refresh it via PDUGetModuleIds (system callback) */
   PDU_INFO_RSC_LOCK_CHG      = 0x8071,  /* Lock state of a shared resource changed; query PDUGetResourceStatus (link callback) */
   PDU_INFO_PHYS_COMPARAM_CHG = 0x8072  /* Another link altered physical parameters on the shared resource (link callback) */
} T_PDU_INFO;

// Event-availability codes
typedef enum E_PDU_EVT_DATA
{
   PDU_EVT_DATA_AVAILABLE  = 0x0801,  /* Event pending for the application (error, status or result); fetch it with PDUGetEventItem */
   PDU_EVT_DATA_LOST       = 0x0802  /* Link dropped event data through queue overflow; purely informational, data is gone */
} T_PDU_EVT_DATA;


// Sentinel ID/handle values
#define PDU_ID_UNDEF     0xFFFFFFFE  /* Marker for an unset identifier */
#define PDU_HANDLE_UNDEF 0xFFFFFFFF  /* Marker for an unset handle */

// Filter-behaviour codes
typedef enum E_PDU_FILTER
{
   PDU_FLT_PASS       = 0x00000001,  /* Admit matching frames to the receive queue (any protocol) */
   PDU_FLT_BLOCK      = 0x00000002,  /* Reject matching frames from the receive queue (any protocol) */
   PDU_FLT_PASS_UUDT  = 0x00000011,  /* Admit matching UUDT frames only (ISO 15765) */
   PDU_FLT_BLOCK_UUDT = 0x00000012  /* Reject matching UUDT frames only (ISO 15765) */
} T_PDU_FILTER;

// Event-queue sizing policies
typedef enum E_PDU_QUEUE_MODE
{
   PDU_QUE_UNLIMITED  = 0x00000000,  /* Queue grows dynamically, ignoring QueueSize (the link default) */
   PDU_QUE_LIMITED    = 0x00000001,  /* Once full, arrivals are dropped */
   PDU_QUE_CIRCULAR   = 0x00000002  /* Once full, the oldest entry is evicted to make room */
} T_PDU_QUEUE_MODE;

// ODX parameter categories
typedef enum E_PDU_PC
{
   PDU_PC_TIMING       = 1,  // Timing parameters, e.g. gaps between bytes or request/response
   PDU_PC_INIT         = 2,  // Parameters used to establish communication, e.g. wake-up or trigger values
   PDU_PC_COM          = 3,  // Ordinary communication parameters
   PDU_PC_ERRHDL       = 4,  // Behaviour on failure, e.g. continue after a timeout or tear down and restart
   PDU_PC_BUSTYPE      = 5,  // Bus-specific parameters (e.g. bit rate); mostly hardware-affecting, mutable only by the first link owning the resource (PDUCreateComLogicalLink); later links on that resource inherit the first link's values
   PDU_PC_UNIQUE_ID    = 6,  // Tags a response so it can be attributed to a particular (physical or functional) ECU
   PDU_PC_TESTER_PRESENT = 7  // Tester-present parameters; exempt from temporary updates via TempParamUpdate, its own class lets apps/databases configure them distinctly
} T_PDU_PC;

// ODX parameter value types
typedef enum E_PDU_PT
{
   PDU_PT_UNUM8        = 0x00000101,  // Plain unsigned byte
   PDU_PT_SNUM8        = 0x00000102,  // Plain signed byte
   PDU_PT_UNUM16       = 0x00000103,  // Plain unsigned 16-bit value
   PDU_PT_SNUM16       = 0x00000104,  // Plain signed 16-bit value
   PDU_PT_UNUM32       = 0x00000105,  // Plain unsigned 32-bit value
   PDU_PT_SNUM32       = 0x00000106,  // Plain signed 32-bit value
   PDU_PT_BYTEFIELD    = 0x00000107,  // Byte-field value: UNUM8 array with capacity and current-length members (see B.2.3.1)
   PDU_PT_STRUCTFIELD  = 0x00000108,  // Struct-field value: void* to an array of structs described by ComParamStructType, with capacity and current-count members (see B.2.3.2)
   PDU_PT_LONGFIELD    = 0x00000109  // Long-field value: UNUM32 array with capacity and current-length members (see B.2.3.3)
} T_PDU_PT;

// Return codes
typedef enum E_PDU_ERROR
{
   PDU_STATUS_NOERROR              = 0x00000000,  /* Call succeeded */
   PDU_ERR_FCT_FAILED              = 0x00000001,  /* Generic call failure */
   PDU_ERR_RESERVED_1              = 0x00000010,  /* Reserved in ISO 22900-2 */
   PDU_ERR_COMM_PC_TO_VCI_FAILED   = 0x00000011,  /* Host-to-module communication broke down */
   PDU_ERR_PDUAPI_NOT_CONSTRUCTED  = 0x00000020,  /* API not yet constructed */
   PDU_ERR_SHARING_VIOLATION       = 0x00000021,  /* A second construct was attempted without destructing first */
   PDU_ERR_RESOURCE_BUSY           = 0x00000030,  /* Resource already taken */
   PDU_ERR_RESOURCE_TABLE_CHANGED  = 0x00000031,  /* Unused by this API */
   PDU_ERR_RESOURCE_ERROR          = 0x00000032,  /* Unused by this API */
   PDU_ERR_CLL_NOT_CONNECTED       = 0x00000040,  /* Link must not be offline for this operation */
   PDU_ERR_CLL_NOT_STARTED         = 0x00000041,  /* Link must have started communication for this operation */
   PDU_ERR_INVALID_PARAMETERS      = 0x00000050,  /* Bad argument supplied */
   PDU_ERR_INVALID_HANDLE          = 0x00000060,  /* Bad handle supplied */
   PDU_ERR_VALUE_NOT_SUPPORTED     = 0x00000061,  /* Unsupported option passed to PDUConstruct */
   PDU_ERR_ID_NOT_SUPPORTED        = 0x00000062,  /* Unsupported IOCTL identifier for this implementation */
   PDU_ERR_COMPARAM_NOT_SUPPORTED  = 0x00000063,  /* Unsupported ComParam identifier */
   PDU_ERR_COMPARAM_LOCKED         = 0x00000064,  /* Physical parameter locked by another link */
   PDU_ERR_TX_QUEUE_FULL           = 0x00000070,  /* Transmit queue full; primitive could not be queued */
   PDU_ERR_EVENT_QUEUE_EMPTY       = 0x00000071,  /* Event queue drained; nothing left to fetch */
   PDU_ERR_VOLTAGE_NOT_SUPPORTED   = 0x00000080,  /* Voltage value rejected by the module */
   PDU_ERR_MUX_RSC_NOT_SUPPORTED   = 0x00000081,  /* Pin/resource combination rejected by the module */
   PDU_ERR_CABLE_UNKNOWN           = 0x00000082,  /* Attached cable type unrecognised */
   PDU_ERR_NO_CABLE_DETECTED       = 0x00000083,  /* No cable sensed */
   PDU_ERR_CLL_CONNECTED           = 0x00000084,  /* Link already online */
   PDU_ERR_TEMPPARAM_NOT_ALLOWED   = 0x00000090,  /* Temporary change of physical parameters not permitted */
   PDU_ERR_RSC_LOCKED              = 0x000000A0,  /* Resource already locked */
   PDU_ERR_RSC_LOCKED_BY_OTHER_CLL = 0x000000A1,  /* Resource locked by a different link */
   PDU_ERR_RSC_NOT_LOCKED          = 0x000000A2,  /* Resource currently unlocked */
   PDU_ERR_MODULE_NOT_CONNECTED    = 0x000000A3,  /* Module not in ready state */
   PDU_ERR_API_SW_OUT_OF_DATE      = 0x000000A4,  /* API software lags the module software */
   PDU_ERR_MODULE_FW_OUT_OF_DATE   = 0x000000A5,  /* Module software lags the API software */
   PDU_ERR_PIN_NOT_CONNECTED       = 0x000000A6,  /* Pin not wired through the cable in use */
   PDU_ERR_IP_PROTOCOL_NOT_SUPPORTED                     = 0x000000B0,  /* IP flavour unsupported, e.g. IPv6 requested where the OS lacks/disables it */
   PDU_ERR_DOIP_ROUTING_ACTIVATION_FAILED                = 0x000000B1,  /* DoIP routing activation failed */
   PDU_ERR_DOIP_ROUTING_ACTIVATION_AUTHENTICATION_FAILED = 0x000000B2,  /* Activation refused for lack of authentication */
   PDU_ERR_DOIP_AMBIGUOUS_LOGICAL_ADDRESS                = 0x000000B3  /* Logical address shared by several DoIP entities inside one module, so the link cannot be opened unambiguously */
} T_PDU_ERROR;

#define PDU_CLLHDL_LICENSE_CHECK_FAILED 0x80000000

typedef enum E_PDU_ERR_EVT
{
   PDU_ERR_EVT_NOERROR              = 0x00000000,  /* No prior error for this handle (PDUGetLastError case) */
   PDU_ERR_EVT_FRAME_STRUCT         = 0x00000100,  /* Incoming protocol frame malformed, e.g. bad frame numbering or missing flow control */
   PDU_ERR_EVT_TX_ERROR             = 0x00000101,  /* Failure while transmitting a primitive's PDU */
   PDU_ERR_EVT_TESTER_PRESENT_ERROR = 0x00000102,  /* Tester-present send failed, or its expected reply never arrived */
   PDU_ERR_EVT_RSC_LOCKED           = 0x00000109,  /* Physical parameter skipped because of a physical lock */
   PDU_ERR_EVT_RX_TIMEOUT           = 0x00000103,  /* Response timer (such as P2Max) elapsed with nothing received */
   PDU_ERR_EVT_RX_ERROR             = 0x00000104,  /* Bus-level receive trouble, e.g. checksum mismatch */
   PDU_ERR_EVT_PROT_ERR             = 0x00000105,  /* Protocol layer could not process the primitive, e.g. its length */
   PDU_ERR_EVT_LOST_COMM_TO_VCI     = 0x00000106,  /* Module unreachable */
   PDU_ERR_EVT_VCI_HARDWARE_FAULT   = 0x00000107,  /* Module reported a hardware fault */
   PDU_ERR_EVT_INIT_ERROR           = 0x00000108  /* Protocol bring-up sequence failed */
} T_PDU_ERR_EVT;

// ---- API data structures ----

typedef struct
{
  UNUM32  ParamMaxLen;  /* Capacity of pDataArray in bytes; also the storage reserved before PDUGetComParam */
  UNUM32  ParamActLen;  /* Bytes currently valid in pDataArray */
  UNUM8   *pDataArray;  /* Byte-array storage */
} PDU_PARAM_BYTEFIELD_DATA;

typedef enum E_PDU_CPST
{
   PDU_CPST_SESSION_TIMING  = 0x00000001,  /* Session-timing struct kind */
   PDU_CPST_ACCESS_TIMING   = 0x00000002  /* Access-timing struct kind */
} T_PDU_CPST;

typedef struct
{
   T_PDU_CPST ComParamStructType;  /* Which struct layout pStructArray holds */
   UNUM32     ParamMaxEntries;  /* Capacity of pStructArray; storage reserved before PDUGetComParam; bounded by the MDF COMPARAM_REF MAX_VALUE */
   UNUM32     ParamActEntries;  /* Entries currently valid in pStructArray (within the MDF MIN_VALUE..MAX_VALUE range) */
   void*      pStructArray;  /* Struct array, interpreted per ComParamStructType */
} PDU_PARAM_STRUCTFIELD_DATA;

typedef struct
{
   UNUM16   session;  /* Diagnostic session index (ISO 15765-3) */
   UNUM8    P2Max_high;  /* High byte of the server P2 maximum for the active session, 1 ms units (CP_P2Max) */
   UNUM8    P2Max_low;  /* 1 ms units; part of CP_P2Min */
   UNUM8    P2Star_high;  /* High byte of the extended (NRC 0x78) server P2 maximum, 10 ms units (CP_P2Star) */
   UNUM8    P2Star_low;  /* 10 ms units; ECU-internal */
} PDU_PARAM_STRUCT_SESS_TIMING;

typedef struct
{
   UNUM8    P2Min;  /* Shortest request-to-response gap, 0.5 ms units (CP_P2Min) */
   UNUM8    P2Max;  /* Longest request-to-response gap; granularity per ISO 14230-2 table 5 (CP_P2Max) */
   UNUM8    P3Min;  /* Shortest gap from reply end to next request, 0.5 ms units (CP_P3Min) */
   UNUM8    P3Max;  /* Longest such gap, 250 ms units (CP_P3Max_Ecu / tester CP_P2Star) */
   UNUM8    P4Min;  /* Shortest inter-byte gap in a request, 0.5 ms units (CP_P4Min) */
   UNUM8    TimingSet;  /* Timing-set selector for holding several parameter sets */
} PDU_PARAM_STRUCT_ACCESS_TIMING;

typedef struct
{
   UNUM32   ParamMaxLen;  /* Capacity of pDataArray in bytes; storage reserved before PDUGetComParam */
   UNUM32   ParamActLen;  /* UNUM32 entries currently valid in pDataArray */
   UNUM32   *pDataArray;  /* 32-bit-word array storage */
} PDU_PARAM_LONGFIELD_DATA;

// Umbrella type: cast to the concrete item layout; used by PDUDestroyItem
typedef struct {
   T_PDU_IT ItemType;  /* Item-kind discriminator (see the item-type codes above) */
} PDU_ITEM;

// Umbrella for IOCTL payloads: cast pData to the IOCTL-specific layout; used by PDUIoctl
typedef struct {
   T_PDU_IT ItemType;  /* IOCTL code, one of the PDU_IT_IO_* values (Table D.1.1) */
   void *pData;  /* Address of the IOCTL-specific payload */
} PDU_DATA_ITEM;

// Programming-voltage payload (PDU_IT_IO_PROG_VOLTAGE)
typedef struct {
   UNUM32 ProgVoltage_mv;  /* Voltage level, millivolts */
   UNUM32 PinOnDLC;  /* DLC pin carrying the voltage */
} PDU_IO_PROG_VOLTAGE_DATA;

// Byte-buffer payload (PDU_IT_IO_BYTEARRAY)
typedef struct {
   UNUM32   DataSize;  /* Buffer length */
   UNUM8   *pData;  /* Buffer itself */
} PDU_IO_BYTEARRAY_DATA;

// Single receive-filter definition
typedef struct {
   T_PDU_FILTER FilterType;  /* Pass/block behaviour (see filter codes above) */
   UNUM32 FilterNumber;  /* Filter slot 1..64; identifies a filter for replacement/removal */
   UNUM32 FilterCompareSize;  /* Bytes of each message consulted, 1..12 */
   UNUM8 FilterMaskMessage[12];  /* Mask ANDed bitwise into every incoming frame; with CAN, 0xFF in the first four bytes pins the filter to one CAN ID, other masks admit/block groups of IDs */
   UNUM8 FilterPatternMessage[12];  /* Pattern compared against the masked frame; a match admits it for PASS or drops it for BLOCK (other outcomes invert), and received bytes beyond this pattern's length are don't-care */
} PDU_IO_FILTER_DATA;

// Filter list payload (PDU_IT_IO_FILTER)
typedef struct {
   UNUM32 NumFilterEntries;  /* Entries in the filter array */
   PDU_IO_FILTER_DATA *pFilterData;  /* Filter array */
} PDU_IO_FILTER_LIST;

// Event-queue payload (PDU_IT_IO_EVENT_QUEUE_PROPERTY)
typedef struct {
   UNUM32 QueueSize;  /* Queue capacity */
   T_PDU_QUEUE_MODE QueueMode;  /* Sizing policy (see queue-mode codes above) */
} PDU_IO_EVENT_QUEUE_PROPERTY_DATA;

// Resource-state record (consumed by PDUGetResourceStatus)
typedef struct {
   UNUM32   hMod;  /* Module handle (input) */
   UNUM32   ResourceId;  /* Resource identifier (input) */
   UNUM32   ResourceStatus;  /* State result (output; values per D.1.8) */
} PDU_RSC_STATUS_DATA;

typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_RSC_STATUS (input) */
   UNUM32  NumEntries;  /* Array capacity (input) */
   PDU_RSC_STATUS_DATA *pResourceStatusData;  /* Output array for resource states (input buffer) */
} PDU_RSC_STATUS_ITEM;

// Parameter item (PDUGetComParam / PDUSetComParam)
typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_PARAM */
   UNUM32   ComParamId;  /* Parameter identifier from the module's MDF */
   T_PDU_PT ComParamDataType;  /* Parameter value kind (see B.2.3) */
   T_PDU_PC ComParamClass;  /* Parameter category; bus-type and unique-ID parameters get special handling (see B.2.2) */
   void   *pComParamData;  /* Value storage, laid out per ComParamDataType */
} PDU_PARAM_ITEM;

// Module-identification record (PDUGetModuleIds)
typedef struct {
   UNUM32   ModuleTypeId;  /* Module type identifier */
   UNUM32   hMod;  /* Session-assigned module handle */
   CHAR8   *pVendorModuleName;  /* Vendor label uniquely naming the module, e.g. serial number or friendly name */
   CHAR8   *pVendorAdditionalInfo;  /* Further vendor-supplied text */
   T_PDU_STATUS ModuleStatus;  /* Module state as seen by this session */
} PDU_MODULE_DATA;

typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_MODULE_ID */
   UNUM32   NumEntries;  /* Entries filled into pModuleData */
   PDU_MODULE_DATA *pModuleData;  /* Module-record array */
} PDU_MODULE_ITEM;

// Resource-id results (PDUGetResourceIds)
typedef struct {
   UNUM32 hMod;  /* Module handle */
   UNUM32 NumIds;  /* Count of resources matching PDU_RSC_DATA */
   UNUM32 *pResourceIdArray;  /* Identifier array */
} PDU_RSC_ID_ITEM_DATA;

typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_RSC_ID (input) */
   UNUM32   NumModules;  /* Entries in pResourceIdDataArray */
   PDU_RSC_ID_ITEM_DATA *pResourceIdDataArray;  /* Per-module resource-id records */
} PDU_RSC_ID_ITEM;

// Resource descriptor (PDUGetResourceIds, PDUCreateComLogicalLink)
typedef struct {
   UNUM32   DLCPinNumber;  /* DLC pin number */
   UNUM32   DLCPinTypeId;  /* DLC pin identifier */
} PDU_PIN_DATA;

typedef struct {
   UNUM32   BusTypeId;  /* Bus-type identifier (input) */
   UNUM32   ProtocolId;  /* Protocol identifier (input) */
   UNUM32   NumPinData;  /* Entries in the pin array below */
   PDU_PIN_DATA *pDLCPinData;  /* Pin-record array */
} PDU_RSC_DATA;

// Conflicting-resource records (PDUGetConflictingResources)
typedef struct {
   UNUM32   hMod;  /* Module owning the conflicting resource */
   UNUM32   ResourceId;  /* Conflicting resource identifier */
} PDU_RSC_CONFLICT_DATA;

typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_RSC_CONFLICT */
   UNUM32   NumEntries;  /* Entries written to pRscConflictData */
   PDU_RSC_CONFLICT_DATA *pRscConflictData;  /* Conflict-record array */
} PDU_RSC_CONFLICT_ITEM;

// Unique-response table (PDUGetUniqueRespIdTable / PDUSetUniqueRespIdTable)
typedef struct {
   UNUM32 UniqueRespIdentifier;  /* Supplied by the application */
   UNUM32 NumParamItems;  /* Parameters defining this identifier */
   PDU_PARAM_ITEM *pParams;  /* Parameter list identifying one ECU response; contents are protocol-specific */
} PDU_ECU_UNIQUE_RESP_DATA;

typedef struct {
   T_PDU_IT ItemType;  /* Discriminator: PDU_IT_UNIQUE_RESP_ID_TABLE */
   UNUM32 NumEntries;  /* Table entries */
   PDU_ECU_UNIQUE_RESP_DATA *pUniqueData;  /* Per-response table entries */
} PDU_UNIQUE_RESP_ID_TABLE_ITEM;

// Event notification envelope
typedef struct {
   T_PDU_IT ItemType;  /* One of PDU_IT_RESULT / PDU_IT_STATUS / PDU_IT_ERROR / PDU_IT_INFO */
   UNUM32 hCop;  /* Originating primitive handle, or PDU_HANDLE_UNDEF when not from a primitive */
   void* pCoPTag;  /* Primitive tag; meaningless when hCop is PDU_HANDLE_UNDEF */
   UNUM32 Timestamp;  /* Event time, microseconds */
   void* pData;  /* Payload laid out per ItemType (see 11.1.4.11.1-11.1.4.11.4) */
} PDU_EVENT_ITEM;

// Status-change notice carried by PDU_IT_STATUS items
typedef T_PDU_STATUS PDU_STATUS_DATA;  /* Status value (sections D.1.4-D.1.6) */

// Information notice carried by PDU_IT_INFO items
typedef struct {
   T_PDU_INFO InfoCode;  /* Information code (Table D.7) */
   UNUM32 ExtraInfoData;  /* Optional supplementary value */
} PDU_INFO_DATA;

// Error notice carried by PDU_IT_ERROR items
typedef struct {
   T_PDU_ERR_EVT ErrorCodeId;  /* Binary error identifier */
   UNUM32 ExtraErrorInfoId;  /* Optional extra detail, rendered as text via the MDF; zero means none (Table D.18) */
} PDU_ERROR_DATA;

// Extra bytes attached to a result (header/footer)
typedef struct {
   UNUM32 NumHeaderBytes;  /* Header bytes present in pHeaderBytes */
   UNUM32 NumFooterBytes;  /* Footer bytes present in pFooterBytes (e.g. J1850 PWM framing start or ISO 14230 checksum position); zero when the message carries no extra bytes */
   UNUM8* pHeaderBytes;  /* Response header bytes; NULL when NumHeaderBytes is zero */
   UNUM8* pFooterBytes;  /* Response footer bytes; NULL when NumFooterBytes is zero */
} PDU_EXTRA_INFO;

// Byte-flag bundle
typedef struct {
   UNUM32 NumFlagBytes;  /* Flag bytes in pFlagData */
   UNUM8 *pFlagData;  /* Flags for TxFlag, RxFlag and CllCreateFlag (section D.2) */
} PDU_FLAG_DATA;

// Received-data notice carried by PDU_IT_RESULT items
typedef struct {
   PDU_FLAG_DATA RxFlag;  /* Receive-side flags (RxFlag definition) */
   UNUM32    UniqueRespIdentifier;  /* Identifier of the matched ECU response */
   UNUM32    AcceptanceId;  /* AcceptanceId copied from the matched expected-response entry; on multiple matches the earliest entry in the array wins */
	PDU_FLAG_DATA  TimestampFlags;  /* Bit-oriented timestamp-validity flags; zero invalidates the timestamps that follow */
	UNUM32 	TxMsgDoneTimestamp;  /* Transmission-complete time, microseconds */
	UNUM32 	StartMsgTimestamp;  /* Transmission-start time, microseconds */
   PDU_EXTRA_INFO *pExtraInfo;  /* Extra data when non-NULL; enabled via the ENABLE_EXTRA_INFO TxFlag bit */
   UNUM32    NumDataBytes;  /* Payload length; in raw mode this spans header, checksum, payload and any extra bytes */
   UNUM8    *pDataBytes;  /* Payload storage in API memory; non-raw mode strips header/CAN-ID/checksum, raw mode keeps the ECU bytes verbatim, and for ISO 15765 / ISO 11898 / J1939 the first four bytes are the CAN ID (11/29-bit) plus an optional extended-address byte (Table D.14) */
} PDU_RESULT_DATA;

// Version block (PDUGetVersion)
typedef struct {
   UNUM32   MVCI_Part1StandardVersion;  /* Supported MVCI part-1 release (version encoding as specified) */
   UNUM32   MVCI_Part2StandardVersion;  /* Supported MVCI part-2 release (version encoding as specified) */
   UNUM32   HwSerialNumber;  /* Module serial number, vendor-assigned */
   CHAR8    HwName[64];  /* Hardware name, null-terminated */
   UNUM32   HwVersion;  /* Hardware release (version encoding as specified) */
   UNUM32   HwDate;  /* Hardware build date (date encoding as specified) */
   UNUM32   HwInterface;  /* Hardware interface kind */
   CHAR8    FwName[64];  /* Firmware name present in the module */
   UNUM32   FwVersion;  /* Firmware release (version encoding as specified) */
   UNUM32   FwDate;  /* Firmware build date (date encoding as specified) */
   CHAR8    VendorName[64];  /* Vendor name, null-terminated */
   CHAR8    PDUApiSwName[64];  /* API software name, null-terminated */
   UNUM32   PDUApiSwVersion;  /* API software release (version encoding as specified) */
   UNUM32   PDUApiSwDate;  /* API software build date (date encoding as specified) */
} PDU_VERSION_DATA;

// Expected-response descriptor
typedef struct {
   UNUM32   ResponseType;  /* Zero for a positive reply, positive for a negative one */
   UNUM32   AcceptanceId;  /* Application-assigned tag echoed back in PDU_RESULT_DATA to show which expectation matched */
   UNUM32   NumMaskPatternBytes;  /* Length of mask and pattern */
   UNUM8   *pMaskData;  /* Mask bytes: 1 bits must match, 0 bits are ignored */
   UNUM8   *pPatternData;  /* Pattern bytes checked after masking */
   UNUM32	NumUniqueRespIds;  /* Identifiers in the array below; zero accepts any unique-response identifier */
   UNUM32	*pUniqueRespIds;  /* Identifiers a response may carry and still match this expectation */
} PDU_EXP_RESP_DATA;

// Primitive launch controls (PDUStartComPrimitive)
typedef struct {
   UNUM32   Time;  /* Cyclic period or, for PDU_COPT_DELAY, the delay, in milliseconds */
   SNUM32   NumSendCycles;  /* Send repetitions; -1 means repeat indefinitely */
   SNUM32   NumReceiveCycles;  /* Receive repetitions; -1 repeats indefinitely, -2 awaits several replies from one or more ECUs */
   UNUM32   TempParamUpdate;  /* Temporary-parameter selection: 0 binds the active set for the primitive's lifetime (immune to later PDU_COPT_UPDATEPARAM), 1 binds the working set/table (immune to later PDUSetComParam) and restores it to the active set on return from PDUStartComPrimitive */
   PDU_FLAG_DATA TxFlag;  /* Protocol-specific transmit flags (TxFlag, section D.2.1) */
   UNUM32   NumPossibleExpectedResponses;  /* Entries in pExpectedResponseArray */
   PDU_EXP_RESP_DATA *pExpectedResponseArray;  /* Expected-response array (section 11.1.3.18) */
} PDU_COP_CTRL_DATA;

#define MAX_MSG_LEN 8

#define SFTNG_CAN_MSG_FLAG_RECEIVE_FRAME     0x0001  /* Flag: ordinary (non-error) received frame */
#define SFTNG_CAN_MSG_FLAG_ERROR_FRAME       0x0002  /* Flag: CAN error frame */
#define SFTNG_CAN_MSG_FLAG_REMOTE_FRAME      0x0004  /* Flag: remote frame (unsupported) */
#define SFTNG_CAN_MSG_FLAG_EXT_ID            0x0008  /* Flag: extended (29-bit) identifier in use */
#define SFTNG_CAN_MSG_FLAG_ACK_FRAME         0x0010  /* Flag: transmission acknowledged (Tx-ACK) */
#define SFTNG_CAN_MSG_FLAG_BUFFER_OVERRUN    0x0020  /* Flag: receive buffer overran */

typedef enum E_SE_CAN_EVENT_TYPE  /* Possible CAN event kinds */
{
   SE_RECEIVE_MSG,  /* A frame arrived */
   SE_CHIP_STATE_MSG,  /* Controller state changed */
   SE_TRANSMIT_MSG  /* A frame was sent */
}T_SE_CAN_EVENT_TYPE;

typedef enum E_SE_CAN_CHIP_STATE  /* Possible CAN controller states */
{
   SE_CCS_BUS_OFF,
   SE_CCS_ERROR_ACTIVE,
   SE_CCS_ERROR_PASSIVE,
   SE_CCS_ERROR_WARNING,
   SE_CCS_UNKNOW = 0xFF
}T_SE_CAN_CHIP_STATE;

typedef struct _PDU_SE_CAN_MSG  /* One CAN frame, described */
{
   UNUM32    id;  /* CAN identifier, standard or extended per flags */
   UNUM16    flags;  /* OR of the SFTNG_CAN_MSG_FLAG_* bits above */
   UNUM8     dlc;  /* Payload length code */
   UNUM8     data [MAX_MSG_LEN];  /* Frame payload bytes */
}T_PDU_SE_CAN_MSG;

typedef struct _PDU_SE_CAN_CHIP_STATE  /* Snapshot of CAN controller state */
{
   T_SE_CAN_CHIP_STATE chipState;  /* Controller state */
   UNUM8  TxErrorCounter;  /* Transmit error tally */
   UNUM8  RxErrorCounter;  /* Receive error tally */
}T_PDU_SE_CAN_CHIP_STATE;

union PDU_SE_EVENT_DATA  /* Event payload union */
{  /* Holds one of: */
   T_PDU_SE_CAN_MSG  canMsg;  /* a frame, or */
   T_PDU_SE_CAN_CHIP_STATE chipStateMsg;  /* a controller-state snapshot */
};

typedef struct _PDU_SE_CAN_EVENT
{
   T_SE_CAN_EVENT_TYPE tEventType;  /* Kind of this CAN event */
   UNUM32 timeStamp;  /* Event time; disregarded when sending */
   union PDU_SE_EVENT_DATA eventData;  /* Payload selected by tEventType: frame or state snapshot */
} T_PDU_SE_CAN_EVENT;


// IP addressing for PDU_IO_VEHICLE_ID_REQUEST
typedef struct {
	UNUM32	IpVersion;  /* Protocol family for discovery: 4 or 6 */
	UNUM8	  *pAddress;  /* Broadcast (v4, 4 bytes) or multicast (v6, 16 bytes) address, network byte order */
} PDU_IP_ADDR_INFO;

// Payload for the vehicle-identification IOCTL
typedef struct {
	UNUM32	PreselectionMode;  /* Entity preselection: 0 none, 1 by VIN, 2 by EID */
	CHAR8*	PreselectionValue;  /* Null-terminated text for the preselection (VIN or EID per the mode) */
	UNUM32	CombinationMode;  /* Grouping: 0 none, 1 shared VIN, 2 shared group ID, 3 all entities (into DoIP-Vehicle / DoIP-Group / DoIP-Collection modules) */
	UNUM32	VehicleDiscoveryTime;  /* Discovery wait: zero returns at once, otherwise milliseconds */
	UNUM32	NumDestinationAddresses;  /* Destination-address count; zero selects the default */
	PDU_IP_ADDR_INFO *pDestinationAddresses;  /* Addresses to broadcast/multicast discovery requests to */
} PDU_IO_VEHICLE_ID_REQUEST;

typedef struct {
   UNUM32	EthernetSenseState;  /* Ethernet activation-line state: 0 off, 1 on */
	UNUM32	EthernetActPinNumber;  /* DLC pin of that line; ISO 13400-2 default is pin 8 */
} PDU_IO_ETH_SWITCH_STATE;


typedef struct {
   PDU_IP_ADDR_INFO *pDestinationAddresses;
} PDU_IO_PWR_MODE_REQUEST;


// Application callback signature
typedef void (__stdcall *CALLBACKFNC)(T_PDU_EVT_DATA eventType, UNUM32 hMod, UNUM32 hCLL, void *pCllTag, void *pAPITag);

#endif  /* end of include guard */
