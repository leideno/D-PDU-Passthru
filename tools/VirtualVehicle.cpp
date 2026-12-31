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
// Run with no arguments for the GUI (device picker, bus setup, live RX/TX
// console). The original command-line mode is unchanged when arguments are
// given:
//
//   VirtualVehicle.exe [--dll=PATH] [--list] [--bus=hscan|swcan|kline]
//                      [--id-le] [--log-all] [--duration=SEC]
//
// Raw CAN + onboard ISO-TP keeps this independent of the adapter's own
// ISO15765 implementation, which varies widely between devices.

#include <windows.h>
#include <commctrl.h>
#include <uxtheme.h>
#include <cstdio>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <atomic>
#include <algorithm>
#include <functional>
#include <thread>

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

struct VehicleConfig
{
	enum class Bus { HsCan = 0, SwCan = 1, KLine = 2 };
	std::string dllPath;
	Bus bus = Bus::HsCan;
	bool IsSwCan() const { return bus == Bus::SwCan; }
	bool idLittleEndian = false;
	bool logAllFrames = false;
	unsigned long durationSec = 0; // 0 = run until stopped
};

struct RxAssembly { std::vector<uint8_t> data; uint32_t total = 0; bool extAddr = false; };

// One simulated-vehicle session: load DLL, connect, answer ISO-TP requests
// until stop/duration. All output goes through `log` (console printf in CLI
// mode, window-posted lines in GUI mode); rx/tx counters are atomic because
// the GUI reads them from its timer on the UI thread.
class VehicleEngine
{
public:
	VehicleEngine(VehicleConfig cfg, std::atomic<bool>& stop,
		std::function<void(const std::string&)> log)
		: cfg_(std::move(cfg)), stop_(stop), log_(std::move(log)) {}

	std::atomic<unsigned long> rxCount{ 0 };
	std::atomic<unsigned long> txCount{ 0 };

	int Run()
	{
		if (!LoadDll(cfg_.dllPath)) return 1;

		unsigned long deviceId = 0;
		long r = pOpen(nullptr, &deviceId);
		if (r != STATUS_NOERROR)
		{
			Log("PassThruOpen failed %ld", r);
			return 1;
		}
		Log("Device opened, ID=%lu", deviceId);

		if (cfg_.bus == VehicleConfig::Bus::KLine)
		{
			return RunKLineEcho(deviceId);
		}

		const unsigned long baud = cfg_.IsSwCan() ? 33333 : 500000;
		const unsigned long pins = cfg_.IsSwCan() ? 0x0100ul : 0x060Eul;

		// Connect fallback chain: J2534-2 pin-select first, then the adapter's
		// hardwired base protocol (e.g. Godiag/SM2 OBD cable CAN pins).
		struct Attempt { unsigned long proto; bool pinSelect; const char* label; };
		std::vector<Attempt> attempts;
		if (cfg_.IsSwCan())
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
				Log("PassThruConnect(%s) failed %ld", a.label, r);
				continue;
			}
			if (a.pinSelect)
			{
				SCONFIG cfg = { J1962_PINS, pins };
				SCONFIG_LIST list = { 1, &cfg };
				r = pIoctl(ch, SET_CONFIG, &list, nullptr);
				if (r != STATUS_NOERROR)
				{
					Log("SET_CONFIG J1962_PINS=0x%lX on %s failed %ld, trying next", pins, a.label, r);
					pDisconnect(ch);
					continue;
				}
			}
			channelId_ = ch;
			protocolId_ = a.proto;
			connected = true;
			Log("Connected: %s baud=%lu pins=0x%lX channel=%lu", a.label, baud, pins, ch);
			break;
		}
		if (!connected)
		{
			Log("Could not connect on %s bus with this adapter.", cfg_.IsSwCan() ? "swcan" : "hscan");
			pClose(deviceId);
			return 1;
		}

		// All-pass filter so every frame reaches us (mask 0 = any CAN ID).
		if (pStartMsgFilter)
		{
			PASSTHRU_MSG mask, pattern;
			memset(&mask, 0, sizeof(mask));
			memset(&pattern, 0, sizeof(pattern));
			mask.ProtocolID = pattern.ProtocolID = protocolId_;
			mask.DataSize = pattern.DataSize = 4;
			unsigned long fid = 0;
			long fr = pStartMsgFilter(channelId_, PASS_FILTER, &mask, &pattern, nullptr, &fid);
			Log("All-pass filter: %s (%ld, id=%lu)", fr == STATUS_NOERROR ? "ok" : "failed", fr, fid);
			pIoctl(channelId_, CLEAR_RX_BUFFER, nullptr, nullptr);
		}

		const std::vector<Ecu> ecus = cfg_.IsSwCan()
			? std::vector<Ecu>{ { 0x245, 0x645, 0x0245, true } }
			: std::vector<Ecu>{ { 0x7E0, 0x7E8, 0x07E0, false }, { 0x7E2, 0x7EA, 0x07E2, false } };

		Log("Virtual vehicle ready (%s).", cfg_.IsSwCan() ? "swcan" : "hscan");
		if (cfg_.IsSwCan())
		{
			// Best-effort high-voltage wakeup so SW-CAN modules wake the bus.
			PASSTHRU_MSG hv;
			memset(&hv, 0, sizeof(hv));
			hv.ProtocolID = protocolId_;
			hv.TxFlags = SW_CAN_HV_TX;
			hv.Data[0] = 0x00; hv.Data[1] = 0x00; hv.Data[2] = 0x01; hv.Data[3] = 0x00;
			hv.DataSize = 4;
			unsigned long n = 1;
			long hr = pWriteMsgs(channelId_, &hv, &n, 250);
			Log("SW-CAN HV wakeup %s (%ld)", hr == 0 ? "sent" : "failed", hr);
		}

		std::map<uint32_t, RxAssembly> assemblies;
		ULONGLONG startTick = GetTickCount64();

		while (!stop_.load())
		{
			if (cfg_.durationSec && (GetTickCount64() - startTick) / 1000 >= cfg_.durationSec) break;
			PASSTHRU_MSG rx;
			memset(&rx, 0, sizeof(rx));
			unsigned long n = 1;
			r = pReadMsgs(channelId_, &rx, &n, 20);
			if (r != STATUS_NOERROR || n == 0 || rx.DataSize < 5) continue;

			uint32_t canId = GetCanId(rx) & 0x1FFFFFFF;
			const uint8_t* payload = &rx.Data[4];
			uint32_t plen = rx.DataSize - 4;
			if (plen > 8) plen = 8;

			const Ecu* ecu = nullptr;
			for (const auto& e : ecus) if (e.reqId == canId) ecu = &e;
			if (!ecu)
			{
				if (cfg_.logAllFrames) StampLog("RX", canId, payload, plen);
				continue; // not for us (includes our own responses on shared bus)
			}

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

		pDisconnect(channelId_);
		pClose(deviceId);
		Log("Stopped.");
		return 0;
	}

