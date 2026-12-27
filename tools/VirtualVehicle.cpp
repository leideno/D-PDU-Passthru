// GCC 16 emits a false-positive -Warray-bounds for inlined vector insert
// sequences in SendIsoTp (verified: ranges are within the vectors).
#pragma GCC diagnostic ignored "-Warray-bounds"

// VirtualVehicle - a software ECU on a real J2534 adapter.
//
// Loads any J2534 DLL (Scanmatik, Godiag GD101, Mongoose, ...), opens a raw
// CAN channel, and answers diagnostic requests like a Saab 9-3 NG ECU:
//   HS-CAN (pins 6/14, 500 kbit/s):  engine 0x7E0->0x7E8, transmission 0x7E2->0x7EA
//   SW-CAN (pin 1, 33.333 kbit/s):   body module 0x245->0x645 (extended addressing)
//
// Wire the adapter under test (running DPDUPassthru + Tech2Win) CAN-H<->CAN-H,
// CAN-L<->CAN-L (pins 6/14) or pin1<->pin1 for SW-CAN, plus a ground wire,
// then run this tool on the second adapter. All frames are logged so the
// tester side can be driven and observed without a car.
//
// Usage:
//   VirtualVehicle.exe [--dll=PATH] [--list] [--bus=hscan|swcan]
//                      [--id-le] [--duration=SEC]
//
// Raw CAN + onboard ISO-TP keeps this independent of the adapter's own
// ISO15765 implementation, which varies widely between devices.

#include <windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <atomic>
#include <algorithm>

#include "../driver/j2534/j2534_v0404.h"

typedef long (J2534_API* PTOPEN)(void*, unsigned long*);
typedef long (J2534_API* PTCLOSE)(unsigned long);
typedef long (J2534_API* PTCONNECT)(unsigned long, unsigned long, unsigned long, unsigned long, unsigned long*);
typedef long (J2534_API* PTDISCONNECT)(unsigned long);
typedef long (J2534_API* PTREADMSGS)(unsigned long, PASSTHRU_MSG*, unsigned long*, unsigned long);
typedef long (J2534_API* PTWRITEMSGS)(unsigned long, PASSTHRU_MSG*, unsigned long*, unsigned long);
typedef long (J2534_API* PTSTARTMSGFILTER)(unsigned long, unsigned long, PASSTHRU_MSG*, PASSTHRU_MSG*, PASSTHRU_MSG*, unsigned long*);
typedef long (J2534_API* PTIOCTL)(unsigned long, unsigned long, void*, void*);
typedef long (J2534_API* PTGETLASTERROR)(char*);

static PTOPEN pOpen;
static PTCLOSE pClose;
static PTCONNECT pConnect;
static PTDISCONNECT pDisconnect;
static PTREADMSGS pReadMsgs;
static PTWRITEMSGS pWriteMsgs;
static PTSTARTMSGFILTER pStartMsgFilter;
static PTIOCTL pIoctl;
static PTGETLASTERROR pGetLastError;

static std::atomic<bool> g_stop{ false };
static BOOL WINAPI ConsoleHandler(DWORD type)
{
	if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) { g_stop = true; return TRUE; }
	return FALSE;
}

static std::string GetArg(int argc, wchar_t* argv[], const wchar_t* name)
{
	std::wstring prefix = std::wstring(name) + L"=";
	for (int i = 1; i < argc; ++i)
	{
		std::wstring a = argv[i];
		if (a.rfind(prefix, 0) == 0)
		{
			std::string s;
			for (wchar_t c : a.substr(prefix.size()))
			{
				s += (c < 128) ? static_cast<char>(c) : '?';
			}
			return s;
		}
		if (a == name) return "";
	}
	return "";
}

static bool HasArg(int argc, wchar_t* argv[], const wchar_t* name)
{
	for (int i = 1; i < argc; ++i) if (std::wstring(argv[i]) == name) return true;
	return false;
}

static void StampLog(const char* dir, uint32_t canId, const uint8_t* data, uint32_t len)
{
	SYSTEMTIME st;
	GetLocalTime(&st);
	printf("[%02u:%02u:%02u.%03u] %s id=0x%03X :", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, dir, canId);
	for (uint32_t i = 0; i < len; ++i) printf(" %02X", data[i]);
	printf("\n");
	fflush(stdout);
}