private:
	void Log(const char* fmt, ...)
	{
		char buf[1024] = {};
		va_list ap;
		va_start(ap, fmt);
		vsnprintf(buf, sizeof(buf), fmt, ap);
		va_end(ap);
		log_(buf);
	}

	void StampLog(const char* dir, uint32_t canId, const uint8_t* data, uint32_t len)
	{
		SYSTEMTIME st;
		GetLocalTime(&st);
		std::string line;
		char head[64];
		snprintf(head, sizeof(head), "[%02u:%02u:%02u.%03u] %s id=0x%03X :",
			st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, dir, canId);
		line = head;
		for (uint32_t i = 0; i < len; ++i)
		{
			char b[4];
			snprintf(b, sizeof(b), " %02X", data[i]);
			line += b;
		}
		if (dir[0] == 'R') ++rxCount; else ++txCount;
		log_(line);
	}

	// K-Line echo endpoint for bench-testing K-Line pin muxing (e.g.
	// verifying J1962_PINS=0x0708 reaches a module wired to pin 8):
	// plain ISO14230/ISO9141 channel, every received byte string echoed
	// back verbatim. No KWP interpretation.
	int RunKLineEcho(unsigned long deviceId)
	{
		struct Attempt { unsigned long proto; const char* label; };
		const Attempt attempts[] = { { ISO14230, "ISO14230" }, { ISO9141, "ISO9141" } };
		bool connected = false;
		for (const auto& a : attempts)
		{
			unsigned long ch = 0;
			long r = pConnect(deviceId, a.proto, ISO9141_NO_CHECKSUM, 10400, &ch);
			if (r != STATUS_NOERROR)
			{
				Log("PassThruConnect(%s) failed %ld", a.label, r);
				continue;
			}
			channelId_ = ch;
			protocolId_ = a.proto;
			connected = true;
			Log("Connected: %s baud=10400 channel=%lu", a.label, ch);
			break;
		}
		if (!connected)
		{
			Log("Could not connect K-Line with this adapter.");
			pClose(deviceId);
			return 1;
		}
		if (pStartMsgFilter)
		{
			PASSTHRU_MSG mask, pattern;
			memset(&mask, 0, sizeof(mask));
			memset(&pattern, 0, sizeof(pattern));
			mask.ProtocolID = pattern.ProtocolID = protocolId_;
			mask.DataSize = pattern.DataSize = 1;
			unsigned long fid = 0;
			long fr = pStartMsgFilter(channelId_, PASS_FILTER, &mask, &pattern, nullptr, &fid);
			Log("All-pass filter: %s (%ld, id=%lu)", fr == STATUS_NOERROR ? "ok" : "failed", fr, fid);
		}
		pIoctl(channelId_, CLEAR_RX_BUFFER, nullptr, nullptr);
		Log("K-Line echo ready. Wire this adapter's pin 7 to the other side's pin 8 to test 7+8 muxing; every received message is echoed back verbatim.");

		ULONGLONG startTick = GetTickCount64();
		while (!stop_.load())
		{
			if (cfg_.durationSec && (GetTickCount64() - startTick) / 1000 >= cfg_.durationSec) break;
			PASSTHRU_MSG rx;
			memset(&rx, 0, sizeof(rx));
			unsigned long n = 1;
			long r = pReadMsgs(channelId_, &rx, &n, 20);
			if (r != STATUS_NOERROR || n == 0 || rx.DataSize == 0) continue;

			StampLog("RX", rx.ProtocolID, rx.Data, rx.DataSize);
			PASSTHRU_MSG tx = rx;
			tx.ProtocolID = protocolId_;
			tx.TxFlags = 0;
			unsigned long tn = 1;
			long wr = pWriteMsgs(channelId_, &tx, &tn, 250);
			if (wr != STATUS_NOERROR)
			{
				Log("K-Line echo write failed %ld", wr);
			}
			else
			{
				StampLog("TX", protocolId_, tx.Data, tx.DataSize);
			}
		}
		pDisconnect(channelId_);
		pClose(deviceId);
		Log("Stopped.");
		return 0;
	}

	bool LoadDll(const std::string& path)
	{
		HMODULE h = LoadLibraryA(path.c_str());
		if (!h)
		{
			Log("LoadLibrary(%s) failed, error %lu", path.c_str(), GetLastError());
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
			Log("Missing J2534 exports in %s", path.c_str());
			return false;
		}
		Log("Loaded J2534 DLL: %s", path.c_str());
		return true;
	}

	uint32_t GetCanId(const PASSTHRU_MSG& m)
	{
		if (cfg_.idLittleEndian)
		{
			return (uint32_t)m.Data[0] | ((uint32_t)m.Data[1] << 8) | ((uint32_t)m.Data[2] << 16) | ((uint32_t)m.Data[3] << 24);
		}
		return ((uint32_t)m.Data[0] << 24) | ((uint32_t)m.Data[1] << 16) | ((uint32_t)m.Data[2] << 8) | (uint32_t)m.Data[3];
	}

	long WriteFrame(uint32_t canId, const uint8_t* data, uint32_t len)
	{
		PASSTHRU_MSG msg;
		memset(&msg, 0, sizeof(msg));
		msg.ProtocolID = protocolId_;
		msg.TxFlags = (canId > 0x7FF) ? CAN_29BIT_ID : 0;
		if (cfg_.idLittleEndian)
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
		long r = pWriteMsgs(channelId_, &msg, &n, 250);
		if (r != STATUS_NOERROR && pGetLastError)
		{
			char err[256] = {};
			pGetLastError(err);
			Log("WriteMsgs id=0x%X failed %ld (%s)", canId, r, err);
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
	void SendIsoTp(const Ecu& ecu, bool extAddr, const std::vector<uint8_t>& payload)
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
		for (int poll = 0; poll < 50 && !fcSeen && !stop_.load(); ++poll)
		{
			PASSTHRU_MSG rx;
			memset(&rx, 0, sizeof(rx));
			unsigned long n = 1;
			if (pReadMsgs(channelId_, &rx, &n, 10) == STATUS_NOERROR && n > 0 && rx.DataSize >= 5)
			{
				if (GetCanId(rx) == ecu.rspId && (rx.Data[4] & 0xF0) == 0x30) fcSeen = true;
			}
		}
		if (!fcSeen) Log("TX: no flow control received for id=0x%X, sending CFs anyway", ecu.rspId);
		while (offset < payload.size() && !stop_.load())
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

	VehicleConfig cfg_;
	std::atomic<bool>& stop_;
	std::function<void(const std::string&)> log_;
	unsigned long channelId_ = 0;
	unsigned long protocolId_ = 0;
};

// ---------------------------------------------------------------------------
// Command-line mode (original behaviour, kept for scripts/bench automation)
// ---------------------------------------------------------------------------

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

static int RunConsole(int argc, wchar_t* argv[])
{
	SetConsoleCtrlHandler(ConsoleHandler, TRUE);

	if (HasArg(argc, argv, L"--list"))
	{
		auto adapters = EnumerateAdapters();
		printf("Registered J2534 adapters:\n");
		for (size_t i = 0; i < adapters.size(); ++i)
		{
			printf("  [%zu] %s / %s  (%s)\n", i, adapters[i].vendor.c_str(), adapters[i].name.c_str(), adapters[i].dll.c_str());
		}
		return 0;
	}

	VehicleConfig cfg;
	{
		std::string busArg = GetArg(argc, argv, L"--bus");
		cfg.bus = busArg == "swcan" ? VehicleConfig::Bus::SwCan
			: busArg == "kline" ? VehicleConfig::Bus::KLine
			: VehicleConfig::Bus::HsCan;
	}
	cfg.idLittleEndian = HasArg(argc, argv, L"--id-le");
	cfg.logAllFrames = HasArg(argc, argv, L"--log-all");
	std::string durStr = GetArg(argc, argv, L"--duration");
	cfg.durationSec = durStr.empty() ? 0 : strtoul(durStr.c_str(), nullptr, 10);

	// Resolve DLL path or numeric index into the registry list.
	std::string dllArg = GetArg(argc, argv, L"--dll");
	if (dllArg.empty())
	{
		auto adapters = EnumerateAdapters();
		if (adapters.empty()) { printf("No --dll given and no adapters registered found.\n"); return 1; }
		cfg.dllPath = adapters[0].dll;
		printf("Using first registered adapter: %s / %s\n", adapters[0].vendor.c_str(), adapters[0].name.c_str());
	}
	else if (dllArg.find_first_not_of("0123456789") == std::string::npos)
	{
		auto adapters = EnumerateAdapters();
		size_t idx = strtoul(dllArg.c_str(), nullptr, 10);
		if (idx >= adapters.size()) { printf("Adapter index %zu out of range (%zu registered)\n", idx, adapters.size()); return 1; }
		cfg.dllPath = adapters[idx].dll;
		printf("Using adapter [%zu]: %s / %s\n", idx, adapters[idx].vendor.c_str(), adapters[idx].name.c_str());
	}
	else
	{
		cfg.dllPath = dllArg;
	}

	VehicleEngine engine(std::move(cfg), g_stop,
		[](const std::string& s) { printf("%s\n", s.c_str()); fflush(stdout); });
	int rc = engine.Run();
	if (rc == 0) printf("Stopped.\n");
	return rc;
}

// ---------------------------------------------------------------------------
// GUI mode
// ---------------------------------------------------------------------------

#define IDC_DEVICE_COMBO   1001
#define IDC_REFRESH_BTN    1002
#define IDC_BROWSE_BTN     1003
#define IDC_BUS_HSCAN      1005
#define IDC_BUS_SWSCAN     1006
#define IDC_ID_LE_CHECK    1007
#define IDC_LOG_ALL_CHECK  1008
#define IDC_DURATION_EDIT  1009
#define IDC_START_BTN      1011
#define IDC_STOP_BTN       1012
#define IDC_STATUS_STATIC  1013
#define IDC_LOG_EDIT       1014
#define IDC_CLEAR_BTN      1015
#define IDC_SAVE_BTN       1016
#define IDC_COUNT_STATIC   1017
#define IDC_DARK_CHECK     1018
#define IDC_BUS_KLINE      1019
#define TIMER_ID           1

#define WM_APP_LOG_DONE    (WM_APP + 1) // worker finished; wParam = exit code
#define WM_APP_LOG_LINE    (WM_APP + 2) // lParam = std::string* (owned by UI after post)

static HWND g_hwnd;
static HWND g_logEdit;
static HWND g_combo;
static HWND g_statusStatic;
static HWND g_countStatic;
static std::vector<std::string> g_comboDlls; // DLL path per combo item
static std::thread g_worker;
static std::atomic<bool> g_guiStop{ false };
static VehicleEngine* g_engine = nullptr;    // owned by worker thread while running
static bool g_running = false;
// Selected bus for the owner-drawn radios. The buttons' own check state
// cannot be used: BM_SETCHECK/BM_GETCHECK are ignored on owner-drawn
// BS_AUTORADIOBUTTONs (verified: state reads back unchecked), so the app
// tracks the selection itself and paints it in WM_DRAWITEM.
static int g_busSel = 0; // 0=HS-CAN (default), 1=SW-CAN, 2=K-Line

static std::wstring Widen(const std::string& s)
{
	std::wstring w;
	for (char c : s) w += (unsigned char)c;
	return w;
}

static void GuiLog(const std::string& s)
{
	auto* copy = new std::string(s);
	if (!PostMessageW(g_hwnd, WM_APP_LOG_LINE, 0, reinterpret_cast<LPARAM>(copy)))
		delete copy;
}

static void AppendLogLine(const std::wstring& line)
{
	// Cap the log so a long bench session cannot grow it without bound.
	LRESULT len = SendMessageW(g_logEdit, WM_GETTEXTLENGTH, 0, 0);
	if (len > 512 * 1024)
	{
		SendMessageW(g_logEdit, EM_SETSEL, 0, -1);
		SendMessageW(g_logEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L""));
	}
	SendMessageW(g_logEdit, EM_SETSEL, -1, -1);
	std::wstring text = line + L"\r\n";
	SendMessageW(g_logEdit, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
}

static void SetControlsEnabled(bool setupEnabled)
{
	const int ids[] = { IDC_DEVICE_COMBO, IDC_REFRESH_BTN, IDC_BROWSE_BTN, IDC_BUS_HSCAN,
		IDC_BUS_SWSCAN, IDC_BUS_KLINE, IDC_ID_LE_CHECK, IDC_LOG_ALL_CHECK, IDC_DURATION_EDIT };
	for (int id : ids) EnableWindow(GetDlgItem(g_hwnd, id), setupEnabled);
	EnableWindow(GetDlgItem(g_hwnd, IDC_START_BTN), setupEnabled);
	EnableWindow(GetDlgItem(g_hwnd, IDC_STOP_BTN), !setupEnabled);
}

static void UpdateStatus(const wchar_t* text)
{
	SetWindowTextW(g_statusStatic, text);
}

static void RefreshAdapters()
{
	SendMessageW(g_combo, CB_RESETCONTENT, 0, 0);
	g_comboDlls.clear();
	auto adapters = EnumerateAdapters();
	for (const auto& a : adapters)
	{
		std::string label = a.vendor;
		if (!a.name.empty()) label += " / " + a.name;
		if (label.empty()) label = a.dll;
		SendMessageW(g_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Widen(label).c_str()));
		g_comboDlls.push_back(a.dll);
	}
	if (adapters.empty())
	{
		SendMessageW(g_combo, CB_ADDSTRING, 0,
			reinterpret_cast<LPARAM>(L"(no J2534 adapters registered — use Browse)"));
		g_comboDlls.push_back("");
	}
	SendMessageW(g_combo, CB_SETCURSEL, 0, 0);
}