// Enumerate HKLM\Software\PassThruSupport.04.04\<Vendor> (32-bit tool: WOW64
// redirection applies), mirroring driver/j2534/shim_loader.cpp.
struct AdapterInfo { std::string vendor, name, dll; };
static std::vector<AdapterInfo> EnumerateAdapters()
{
	std::vector<AdapterInfo> out;
	HKEY hk = nullptr;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\PassThruSupport.04.04", 0, KEY_READ, &hk) != ERROR_SUCCESS)
	{
		return out;
	}
	for (DWORD idx = 0;; ++idx)
	{
		wchar_t sub[MAX_PATH] = {};
		DWORD subLen = MAX_PATH;
		if (RegEnumKeyExW(hk, idx, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
		HKEY hkSub = nullptr;
		if (RegOpenKeyExW(hk, sub, 0, KEY_READ, &hkSub) != ERROR_SUCCESS) continue;
		auto query = [&](const wchar_t* v) -> std::string {
			wchar_t buf[MAX_PATH] = {};
			DWORD bytes = sizeof(buf);
			if (RegQueryValueExW(hkSub, v, nullptr, nullptr, (LPBYTE)buf, &bytes) != ERROR_SUCCESS) return "";
			std::string s;
			for (wchar_t c : buf) { if (!c) break; s += (c < 128) ? (char)c : '?'; }
			return s;
		};
		AdapterInfo info{ query(L"Vendor"), query(L"Name"), query(L"FunctionLibrary") };
		RegCloseKey(hkSub);
		if (!info.dll.empty()) out.push_back(info);
	}
	RegCloseKey(hk);
	return out;
}

template <typename T>
static T GetProc(HMODULE h, const char* name)
{
	T fn = nullptr;
	FARPROC raw = GetProcAddress(h, name);
	if (raw) std::memcpy(&fn, &raw, sizeof(fn));
	return fn;
}

static bool LoadDll(const std::string& path)
{
	HMODULE h = LoadLibraryA(path.c_str());
	if (!h)
	{
		printf("LoadLibrary(%s) failed, error %lu\n", path.c_str(), GetLastError());
		return false;
	}
	pOpen = GetProc<PTOPEN>(h, "PassThruOpen");
	pClose = GetProc<PTCLOSE>(h, "PassThruClose");
	pConnect = GetProc<PTCONNECT>(h, "PassThruConnect");
	pDisconnect = GetProc<PTDISCONNECT>(h, "PassThruDisconnect");
	pReadMsgs = GetProc<PTREADMSGS>(h, "PassThruReadMsgs");
	pWriteMsgs = GetProc<PTWRITEMSGS>(h, "PassThruWriteMsgs");
	pStartMsgFilter = GetProc<PTSTARTMSGFILTER>(h, "PassThruStartMsgFilter");
	pIoctl = GetProc<PTIOCTL>(h, "PassThruIoctl");
	pGetLastError = GetProc<PTGETLASTERROR>(h, "PassThruGetLastError");
	if (!pOpen || !pClose || !pConnect || !pDisconnect || !pReadMsgs || !pWriteMsgs || !pIoctl)
	{
		printf("Missing J2534 exports in %s\n", path.c_str());
		return false;
	}
	printf("Loaded J2534 DLL: %s\n", path.c_str());
	return true;
}

struct Ecu
{
	uint32_t reqId;
	uint32_t rspId;
	uint16_t ecuId;     // reported to service $20
	bool extended;      // SW-CAN style 0xFE extended addressing
};

static std::vector<uint8_t> EcuResponse(const Ecu& ecu, const std::vector<uint8_t>& req)
{
	if (req.empty()) return {};
	uint8_t svc = req[0];
	uint8_t sub = req.size() > 1 ? req[1] : 0;
	switch (svc)
	{
	case 0x3E: // tester present
		if (sub & 0x80) return {}; // suppressed response
		return { 0x7E, static_cast<uint8_t>(sub & 0x7F) };
	case 0x10: // diagnostic session control
		return { 0x50, static_cast<uint8_t>(sub & 0x7F), 0x00, 0x32, 0x01, 0xF4 };
	case 0x11: // ECU reset
		return { 0x51, static_cast<uint8_t>(sub & 0x7F) };
	case 0x20: // GM module identification (Tech2Win/CANDi)
		return { 0x60, static_cast<uint8_t>(ecu.ecuId >> 8), static_cast<uint8_t>(ecu.ecuId & 0xFF), 0x00, 0x00 };
	case 0x22: // read data by identifier
	{
		if (req.size() < 3) return { 0x7F, svc, 0x13 };
		uint16_t did = (static_cast<uint16_t>(req[1]) << 8) | req[2];
		std::vector<uint8_t> r = { 0x62, req[1], req[2] };
		if (did == 0xF190) // VIN
		{
			const char* vin = "YS3VFXXXXX0000001";
			r.insert(r.end(), vin, vin + 17);
		}
		else if (did == 0xF18C || did == 0xF101)
		{
			r.insert(r.end(), { 0x00, 0x00, 0x00, 0x00 });
		}
		else
		{
			r.insert(r.end(), { 0x00, 0x00, 0x00, 0x00 });
		}
		return r;
	}
	case 0x2E: // write data by identifier
		if (req.size() < 3) return { 0x7F, svc, 0x13 };
		return { 0x6E, req[1], req[2] };
	case 0x19: // read DTC information
		if ((sub & 0x7F) == 0x02) return { 0x59, 0x02, sub };
		if ((sub & 0x7F) == 0x01) return { 0x59, 0x01, 0xFF, 0x00 };
		return { 0x59, static_cast<uint8_t>(sub & 0x7F) };
	case 0x14: // clear diagnostic information
		return { 0x54 };
	case 0x27: // security access
		if (sub & 0x01) return { 0x67, sub, 0x12, 0x34, 0x56, 0x78 };
		return { 0x67, static_cast<uint8_t>(sub & 0x7F) };
	case 0x28: // communication control
		return { 0x68, static_cast<uint8_t>(sub & 0x7F), 0x00 };
	case 0x2F: // input output control
		if (req.size() < 3) return { 0x7F, svc, 0x13 };
		return { 0x6F, req[1], req[2] };
	case 0x31: // routine control
		if (req.size() < 3) return { 0x7F, svc, 0x13 };
		return { 0x71, sub, req[1], req[2], 0x00 };
	case 0x34: // request download
		return { 0x74, 0x20, 0x00, 0x00, 0x10, 0x00 };
	case 0x35: // request upload
		return { 0x75, 0x20, 0x00, 0x00, 0x10, 0x00 };
	case 0x36: // transfer data
		return { 0x76, sub };
	case 0x37: // request transfer exit
		return { 0x77 };
	case 0x85: // control DTC setting
		return { 0xC5, static_cast<uint8_t>(sub & 0x7F) };
	case 0x87: // link control
		return { 0xC7, static_cast<uint8_t>(sub & 0x7F) };
	default:
		return { 0x7F, svc, 0x11 }; // NRC serviceNotSupported
	}
}

static bool g_idLittleEndian = false;
static unsigned long g_channelId = 0;
static unsigned long g_protocolId = 0;
static bool g_isSwCan = false;

static uint32_t GetCanId(const PASSTHRU_MSG& m)
{
	if (g_idLittleEndian)
	{
		return (uint32_t)m.Data[0] | ((uint32_t)m.Data[1] << 8) | ((uint32_t)m.Data[2] << 16) | ((uint32_t)m.Data[3] << 24);
	}
	return ((uint32_t)m.Data[0] << 24) | ((uint32_t)m.Data[1] << 16) | ((uint32_t)m.Data[2] << 8) | (uint32_t)m.Data[3];
}

static long WriteFrame(uint32_t canId, const uint8_t* data, uint32_t len)
{
	PASSTHRU_MSG msg;
	memset(&msg, 0, sizeof(msg));
	msg.ProtocolID = g_protocolId;
	msg.TxFlags = (canId > 0x7FF) ? CAN_29BIT_ID : 0;
	if (g_idLittleEndian)
	{
		msg.Data[0] = (uint8_t)(canId & 0xFF);
		msg.Data[1] = (uint8_t)((canId >> 8) & 0xFF);
		msg.Data[2] = (uint8_t)((canId >> 16) & 0xFF);
		msg.Data[3] = (uint8_t)((canId >> 24) & 0xFF);
	}
	else
	{
		msg.Data[0] = (uint8_t)((canId >> 24) & 0xFF);
		msg.Data[1] = (uint8_t)((canId >> 16) & 0xFF);
		msg.Data[2] = (uint8_t)((canId >> 8) & 0xFF);
		msg.Data[3] = (uint8_t)(canId & 0xFF);
	}
	uint32_t copy = std::min<uint32_t>(len, sizeof(msg.Data) - 4);
	memcpy(&msg.Data[4], data, copy);
	msg.DataSize = 4 + copy;
	unsigned long n = 1;
	long r = pWriteMsgs(g_channelId, &msg, &n, 250);
	if (r != STATUS_NOERROR && pGetLastError)
	{
		char err[256] = {};
		pGetLastError(err);
		printf("WriteMsgs id=0x%X failed %ld (%s)\n", canId, r, err);
	}
	return r;
}

static void AppendBytes(std::vector<uint8_t>& v, const uint8_t* p, size_t n)
{
	size_t old = v.size();
	v.resize(old + n);
	if (n) std::memcpy(&v[old], p, n);
}

// Send an ISO-TP response (SF/FF+CF), waiting for flow control between chunks.
static void SendIsoTp(const Ecu& ecu, bool extAddr, const std::vector<uint8_t>& payload)
{
	const size_t header = extAddr ? 2 : 1;          // [0xFE]? + PCI
	const size_t fcCapacity = 8 - header;            // data bytes in first frame
	std::vector<uint8_t> frame;
	if (extAddr) frame.push_back(0xFE);
	if (payload.size() <= fcCapacity)
	{
		frame.push_back((uint8_t)payload.size());
		AppendBytes(frame, payload.data(), payload.size());
		WriteFrame(ecu.rspId, frame.data(), (uint32_t)frame.size());
		StampLog("TX", ecu.rspId, frame.data(), (uint32_t)frame.size());
		return;
	}
	// First frame, then wait for FC before consecutive frames.
	frame.push_back((uint8_t)(0x10 | ((payload.size() >> 8) & 0x0F)));
	frame.push_back((uint8_t)(payload.size() & 0xFF));
	AppendBytes(frame, payload.data(), fcCapacity);
	WriteFrame(ecu.rspId, frame.data(), (uint32_t)frame.size());
	StampLog("TX", ecu.rspId, frame.data(), (uint32_t)frame.size());

	size_t offset = fcCapacity;
	uint8_t seq = 1;
	bool fcSeen = false;
	for (int poll = 0; poll < 50 && !fcSeen && !g_stop.load(); ++poll)
	{
		PASSTHRU_MSG rx;
		memset(&rx, 0, sizeof(rx));
		unsigned long n = 1;
		if (pReadMsgs(g_channelId, &rx, &n, 10) == STATUS_NOERROR && n > 0 && rx.DataSize >= 5)
		{
			if (GetCanId(rx) == ecu.rspId && (rx.Data[4] & 0xF0) == 0x30) fcSeen = true;
		}
	}
	if (!fcSeen) printf("TX: no flow control received for id=0x%X, sending CFs anyway\n", ecu.rspId);
	while (offset < payload.size() && !g_stop.load())
	{
		std::vector<uint8_t> cf;
		if (extAddr) cf.push_back(0xFE);
		cf.push_back((uint8_t)(0x20 | (seq & 0x0F)));
		size_t chunk = std::min<size_t>(payload.size() - offset, 8 - header);
		AppendBytes(cf, payload.data() + offset, chunk);
		WriteFrame(ecu.rspId, cf.data(), (uint32_t)cf.size());
		StampLog("TX", ecu.rspId, cf.data(), (uint32_t)cf.size());
		offset += chunk;
		++seq;
	}
}

struct RxAssembly { std::vector<uint8_t> data; uint32_t total = 0; bool extAddr = false; };

int wmain(int argc, wchar_t* argv[])
{
	SetConsoleCtrlHandler(ConsoleHandler, TRUE);

	if (HasArg(argc, argv, L"--list") || argc < 2)
	{
		auto adapters = EnumerateAdapters();
		printf("Registered J2534 adapters:\n");
		for (size_t i = 0; i < adapters.size(); ++i)
		{
			printf("  [%zu] %s / %s  (%s)\n", i, adapters[i].vendor.c_str(), adapters[i].name.c_str(), adapters[i].dll.c_str());
		}
		if (argc < 2)
		{
			printf("\nUsage: VirtualVehicle.exe --dll=<index-or-path> --bus=hscan|swcan [--id-le] [--duration=SEC]\n");
			printf("       VirtualVehicle.exe --list\n");
			return 0;
		}
		if (HasArg(argc, argv, L"--list")) return 0;
	}

	std::string bus = GetArg(argc, argv, L"--bus");
	if (bus.empty()) bus = "hscan";
	g_isSwCan = (bus == "swcan");
	g_idLittleEndian = HasArg(argc, argv, L"--id-le");
	std::string durStr = GetArg(argc, argv, L"--duration");
	unsigned long durationSec = durStr.empty() ? 0 : strtoul(durStr.c_str(), nullptr, 10);

	// Resolve DLL path or numeric index into the registry list.
	std::string dllArg = GetArg(argc, argv, L"--dll");
	std::string dllPath;
	if (dllArg.empty())
	{
		auto adapters = EnumerateAdapters();
		if (adapters.empty()) { printf("No --dll given and no adapters registered found.\n"); return 1; }
		dllPath = adapters[0].dll;
		printf("Using first registered adapter: %s / %s\n", adapters[0].vendor.c_str(), adapters[0].name.c_str());
	}
	else if (dllArg.find_first_not_of("0123456789") == std::string::npos)
	{
		auto adapters = EnumerateAdapters();
		size_t idx = strtoul(dllArg.c_str(), nullptr, 10);
		if (idx >= adapters.size()) { printf("Adapter index %zu out of range (%zu registered)\n", idx, adapters.size()); return 1; }
		dllPath = adapters[idx].dll;
		printf("Using adapter [%zu]: %s / %s\n", idx, adapters[idx].vendor.c_str(), adapters[idx].name.c_str());
	}
	else
	{
		dllPath = dllArg;
	}

	if (!LoadDll(dllPath)) return 1;

	unsigned long deviceId = 0;
	long r = pOpen(nullptr, &deviceId);
	if (r != STATUS_NOERROR)
	{
		printf("PassThruOpen failed %ld\n", r);
		return 1;
	}
	printf("Device opened, ID=%lu\n", deviceId);

	const unsigned long baud = g_isSwCan ? 33333 : 500000;
	const unsigned long pins = g_isSwCan ? 0x0100ul : 0x060Eul;

	// Connect fallback chain: J2534-2 pin-select first, then the adapter's
	// hardwired base protocol (e.g. Godiag/SM2 OBD cable CAN pins).
	struct Attempt { unsigned long proto; bool pinSelect; const char* label; };
	std::vector<Attempt> attempts;
	if (g_isSwCan)
	{
		attempts = { { SW_CAN_PS, true, "SW_CAN_PS" }, { CAN_PS, true, "CAN_PS" }, { CAN, false, "CAN (hardwired)" } };
	}
	else
	{
		attempts = { { CAN_PS, true, "CAN_PS" }, { CAN, false, "CAN (hardwired)" } };
	}

	bool connected = false;
	for (const auto& a : attempts)
	{
		unsigned long ch = 0;
		unsigned long flags = a.pinSelect ? 0 : CAN_ID_BOTH;
		r = pConnect(deviceId, a.proto, flags, baud, &ch);
		if (r != STATUS_NOERROR)
		{
			printf("PassThruConnect(%s) failed %ld\n", a.label, r);
			continue;
		}
		if (a.pinSelect)
		{
			SCONFIG cfg = { J1962_PINS, pins };
			SCONFIG_LIST list = { 1, &cfg };
			r = pIoctl(ch, SET_CONFIG, &list, nullptr);
			if (r != STATUS_NOERROR)
			{
				printf("SET_CONFIG J1962_PINS=0x%lX on %s failed %ld, trying next\n", pins, a.label, r);
				pDisconnect(ch);
				continue;
			}
		}
		g_channelId = ch;
		g_protocolId = a.proto;
		connected = true;
		printf("Connected: %s baud=%lu pins=0x%lX channel=%lu\n", a.label, baud, pins, ch);
		break;
	}
	if (!connected)
	{
		printf("Could not connect on %s bus with this adapter.\n", bus.c_str());
		pClose(deviceId);
		return 1;
	}

	// All-pass filter so every frame reaches us (mask 0 = any CAN ID).
	if (pStartMsgFilter)
	{
		PASSTHRU_MSG mask, pattern;
		memset(&mask, 0, sizeof(mask));
		memset(&pattern, 0, sizeof(pattern));
		mask.ProtocolID = pattern.ProtocolID = g_protocolId;
		mask.DataSize = pattern.DataSize = 4;
		unsigned long fid = 0;
		long fr = pStartMsgFilter(g_channelId, PASS_FILTER, &mask, &pattern, nullptr, &fid);
		printf("All-pass filter: %s (%ld, id=%lu)\n", fr == STATUS_NOERROR ? "ok" : "failed", fr, fid);
		pIoctl(g_channelId, CLEAR_RX_BUFFER, nullptr, nullptr);
	}

	const std::vector<Ecu> ecus = g_isSwCan
		? std::vector<Ecu>{ { 0x245, 0x645, 0x0245, true } }
		: std::vector<Ecu>{ { 0x7E0, 0x7E8, 0x07E0, false }, { 0x7E2, 0x7EA, 0x07E2, false } };

	printf("Virtual vehicle ready (%s). Ctrl+C to stop.\n", bus.c_str());
	if (g_isSwCan)
	{
		// Best-effort high-voltage wakeup so SW-CAN modules wake the bus.
		PASSTHRU_MSG hv;
		memset(&hv, 0, sizeof(hv));
		hv.ProtocolID = g_protocolId;
		hv.TxFlags = SW_CAN_HV_TX;
		hv.Data[0] = 0x00; hv.Data[1] = 0x00; hv.Data[2] = 0x01; hv.Data[3] = 0x00;
		hv.DataSize = 4;
		unsigned long n = 1;
		long hr = pWriteMsgs(g_channelId, &hv, &n, 250);
		printf("SW-CAN HV wakeup %s (%ld)\n", hr == 0 ? "sent" : "failed", hr);
	}

	std::map<uint32_t, RxAssembly> assemblies;
	ULONGLONG startTick = GetTickCount64();

	while (!g_stop.load())
	{
		if (durationSec && (GetTickCount64() - startTick) / 1000 >= durationSec) break;
		PASSTHRU_MSG rx;
		memset(&rx, 0, sizeof(rx));
		unsigned long n = 1;
		r = pReadMsgs(g_channelId, &rx, &n, 20);
		if (r != STATUS_NOERROR || n == 0 || rx.DataSize < 5) continue;

		uint32_t canId = GetCanId(rx) & 0x1FFFFFFF;
		const uint8_t* payload = &rx.Data[4];
		uint32_t plen = rx.DataSize - 4;
		if (plen > 8) plen = 8;

		const Ecu* ecu = nullptr;
		for (const auto& e : ecus) if (e.reqId == canId) ecu = &e;
		if (!ecu) continue; // not for us (includes our own responses on shared bus)

		StampLog("RX", canId, payload, plen);

		bool extAddr = ecu->extended && plen >= 2 && payload[0] == 0xFE;
		const uint8_t* p = payload + (extAddr ? 1 : 0);
		uint32_t pn = plen - (extAddr ? 1 : 0);
		if (pn == 0) continue;
		uint8_t pci = p[0];

		if ((pci & 0xF0) == 0x00) // single frame
		{
			uint32_t len = std::min<uint32_t>(pci & 0x0F, pn - 1);
			std::vector<uint8_t> req(p + 1, p + 1 + len);
			auto rsp = EcuResponse(*ecu, req);
			if (!rsp.empty()) SendIsoTp(*ecu, extAddr, rsp);
		}
		else if ((pci & 0xF0) == 0x10) // first frame
		{
			RxAssembly a;
			a.extAddr = extAddr;
			a.total = ((pci & 0x0F) << 8) | (pn > 1 ? p[1] : 0);
			a.data.assign(p + 2, p + pn);
			assemblies[canId] = a;
			std::vector<uint8_t> fcFrame;
			if (extAddr) fcFrame.push_back(0xFE);
			fcFrame.push_back(0x30);
			fcFrame.push_back(0x00);
			fcFrame.push_back(0x00);
			WriteFrame(ecu->rspId, fcFrame.data(), (uint32_t)fcFrame.size());
			StampLog("TX", ecu->rspId, fcFrame.data(), (uint32_t)fcFrame.size());
		}
		else if ((pci & 0xF0) == 0x20) // consecutive frame
		{
			auto it = assemblies.find(canId);
			if (it == assemblies.end()) continue;
			it->second.data.insert(it->second.data.end(), p + 1, p + pn);
			if (it->second.data.size() >= it->second.total)
			{
				it->second.data.resize(it->second.total);
				auto rsp = EcuResponse(*ecu, it->second.data);
				bool ea = it->second.extAddr;
				assemblies.erase(it);
				if (!rsp.empty()) SendIsoTp(*ecu, ea, rsp);
			}
		}
		else
		{
			// Not ISO-TP framed: treat whole payload as a raw service request.
			std::vector<uint8_t> req(p, p + pn);
			auto rsp = EcuResponse(*ecu, req);
			if (!rsp.empty()) SendIsoTp(*ecu, extAddr, rsp);
		}
	}

	pDisconnect(g_channelId);
	pClose(deviceId);
	printf("Stopped.\n");
	return 0;
}