static void BrowseForDll()
{
	wchar_t path[MAX_PATH] = {};
	OPENFILENAMEW ofn = {};
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = g_hwnd;
	ofn.lpstrFilter = L"J2534 DLLs (*.dll)\0*.dll\0All files (*.*)\0*.*\0";
	ofn.lpstrFile = path;
	ofn.nMaxFile = MAX_PATH;
	ofn.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
	if (!GetOpenFileNameW(&ofn)) return;

	std::string narrow;
	for (wchar_t c : path) narrow += (c < 128) ? static_cast<char>(c) : '?';
	SendMessageW(g_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(path));
	g_comboDlls.push_back(narrow);
	SendMessageW(g_combo, CB_SETCURSEL, g_comboDlls.size() - 1, 0);
}

static void SaveLog()
{
	int len = GetWindowTextLengthW(g_logEdit);
	if (len == 0) return;
	std::vector<wchar_t> buf(len + 1);
	GetWindowTextW(g_logEdit, buf.data(), len + 1);

	wchar_t path[MAX_PATH] = L"VirtualVehicle.log";
	OPENFILENAMEW ofn = {};
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = g_hwnd;
	ofn.lpstrFilter = L"Log files (*.log)\0*.log\0Text files (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
	ofn.lpstrFile = path;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrDefExt = L"log";
	ofn.Flags = OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
	if (!GetSaveFileNameW(&ofn)) return;

	int bytes = WideCharToMultiByte(CP_ACP, 0, buf.data(), -1, nullptr, 0, nullptr, nullptr);
	std::string text(bytes > 0 ? bytes : 1, '\0');
	WideCharToMultiByte(CP_ACP, 0, buf.data(), -1, text.data(), bytes, nullptr, nullptr);
	HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE) return;
	DWORD written = 0;
	WriteFile(h, text.data(), (DWORD)text.size(), &written, nullptr);
	CloseHandle(h);
}

static void StartWorker()
{
	LRESULT sel = SendMessageW(g_combo, CB_GETCURSEL, 0, 0);
	if (sel < 0 || sel >= (LRESULT)g_comboDlls.size() || g_comboDlls[sel].empty())
	{
		MessageBoxW(g_hwnd, L"No J2534 adapter selected. Use Refresh or Browse to pick a DLL.",
			L"Virtual Vehicle", MB_ICONEXCLAMATION);
		return;
	}

	VehicleConfig cfg;
	cfg.dllPath = g_comboDlls[sel];
	cfg.bus = static_cast<VehicleConfig::Bus>(g_busSel);
	cfg.idLittleEndian = (IsDlgButtonChecked(g_hwnd, IDC_ID_LE_CHECK) == BST_CHECKED);
	cfg.logAllFrames = (IsDlgButtonChecked(g_hwnd, IDC_LOG_ALL_CHECK) == BST_CHECKED);

	wchar_t durBuf[32] = {};
	GetWindowTextW(GetDlgItem(g_hwnd, IDC_DURATION_EDIT), durBuf, 32);
	cfg.durationSec = wcstoul(durBuf, nullptr, 10);

	g_guiStop = false;
	g_engine = new VehicleEngine(std::move(cfg), g_guiStop, GuiLog);
	g_running = true;
	SetControlsEnabled(false);
	UpdateStatus(L"Running…");
	SetTimer(g_hwnd, TIMER_ID, 500, nullptr);

	g_worker = std::thread([]() {
		int rc = g_engine->Run();
		PostMessageW(g_hwnd, WM_APP_LOG_DONE, rc, 0);
	});
}

static void StopWorker()
{
	g_guiStop = true;
	if (g_worker.joinable())
	{
		// The worker polls the stop flag every 20 ms (and during ISO-TP flow
		// control waits), so this join returns promptly.
		g_worker.join();
	}
	if (g_engine) { delete g_engine; g_engine = nullptr; }
	g_running = false;
	KillTimer(g_hwnd, TIMER_ID);
	SetControlsEnabled(true);
	UpdateStatus(L"Stopped");
}

static HWND MakeControl(const wchar_t* cls, const wchar_t* text, DWORD style,
	int x, int y, int w, int h, int id, HWND parent)
{
	return CreateWindowExW(0, cls, text, style | WS_CHILD | WS_VISIBLE,
		x, y, w, h, parent, reinterpret_cast<HMENU>(reinterpret_cast<INT_PTR>(id)), nullptr, nullptr);
}

static const int TOP_H = 150; // height reserved for device/bus setup

static void LayoutChildren(HWND hwnd)
{
	RECT rc;
	GetClientRect(hwnd, &rc);
	int w = rc.right - rc.left;
	int h = rc.bottom - rc.top;
	int logH = h - TOP_H - 64;
	if (logH < 60) logH = 60;
	SetWindowPos(g_logEdit, nullptr, 8, TOP_H + 4, w - 16, logH, SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hwnd, IDC_STATUS_STATIC), nullptr, 8, TOP_H + 8 + logH, 300, 16, SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hwnd, IDC_COUNT_STATIC), nullptr, 320, TOP_H + 8 + logH, 220, 16, SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hwnd, IDC_CLEAR_BTN), nullptr, w - 176, h - 36, 80, 24, SWP_NOZORDER);
	SetWindowPos(GetDlgItem(hwnd, IDC_SAVE_BTN), nullptr, w - 88, h - 36, 80, 24, SWP_NOZORDER);
}

static BOOL CALLBACK SetGuiFontProc(HWND child, LPARAM)
{
	SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
	return TRUE;
}

// --- Windows theming / light-dark -------------------------------------------
// Follows the Windows app theme (HKCU ...\Themes\Personalize\AppsUseLightTheme)
// by default and tracks it live via WM_SETTINGCHANGE. The "Dark mode"
// checkbox overrides it manually for the rest of the session. Actual control
// colours are a mix of the shell dark theme names (via SetWindowTheme), the
// DWM immersive-dark frame, and owner-painted brushes for the edit/combo/
// static surfaces that the stock themes leave light on some Windows versions.

static bool g_dark = false;
static bool g_darkManual = false;
static HBRUSH g_brDarkBg = nullptr;   // window/statics (32,32,32)
static HBRUSH g_brDarkEdit = nullptr; // edit/combo/dropdown (37,37,37)

static const COLORREF kDarkBg = RGB(32, 32, 32);
static const COLORREF kDarkEdit = RGB(37, 37, 37);
static const COLORREF kDarkText = RGB(241, 241, 241);

static bool SystemUsesDark()
{
	DWORD v = 1, bytes = sizeof(v);
	if (RegGetValueW(HKEY_CURRENT_USER,
			L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
			L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &bytes) == ERROR_SUCCESS)
	{
		return v == 0;
	}
	return false;
}

// Undocumented uxtheme APIs (ordinals 133/135) that make stock windows --
// notably scrollbars -- follow dark mode on Win10 1903+ / Win11. Loaded
// dynamically; a no-op where unavailable. SetPreferredAppMode must ideally
// run before window creation, so RunGui also calls it up front.
typedef int(WINAPI* PFNSETPREFERREDAPPMODE)(int);
typedef BOOL(WINAPI* PFNALLOWDARKMODEFORWINDOW)(HWND, BOOL);
static PFNSETPREFERREDAPPMODE g_pfnSetPreferredAppMode = nullptr;
static PFNALLOWDARKMODEFORWINDOW g_pfnAllowDarkModeForWindow = nullptr;
static bool g_darkModeApiTried = false;

static void LoadDarkModeApis()
{
	if (g_darkModeApiTried) return;
	g_darkModeApiTried = true;
	HMODULE ux = LoadLibraryW(L"uxtheme.dll");
	if (!ux) return;
	g_pfnSetPreferredAppMode = reinterpret_cast<PFNSETPREFERREDAPPMODE>(
		reinterpret_cast<void*>(GetProcAddress(ux, reinterpret_cast<LPCSTR>(static_cast<INT_PTR>(135)))));
	g_pfnAllowDarkModeForWindow = reinterpret_cast<PFNALLOWDARKMODEFORWINDOW>(
		reinterpret_cast<void*>(GetProcAddress(ux, reinterpret_cast<LPCSTR>(static_cast<INT_PTR>(133)))));
}

static void ApplyPreferredAppMode(bool dark)
{
	LoadDarkModeApis();
	if (g_pfnSetPreferredAppMode)
		g_pfnSetPreferredAppMode(dark ? 2 : 3); // ForceDark / ForceLight
}

static BOOL CALLBACK ThemeChildProc(HWND child, LPARAM)
{
	if (g_pfnAllowDarkModeForWindow)
		g_pfnAllowDarkModeForWindow(child, g_dark ? TRUE : FALSE);

	// The bus radios are owner-drawn (themed radio text ignores
	// WM_CTLCOLORBTN and stays black in dark mode); never theme them.
	// Same for the groupbox: themed groupbox captions stay black in dark
	// mode, while an unthemed one takes its text colour from
	// WM_CTLCOLORBTN.
	int id = GetDlgCtrlID(child);
	LONG_PTR style = GetWindowLongPtrW(child, GWL_STYLE);
	bool isGroupBox = (style & BS_TYPEMASK) == BS_GROUPBOX;
	if (id == IDC_BUS_HSCAN || id == IDC_BUS_SWSCAN || id == IDC_BUS_KLINE || isGroupBox)
	{
		SetWindowTheme(child, L"", L"");
		RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
		return TRUE;
	}

	wchar_t cls[64] = {};
	GetClassNameW(child, cls, 64);
	const wchar_t* theme;
	if (!g_dark)
		theme = L"Explorer";
	else if (wcscmp(cls, L"ComboBox") == 0)
		theme = L"DarkMode_CFD";
	else
		// Edit included: DarkMode_Explorer (with AllowDarkModeForWindow)
		// is what makes the log pane's scrollbar dark; DarkMode_CFD
		// leaves it light.
		theme = L"DarkMode_Explorer";
	SetWindowTheme(child, theme, nullptr);
	RedrawWindow(child, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
	return TRUE;
}

static void ApplyTheme(HWND hwnd, bool dark)
{
	g_dark = dark;
	ApplyPreferredAppMode(dark);
	if (g_pfnAllowDarkModeForWindow)
		g_pfnAllowDarkModeForWindow(hwnd, dark ? TRUE : FALSE);
	if (!g_brDarkBg) g_brDarkBg = CreateSolidBrush(kDarkBg);
	if (!g_brDarkEdit) g_brDarkEdit = CreateSolidBrush(kDarkEdit);

	// Dark title bar / frame (Win11: attribute 20, Win10 1903+: attribute 19).
	typedef HRESULT(WINAPI* PFNDWMSETWINDOWATTRIBUTE)(HWND, DWORD, LPCVOID, DWORD);
	HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
	if (dwm)
	{
		auto pfn = reinterpret_cast<PFNDWMSETWINDOWATTRIBUTE>(
			reinterpret_cast<void*>(GetProcAddress(dwm, "DwmSetWindowAttribute")));
		if (pfn)
		{
			BOOL val = dark ? TRUE : FALSE;
			if (FAILED(pfn(hwnd, 20, &val, sizeof(val))))
				pfn(hwnd, 19, &val, sizeof(val));
		}
		FreeLibrary(dwm);
	}

	// Client-area background behind the controls.
	SetClassLongPtrW(hwnd, GCLP_HBRBACKGROUND,
		reinterpret_cast<LONG_PTR>(dark ? g_brDarkBg : GetSysColorBrush(COLOR_WINDOW)));

	EnumChildWindows(hwnd, ThemeChildProc, 0);
	RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

static void DrawBusRadio(const DRAWITEMSTRUCT* dis)
{
	HDC dc = dis->hDC;
	RECT rc = dis->rcItem;
	const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
	const bool checked = (dis->CtlID == IDC_BUS_HSCAN && g_busSel == 0) ||
		(dis->CtlID == IDC_BUS_SWSCAN && g_busSel == 1) ||
		(dis->CtlID == IDC_BUS_KLINE && g_busSel == 2);

	HBRUSH bg = g_dark ? g_brDarkBg : GetSysColorBrush(COLOR_BTNFACE);
	FillRect(dc, &rc, bg);
	SetBkMode(dc, TRANSPARENT);

	// Bullet glyph.
	const int glyph = 13;
	int gx = rc.left + 1;
	int gy = (rc.top + rc.bottom - glyph) / 2;
	RECT bullet{ gx, gy, gx + glyph, gy + glyph };
	HBRUSH faceBrush = CreateSolidBrush(g_dark ? RGB(58, 58, 58) : RGB(255, 255, 255));
	HBRUSH oldBrush = reinterpret_cast<HBRUSH>(SelectObject(dc, faceBrush));
	HPEN pen = CreatePen(PS_SOLID, 1, disabled ? RGB(120, 120, 120)
		: (g_dark ? RGB(170, 170, 170) : RGB(90, 90, 90)));
	HPEN oldPen = reinterpret_cast<HPEN>(SelectObject(dc, pen));
	Ellipse(dc, bullet.left, bullet.top, bullet.right, bullet.bottom);
	if (checked)
	{
		HBRUSH dotBrush = CreateSolidBrush(disabled ? RGB(120, 120, 120)
			: (g_dark ? kDarkText : RGB(0, 0, 0)));
		SelectObject(dc, dotBrush);
		Ellipse(dc, bullet.left + 4, bullet.top + 4, bullet.right - 4, bullet.bottom - 4);
		DeleteObject(dotBrush);
	}
	SelectObject(dc, oldPen);
	DeleteObject(pen);
	SelectObject(dc, oldBrush);
	DeleteObject(faceBrush);

	// Label.
	wchar_t text[128] = {};
	GetWindowTextW(dis->hwndItem, text, 128);
	SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
	SetTextColor(dc, disabled ? RGB(128, 128, 128) : (g_dark ? kDarkText : GetSysColor(COLOR_WINDOWTEXT)));
	RECT textRc = rc;
	textRc.left += glyph + 6;
	DrawTextW(dc, text, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);

	if (dis->itemState & ODS_FOCUS)
	{
		RECT focus = rc;
		InflateRect(&focus, -1, -1);
		DrawFocusRect(dc, &focus);
	}
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_CREATE:
	{
		HWND grp = MakeControl(L"BUTTON", L"J2534 device", BS_GROUPBOX, 8, 4, 744, TOP_H - 12, 1000, hwnd);

		MakeControl(L"STATIC", L"Device:", SS_LEFT, 16, 24, 48, 16, 1020, hwnd);
		g_combo = MakeControl(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL,
			64, 22, 380, 200, IDC_DEVICE_COMBO, hwnd);
		MakeControl(L"BUTTON", L"Refresh", BS_PUSHBUTTON | WS_TABSTOP, 452, 22, 72, 22, IDC_REFRESH_BTN, hwnd);
		MakeControl(L"BUTTON", L"Browse…", BS_PUSHBUTTON | WS_TABSTOP, 532, 22, 72, 22, IDC_BROWSE_BTN, hwnd);

		MakeControl(L"STATIC", L"Bus:", SS_LEFT, 16, 54, 48, 16, 1021, hwnd);
		// Owner-drawn: themed radio text stays black in dark mode, so the
		// glyph + label are painted in WM_DRAWITEM (see DrawBusRadio).
		MakeControl(L"BUTTON", L"HS-CAN 500 kbit/s (pins 6/14)", BS_AUTORADIOBUTTON | BS_OWNERDRAW | WS_GROUP | WS_TABSTOP,
			64, 54, 200, 16, IDC_BUS_HSCAN, hwnd);
		MakeControl(L"BUTTON", L"SW-CAN 33.333 kbit/s (pin 1)", BS_AUTORADIOBUTTON | BS_OWNERDRAW,
			64, 72, 200, 16, IDC_BUS_SWSCAN, hwnd);
		MakeControl(L"BUTTON", L"K-Line echo 10400 (pin 7)", BS_AUTORADIOBUTTON | BS_OWNERDRAW,
			64, 90, 200, 16, IDC_BUS_KLINE, hwnd);
		// Initial selection (HS-CAN, g_busSel=0) is painted by DrawBusRadio;
		// the buttons' own check state is not used.

		MakeControl(L"BUTTON", L"Little-endian CAN IDs (--id-le)", BS_AUTOCHECKBOX | WS_TABSTOP,
			300, 54, 200, 16, IDC_ID_LE_CHECK, hwnd);
		MakeControl(L"BUTTON", L"Log all bus frames (not just ECU traffic)", BS_AUTOCHECKBOX | WS_TABSTOP,
			300, 72, 250, 16, IDC_LOG_ALL_CHECK, hwnd);

		MakeControl(L"STATIC", L"Auto-stop after (sec, 0 = forever):", SS_LEFT, 16, 118, 190, 16, 1022, hwnd);
		MakeControl(L"EDIT", L"0", WS_BORDER | ES_NUMBER | WS_TABSTOP, 210, 116, 48, 20, IDC_DURATION_EDIT, hwnd);
		MakeControl(L"BUTTON", L"Dark mode", BS_AUTOCHECKBOX | WS_TABSTOP,
			270, 98, 120, 16, IDC_DARK_CHECK, hwnd);

		MakeControl(L"BUTTON", L"Start", BS_PUSHBUTTON | WS_TABSTOP, 452, 110, 72, 26, IDC_START_BTN, hwnd);
		MakeControl(L"BUTTON", L"Stop", BS_PUSHBUTTON | WS_TABSTOP, 532, 110, 72, 26, IDC_STOP_BTN, hwnd);
		EnableWindow(GetDlgItem(hwnd, IDC_STOP_BTN), FALSE);

		g_logEdit = MakeControl(L"EDIT", L"",
			WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
			8, TOP_H + 4, 744, 300, IDC_LOG_EDIT, hwnd);

		g_statusStatic = MakeControl(L"STATIC", L"Ready — pick a device and press Start", SS_LEFT,
			8, TOP_H + 312, 300, 16, IDC_STATUS_STATIC, hwnd);
		g_countStatic = MakeControl(L"STATIC", L"", SS_LEFT, 320, TOP_H + 312, 220, 16, IDC_COUNT_STATIC, hwnd);
		MakeControl(L"BUTTON", L"Clear", BS_PUSHBUTTON | WS_TABSTOP, 584, TOP_H + 330, 80, 24, IDC_CLEAR_BTN, hwnd);
		MakeControl(L"BUTTON", L"Save log…", BS_PUSHBUTTON | WS_TABSTOP, 672, TOP_H + 330, 80, 24, IDC_SAVE_BTN, hwnd);

		EnumChildWindows(hwnd, SetGuiFontProc, 0);
		HFONT mono = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
			OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
		SendMessageW(g_logEdit, WM_SETFONT, reinterpret_cast<WPARAM>(mono), TRUE);
		(void)grp;
		RefreshAdapters();

		bool sysDark = SystemUsesDark();
		CheckDlgButton(hwnd, IDC_DARK_CHECK, sysDark ? BST_CHECKED : BST_UNCHECKED);
		ApplyTheme(hwnd, sysDark);
		return 0;
	}
	case WM_SIZE:
		LayoutChildren(hwnd);
		return 0;
	case WM_DRAWITEM:
	{
		auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
		if (dis->CtlID == IDC_BUS_HSCAN || dis->CtlID == IDC_BUS_SWSCAN || dis->CtlID == IDC_BUS_KLINE)
		{
			DrawBusRadio(dis);
			return TRUE;
		}
		break;
	}
	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDC_BUS_HSCAN:
		case IDC_BUS_SWSCAN:
		case IDC_BUS_KLINE:
			if (HIWORD(wParam) == BN_CLICKED)
			{
				g_busSel = (LOWORD(wParam) == IDC_BUS_SWSCAN) ? 1
					: (LOWORD(wParam) == IDC_BUS_KLINE) ? 2 : 0;
				InvalidateRect(GetDlgItem(hwnd, IDC_BUS_HSCAN), nullptr, TRUE);
				InvalidateRect(GetDlgItem(hwnd, IDC_BUS_SWSCAN), nullptr, TRUE);
				InvalidateRect(GetDlgItem(hwnd, IDC_BUS_KLINE), nullptr, TRUE);
			}
			return 0;
		case IDC_REFRESH_BTN: RefreshAdapters(); return 0;
		case IDC_BROWSE_BTN: BrowseForDll(); return 0;
		case IDC_START_BTN: StartWorker(); return 0;
		case IDC_STOP_BTN: StopWorker(); return 0;
		case IDC_CLEAR_BTN:
			SendMessageW(g_logEdit, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(L""));
			return 0;
		case IDC_SAVE_BTN: SaveLog(); return 0;
		case IDC_DARK_CHECK:
			if (HIWORD(wParam) == BN_CLICKED)
			{
				g_darkManual = true;
				ApplyTheme(hwnd, IsDlgButtonChecked(hwnd, IDC_DARK_CHECK) == BST_CHECKED);
			}
			return 0;
		}
		break;
	case WM_SETTINGCHANGE:
		// Windows light/dark preference changed while we run: follow it
		// unless the user picked a manual override in this session.
		if (!g_darkManual)
		{
			bool sysDark = SystemUsesDark();
			CheckDlgButton(hwnd, IDC_DARK_CHECK, sysDark ? BST_CHECKED : BST_UNCHECKED);
			if (sysDark != g_dark) ApplyTheme(hwnd, sysDark);
		}
		return 0;
	case WM_CTLCOLORSTATIC:
	case WM_CTLCOLORBTN:
		if (g_dark)
		{
			HDC dc = reinterpret_cast<HDC>(wParam);
			SetBkColor(dc, kDarkBg);
			SetTextColor(dc, kDarkText);
			return reinterpret_cast<LRESULT>(g_brDarkBg);
		}
		break;
	case WM_CTLCOLOREDIT:
	case WM_CTLCOLORLISTBOX:
		if (g_dark)
		{
			HDC dc = reinterpret_cast<HDC>(wParam);
			SetBkColor(dc, kDarkEdit);
			SetTextColor(dc, kDarkText);
			return reinterpret_cast<LRESULT>(g_brDarkEdit);
		}
		break;
	case WM_TIMER:
		if (g_engine)
		{
			wchar_t buf[96];
			swprintf(buf, 96, L"RX: %lu   TX: %lu frames",
				g_engine->rxCount.load(), g_engine->txCount.load());
			SetWindowTextW(g_countStatic, buf);
		}
		return 0;
	case WM_APP_LOG_LINE:
	{
		auto* s = reinterpret_cast<std::string*>(lParam);
		AppendLogLine(Widen(*s));
		delete s;
		return 0;
	}
	case WM_APP_LOG_DONE:
		// Worker already exited; join + cleanup without signalling stop again.
		if (g_worker.joinable()) g_worker.join();
		if (g_engine) { delete g_engine; g_engine = nullptr; }
		g_running = false;
		KillTimer(hwnd, TIMER_ID);
		SetControlsEnabled(true);
		UpdateStatus(wParam == 0 ? L"Stopped" : L"Stopped with errors (see log)");
		return 0;
	case WM_CLOSE:
		if (g_running) StopWorker();
		DestroyWindow(hwnd);
		return 0;
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int RunGui(HINSTANCE hInstance, int nCmdShow)
{
	INITCOMMONCONTROLSEX icc = { sizeof(INITCOMMONCONTROLSEX), ICC_STANDARD_CLASSES };
	InitCommonControlsEx(&icc);
	ApplyPreferredAppMode(SystemUsesDark());

	WNDCLASSW wc = {};
	wc.lpfnWndProc = WndProc;
	wc.hInstance = hInstance;
	wc.lpszClassName = L"VirtualVehicleWindow";
	wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
	wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
	RegisterClassW(&wc);

	g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Virtual Vehicle — J2534 ECU Simulator",
		WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 776, 560,
		nullptr, nullptr, hInstance, nullptr);
	if (!g_hwnd) return 1;
	ShowWindow(g_hwnd, nCmdShow);
	UpdateWindow(g_hwnd);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0) > 0)
	{
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	if (g_worker.joinable()) { g_guiStop = true; g_worker.join(); }
	return 0;
}

int APIENTRY wWinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPWSTR lpCmdLine, int nCmdShow)
{
	(void)hPrevInstance;
	(void)lpCmdLine;

	int argc = 0;
	wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	if (argv && argc > 1)
	{
		// CLI mode: attach to the parent console (or allocate one if the
		// tool was launched without one, e.g. from a shortcut with args).
		// Only reopen stdout/stderr if no valid handle was inherited, so
		// redirection (`--list > file`, pipes) keeps working.
		if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
		HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
		if (!hOut || hOut == INVALID_HANDLE_VALUE)
		{
			FILE* dummy = nullptr;
			freopen_s(&dummy, "CONOUT$", "w", stdout);
			freopen_s(&dummy, "CONOUT$", "w", stderr);
		}
		int rc = RunConsole(argc, argv);
		LocalFree(argv);
		return rc;
	}
	if (argv) LocalFree(argv);
	return RunGui(hInstance, nCmdShow);
}
