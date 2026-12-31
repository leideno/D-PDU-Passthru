#include "pch.h"
#include "MockJ2534.h"
#include "ComPrimitive.h"
#include "ISO15765ComPrimitive.h"
#include "KLineComPrimitive.h"
#include "CANComPrimitive.h"
#include "KW82ComPrimitive.h"
#include "J1850ComPrimitive.h"
#include "ComLogicalLink.h"
#include "Logger.h"
#include "Settings.h"
#include "pdu_api.h"
#include "dpdu.h"

#include <vector>
#include <memory>
#include <cassert>
#include <iostream>

// Test framework macros
#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "FAIL: " << msg << " at " << __FILE__ << ":" << __LINE__ << std::endl; \
            g_testFailed = true; \
        } else { \
            std::cout << "PASS: " << msg << std::endl; \
        } \
        std::cout.flush(); \
        std::cerr.flush(); \
    } while(0)

#define TEST_ASSERT_EQ(a, b, msg) TEST_ASSERT((a) == (b), msg " (expected " #b ", got " #a ")")

// Global test state
static unsigned long g_testChannelID = 0;
static PDU_EVENT_ITEM* g_lastEvent = nullptr;
static bool g_testFailed = false;

// Mock callback for event signaling - matches CALLBACKFNC signature
void __stdcall TestEventCallback(T_PDU_EVT_DATA eventType, UNUM32 hMod, UNUM32 hCLL, void* pCllTag, void* pAPITag)
{
    // Event signaled
}

// Mock PDUDestroyItem for testing
T_PDU_ERROR __stdcall TestPDUDestroyItem(PDU_ITEM* pItem)
{
    if (pItem == nullptr)
    {
        return PDU_ERR_INVALID_PARAMETERS;
    }
    
    switch (pItem->ItemType)
    {
        case PDU_IT_STATUS:
        {
            PDU_EVENT_ITEM* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
            delete static_cast<PDU_STATUS_DATA*>(pIt->pData);
            pIt->pData = nullptr;
            delete pIt;
            break;
        }
        case PDU_IT_RESULT:
        {
            PDU_EVENT_ITEM* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
            PDU_RESULT_DATA* pData = static_cast<PDU_RESULT_DATA*>(pIt->pData);
            delete[] pData->pDataBytes;
            pData->pDataBytes = nullptr;
            delete pIt->pData;
            pIt->pData = nullptr;
            delete pIt;
            break;
        }
        default:
            break;
    }
    return PDU_STATUS_NOERROR;
}

// Helper to create a test ComLogicalLink with mocked J2534
std::shared_ptr<ComLogicalLink> CreateTestCLL(Protocol proto, unsigned long& outChannelID)
{
    std::cout << "  CreateTestCLL: Setting up mock J2534..." << std::endl;
    // Set up mock J2534
    SetupMockJ2534();
    std::cout << "  CreateTestCLL: Mock J2534 setup done" << std::endl;
    
    // Open device
    unsigned long deviceID = 0;
    std::cout << "  CreateTestCLL: Opening device..." << std::endl;
    MockPassThruOpen(nullptr, &deviceID);
    std::cout << "  CreateTestCLL: Device opened, deviceID=" << deviceID << std::endl;
    
    // Create CLL
    std::cout << "  CreateTestCLL: Creating CLL..." << std::endl;
    auto cll = std::make_shared<ComLogicalLink>(1, 1, deviceID, proto);
    std::cout << "  CreateTestCLL: CLL created" << std::endl;
    
    // Connect
    std::cout << "  CreateTestCLL: Connecting..." << std::endl;
    long ret = cll->Connect();
    std::cout << "  CreateTestCLL: Connected, ret=" << ret << std::endl;
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "CLL Connect");
    
    // Get the channel ID from the mock device (it's the first/only channel)
    if (g_mockDevice && !g_mockDevice->channels.empty())
    {
        outChannelID = g_mockDevice->channels.begin()->first;
        std::cout << "  CreateTestCLL: ChannelID=" << outChannelID << std::endl;
    }
    
    return cll;
}

// Test ISO15765 First Frame building
bool TestISO15765_FirstFrame()
{
    std::cout << "\n=== Test ISO15765 First Frame ===" << std::endl;
    std::cout.flush();
    g_testFailed = false;
    
    try {
        std::shared_ptr<ComLogicalLink> cll;
        unsigned long channelID = 0;
        std::cout << "  Creating CLL..." << std::endl;
        std::cout.flush();
        cll = CreateTestCLL(CLL_ISO15765, channelID);
        std::cout << "  CLL created, channelID=" << channelID << std::endl;
        std::cout.flush();
        
        // Create a mock response
        PASSTHRU_MSG rxMsg = {0};
        rxMsg.ProtocolID = ISO15765;
        rxMsg.DataSize = 3;
        rxMsg.Data[0] = 0x04;
        rxMsg.Data[1] = 0x05;
        rxMsg.Data[2] = 0x06;
        
        std::cout << "  Pushing RX message..." << std::endl;
        std::cout.flush();
        g_mockDevice->PushRxMessage(channelID, rxMsg);
        std::cout << "  RX message pushed" << std::endl;
        std::cout.flush();
        
        PDU_COP_CTRL_DATA ctrlData = {0};
        ctrlData.NumSendCycles = 1;
        ctrlData.NumReceiveCycles = 1;
        
        std::vector<UNUM8> testData = {0x10, 0x00, 0x03, 0x01, 0x02, 0x03, 0x00, 0x00}; // First Frame with 3 bytes
        ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, 8, testData.data(), &ctrlData, nullptr, ISO15765);
        
        std::cout << "  Calling SendRecv..." << std::endl;
        std::cout.flush();
        EventItemPtr pEvt;
        cop.SetChannelId(channelID);
        long ret = cop.SendRecv(pEvt);
        std::cout << "  SendRecv returned: " << ret << std::endl;
        std::cout.flush();
        
        TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv returns success");
        TEST_ASSERT(pEvt != nullptr, "Event generated");
        
        if (pEvt)
        {
            std::cout << "  Destroying event item..." << std::endl;
            std::cout.flush();
            TEST_ASSERT_EQ(pEvt->ItemType, PDU_IT_RESULT, "Event type is RESULT");
            PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
            TEST_ASSERT_EQ(pRes->NumDataBytes, 3, "Response has 3 bytes");
            TEST_ASSERT_EQ(pRes->pDataBytes[0], 0x04, "Response byte 0");
            TEST_ASSERT_EQ(pRes->pDataBytes[1], 0x05, "Response byte 1");
            TEST_ASSERT_EQ(pRes->pDataBytes[2], 0x06, "Response byte 2");
            std::cout << "  Calling TestPDUDestroyItem..." << std::endl;
            std::cout.flush();
            pEvt.reset();
            std::cout << "  TestPDUDestroyItem returned" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  Test finished, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
        
        // Clean up CLL
        std::cout << "  Disconnecting CLL..." << std::endl;
        std::cout.flush();
        if (cll)
        {
            cll->Disconnect();
            std::cout << "  CLL disconnected" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
    } catch (const std::exception& e) {
        std::cerr << "EXCEPTION in test: " << e.what() << std::endl;
        g_testFailed = true;
    } catch (...) {
        std::cerr << "UNKNOWN EXCEPTION in test" << std::endl;
        g_testFailed = true;
    }
    
    std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
    std::cout.flush();
    bool result = !g_testFailed;
    std::cout << "  Returning: " << result << std::endl;
    std::cout.flush();
    return result;
}

// Test ISO15765 Multi-Frame (simulated via J2534 flow control)
bool TestISO15765_MultiFrame()
{
    std::cout << "\n=== Test ISO15765 Multi-Frame ===" << std::endl;
    std::cout.flush();
    g_testFailed = false;
    
    std::shared_ptr<ComLogicalLink> cll;
    unsigned long channelID = 0;
    
    try {
        std::cout << "  Creating CLL..." << std::endl;
        std::cout.flush();
        cll = CreateTestCLL(CLL_ISO15765, channelID);
        std::cout << "  CLL created, channelID=" << channelID << std::endl;
        std::cout.flush();
        
        // Create a large payload (>7 bytes)
        std::vector<UNUM8> largePayload(20, 0xAA); // 20 bytes
        
        PDU_COP_CTRL_DATA ctrlData = {0};
        ctrlData.NumSendCycles = 1;
        ctrlData.NumReceiveCycles = 1;
        
        ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)largePayload.size(), largePayload.data(), &ctrlData, nullptr, ISO15765);
        
        // Mock multi-frame response (reassembled by J2534)
        PASSTHRU_MSG rxMsg = {0};
        rxMsg.ProtocolID = ISO15765;
        rxMsg.DataSize = 15;
        for (int i = 0; i < 15; ++i)
        {
            rxMsg.Data[i] = 0x10 + i;
        }
        
        std::cout << "  Pushing RX message..." << std::endl;
        std::cout.flush();
        g_mockDevice->PushRxMessage(channelID, rxMsg);
        std::cout << "  RX message pushed" << std::endl;
        std::cout.flush();
        
        EventItemPtr pEvt;
        std::cout << "  Calling SendRecv..." << std::endl;
        std::cout.flush();
        cop.SetChannelId(channelID);
        long ret = cop.SendRecv(pEvt);
        std::cout << "  SendRecv returned: " << ret << std::endl;
        std::cout.flush();
        
        TEST_ASSERT_EQ(ret, STATUS_NOERROR, "Multi-frame SendRecv returns success");
        TEST_ASSERT(pEvt != nullptr, "Event generated");
        
        if (pEvt)
        {
            std::cout << "  Destroying event item..." << std::endl;
            std::cout.flush();
            PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
            TEST_ASSERT_EQ(pRes->NumDataBytes, 15, "Reassembled response has 15 bytes");
            std::cout << "  Calling TestPDUDestroyItem..." << std::endl;
            std::cout.flush();
            pEvt.reset();
            std::cout << "  TestPDUDestroyItem returned" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  Test finished, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
    } catch (const std::exception& e) {
        std::cerr << "EXCEPTION in test: " << e.what() << std::endl;
        g_testFailed = true;
    } catch (...) {
        std::cerr << "UNKNOWN EXCEPTION in test" << std::endl;
        g_testFailed = true;
    }
    
    // Clean up CLL
    std::cout << "  Disconnecting CLL..." << std::endl;
    std::cout.flush();
    if (cll)
    {
        cll->Disconnect();
        std::cout << "  CLL disconnected" << std::endl;
        std::cout.flush();
    }
    
    std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
    std::cout.flush();
    bool result = !g_testFailed;
    std::cout << "  Returning: " << result << std::endl;
    std::cout.flush();
    return result;
}

// Test ISO14230 Checksum
bool TestISO14230_Checksum()
{
    std::cout << "\n=== Test ISO14230 Checksum ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_ISO14230, channelID);
    
    // Test checksum calculation
    std::vector<UNUM8> data = {0x81, 0x10, 0xF1, 0x81}; // 4 bytes
    UNUM8 csum = 0;
    for (size_t i = 0; i < data.size(); ++i)
    {
        csum += data[i];
    }
    
    TEST_ASSERT_EQ(csum, (UNUM8)(0x81 + 0x10 + 0xF1 + 0x81), "Checksum calculation");
    
    // Test with StartComm
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    std::vector<UNUM8> initData = {0x81, 0x10, 0xF1, 0x81, 0x00}; 
    KLineComPrimitive cop(PDU_COPT_STARTCOMM, 5, initData.data(), &ctrlData, nullptr, ISO14230,
        KLineComPrimitive::InitMode::FastInit, "ISO14230");
    
    // Mock Fast Init response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = ISO14230;
    rxMsg.DataSize = 4;
    rxMsg.Data[0] = 0x83;
    rxMsg.Data[1] = 0xF1;
    rxMsg.Data[2] = 0x10;
    rxMsg.Data[3] = 0xC1;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    EventItemPtr pEvt;
    cop.SetChannelId(channelID);
    long ret = cop.StartComm(pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "ISO14230 StartComm returns success");
    TEST_ASSERT(pEvt != nullptr, "Event generated");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->NumDataBytes, 4, "Response has 4 bytes");
        pEvt.reset();
    }
    
    return !g_testFailed;
}

// Test CAN ComPrimitive
bool TestCAN_ComPrimitive()
{
    std::cout << "\n=== Test CAN ComPrimitive ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 8, canData.data(), &ctrlData, nullptr, CAN);
    
    // Mock CAN response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 8;
    rxMsg.Data[0] = 0x10;
    rxMsg.Data[1] = 0x20;
    rxMsg.Data[2] = 0x30;
    rxMsg.Data[3] = 0x40;
    rxMsg.Data[4] = 0x50;
    rxMsg.Data[5] = 0x60;
    rxMsg.Data[6] = 0x70;
    rxMsg.Data[7] = 0x80;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    EventItemPtr pEvt;
    cop.SetChannelId(channelID);
    long ret = cop.SendRecv(pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "CAN SendRecv returns success");
    TEST_ASSERT(pEvt != nullptr, "Event generated");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->NumDataBytes, 8, "CAN response has 8 bytes");
        pEvt.reset();
    }
    
    return !g_testFailed;
}

// Test Expected Response Matching
bool TestExpectedResponse()
{
    std::cout << "\n=== Test Expected Response Matching ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    // Set up expected response
    UNUM8 maskData[] = {0xFF, 0xFF, 0x00};
    UNUM8 patternData[] = {0x7F, 0x10, 0x00};
    
    PDU_EXP_RESP_DATA expected = {0};
    expected.ResponseType = 0;
    expected.AcceptanceId = 42;
    expected.NumMaskPatternBytes = 3;
    expected.pMaskData = maskData;
    expected.pPatternData = patternData;
    expected.NumUniqueRespIds = 0;
    expected.pUniqueRespIds = nullptr;
    
    ctrlData.NumPossibleExpectedResponses = 1;
    ctrlData.pExpectedResponseArray = &expected;
    
    std::vector<UNUM8> reqData = {0x01, 0x10, 0x03};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 3, reqData.data(), &ctrlData, nullptr, CAN);
    
    // Mock matching response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 3;
    rxMsg.Data[0] = 0x7F;
    rxMsg.Data[1] = 0x10;
    rxMsg.Data[2] = 0x55;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    EventItemPtr pEvt;
    cop.SetChannelId(channelID);
    long ret = cop.SendRecv(pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with expected response returns success");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->AcceptanceId, 42, "AcceptanceId matches expected response");
        pEvt.reset();
    }
    
    // Test non-matching response
    rxMsg.Data[0] = 0x7E;
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    pEvt = nullptr;
    cop.SetChannelId(channelID);
    ret = cop.SendRecv(pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with non-matching response returns success");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->AcceptanceId, 1, "Default AcceptanceId=1 for non-match");
        pEvt.reset();
    }
    
    return !g_testFailed;
}

// Test TxFlag handling
bool TestTxFlags()
{
    std::cout << "\n=== Test TxFlag Handling ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    // Set TxFlag: RAW_MODE (bit 0) + EXT_ADDR (bit 1)
    UNUM8 txFlagData[4] = {0x03, 0x00, 0x00, 0x00};
    ctrlData.TxFlag.NumFlagBytes = 4;
    ctrlData.TxFlag.pFlagData = txFlagData;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03, 0x04};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 4, canData.data(), &ctrlData, nullptr, CAN);
    
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 4;
    rxMsg.Data[0] = 0x10;
    rxMsg.Data[1] = 0x20;
    rxMsg.Data[2] = 0x30;
    rxMsg.Data[3] = 0x40;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    EventItemPtr pEvt;
    cop.SetChannelId(channelID);
    long ret = cop.SendRecv(pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with TxFlags returns success");
    
    if (pEvt)
    {
        pEvt.reset();
    }
    
    return !g_testFailed;
}

// Test ComParam Get/Set
bool TestComParams()
{
    std::cout << "\n=== Test ComParam Get/Set ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_ISO15765, channelID);
    
    // Test GetComParam
    PDU_PARAM_ITEM* pParam = nullptr;
    T_PDU_ERROR ret = cll->GetComParam(0x20, &pParam); // DATA_RATE
    
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "GetComParam returns success");
    TEST_ASSERT(pParam != nullptr, "Param item returned");
    
    if (pParam)
    {
        TEST_ASSERT_EQ(pParam->ComParamId, 0x20, "ParamId matches");
        TEST_ASSERT_EQ(pParam->ComParamDataType, PDU_PT_UNUM32, "DataType is UNUM32");
        UNUM32 value = *(UNUM32*)pParam->pComParamData;
        TEST_ASSERT_EQ(value, 500000, "Default baud rate is 500000");
        TestPDUDestroyItem((PDU_ITEM*)pParam);
    }
    
    // Test SetComParam
    PDU_PARAM_ITEM param = {};
    param.ItemType = PDU_IT_PARAM;
    param.ComParamId = 0x10; // ISO15765_BS
    param.ComParamClass = PDU_PC_COM;
    param.ComParamDataType = PDU_PT_UNUM32;
    UNUM32 newValue = 8;
    param.pComParamData = &newValue;
    
    ret = cll->SetComParam(&param);
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "SetComParam returns success");
    
    // Verify it was set
    ret = cll->GetComParam(0x10, &pParam);
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "GetComParam after set returns success");
    
    if (pParam)
    {
        UNUM32 value = *(UNUM32*)pParam->pComParamData;
        TEST_ASSERT_EQ(value, 8, "BS value updated to 8");
        TestPDUDestroyItem((PDU_ITEM*)pParam);
    }
    
    return !g_testFailed;
}

// Test Delay ComPrimitive
bool TestDelayComPrimitive()
{
    std::cout << "\n=== Test Delay ComPrimitive ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.Time = 10; // 10ms delay
    
    UNUM32 hCoP = cll->StartComPrimitive(PDU_COPT_DELAY, 0, nullptr, &ctrlData, nullptr);
    
    TEST_ASSERT(hCoP != 0, "Delay CoP handle created");
    
    return !g_testFailed;
}

// Test ComLogicalLink event queue
bool TestEventQueue()
{
    std::cout << "\n=== Test Event Queue ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    cll->RegisterEventCallback(TestEventCallback);
    
    // Start a simple CoP
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 0;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03};
    UNUM32 hCoP = cll->StartComPrimitive(PDU_COPT_SENDRECV, 3, canData.data(), &ctrlData, nullptr);
    
    TEST_ASSERT(hCoP != 0, "CoP handle created");
    
    // Run the event loop briefly
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    
    // Check for events
    PDU_EVENT_ITEM* pEvt = nullptr;
    bool hasEvent = cll->GetEvent(pEvt);
    
    std::cout << "Event queue test: hasEvent=" << hasEvent << std::endl;
    
    if (pEvt)
    {
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test ComPrimitive with NULL control data (allowed by ISO 22900-2)
bool TestNullControlData()
{
    std::cout << "\n=== Test Null Control Data ===" << std::endl;
    g_testFailed = false;

    CANComPrimitive cop(PDU_COPT_SENDRECV, 0, nullptr, nullptr, nullptr, CAN);
    TEST_ASSERT(cop.getHandle() != 0, "CoP created with NULL pCopCtrlData");
    TEST_ASSERT_EQ((int)cop.GetStatus(), (int)PDU_COPST_IDLE, "Initial CoP status is IDLE");

    EventItemPtr pEvt;
    cop.Execute(pEvt);
    TEST_ASSERT(pEvt != nullptr && pEvt->ItemType == PDU_IT_STATUS, "EXECUTING status event generated");
    pEvt.reset();

    pEvt = nullptr;
    cop.Finish(pEvt);
    TEST_ASSERT(pEvt != nullptr, "FINISHED status event generated");
    if (pEvt)
    {
        TEST_ASSERT_EQ(*(PDU_STATUS_DATA*)pEvt->pData, PDU_COPST_FINISHED, "Final status is FINISHED");
        pEvt.reset();
    }

    return !g_testFailed;
}

// Test that ComPrimitive deep-copies caller-owned TxFlag and expected response arrays
bool TestControlDataDeepCopy()
{
    std::cout << "\n=== Test Control Data Deep Copy ===" << std::endl;
    g_testFailed = false;

    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);

    UNUM8 mask[2] = { 0xFF, 0xFF };
    UNUM8 pattern[2] = { 0x7F, 0x10 };
    UNUM8 flags[4] = { 0, 0, 1, 0 };
    PDU_EXP_RESP_DATA expected = {};
    expected.AcceptanceId = 42;
    expected.NumMaskPatternBytes = 2;
    expected.pMaskData = mask;
    expected.pPatternData = pattern;

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 1;
    ctrl.NumPossibleExpectedResponses = 1;
    ctrl.pExpectedResponseArray = &expected;
    ctrl.TxFlag.NumFlagBytes = 4;
    ctrl.TxFlag.pFlagData = flags;

    std::vector<UNUM8> req = { 0x22, 0x10 };
    CANComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)req.size(), req.data(), &ctrl, nullptr, CAN);
    cop.SetRawMode(true);

    // Caller releases/overwrites its buffers immediately after PDUStartComPrimitive.
    memset(mask, 0, sizeof(mask));
    memset(pattern, 0, sizeof(pattern));
    memset(flags, 0, sizeof(flags));
    memset(&expected, 0, sizeof(expected));

    PASSTHRU_MSG rxMsg = {};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 2;
    rxMsg.Data[0] = 0x7F;
    rxMsg.Data[1] = 0x10;
    g_mockDevice->PushRxMessage(channelID, rxMsg);

    EventItemPtr pEvt;
    cop.SetChannelId(channelID);
    long ret = cop.SendRecv(pEvt);
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv succeeds after caller buffers are overwritten");
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = static_cast<PDU_RESULT_DATA*>(pEvt->pData);
        TEST_ASSERT_EQ(pRes->AcceptanceId, 42, "Deep-copied expected response still matches");
        pEvt.reset();
    }

    cll->Disconnect();
    return !g_testFailed;
}

// Regression test for the exported API path (catches lock-order deadlocks in PDUCreateComLogicalLink)
bool TestApiComLogicalLinkLifecycle()
{
    std::cout << "\n=== Test API ComLogicalLink Lifecycle ===" << std::endl;
    g_testFailed = false;

    TEST_ASSERT_EQ(PDUConstruct(nullptr, nullptr), PDU_STATUS_NOERROR, "PDUConstruct succeeds");
    TEST_ASSERT_EQ(PDUConstruct(nullptr, nullptr), PDU_ERR_SHARING_VIOLATION, "Second PDUConstruct rejected");

    UNUM32 protoId = 0;
    TEST_ASSERT_EQ(PDUGetObjectId(PDU_OBJT_PROTOCOL, (CHAR8*)"ISO_14230_3_on_ISO_14230_2", &protoId), PDU_STATUS_NOERROR, "PDUGetObjectId succeeds");
    TEST_ASSERT_EQ(PDUGetObjectId(PDU_OBJT_PROTOCOL, (CHAR8*)"ISO_14230_3_on_ISO_14230_2", &protoId), PDU_STATUS_NOERROR, "PDUGetObjectId is idempotent");

    TEST_ASSERT_EQ(PDUModuleConnect(0), PDU_STATUS_NOERROR, "PDUModuleConnect succeeds");

    PDU_RSC_DATA rscData = {};
    rscData.ProtocolId = protoId;
    UNUM32 hCLL = PDU_HANDLE_UNDEF;
    TEST_ASSERT_EQ(PDUCreateComLogicalLink(0, &rscData, 0, nullptr, &hCLL, nullptr), PDU_STATUS_NOERROR, "PDUCreateComLogicalLink succeeds");

    TEST_ASSERT_EQ(PDUConnect(0, hCLL), PDU_STATUS_NOERROR, "PDUConnect succeeds");

    T_PDU_STATUS status = PDU_MODST_NOT_AVAIL;
    TEST_ASSERT_EQ(PDUGetStatus(0, hCLL, PDU_HANDLE_UNDEF, &status, nullptr, nullptr), PDU_STATUS_NOERROR, "PDUGetStatus succeeds");
    TEST_ASSERT_EQ((int)status, (int)PDU_CLLST_ONLINE, "CLL is online");

    TEST_ASSERT_EQ(PDUDisconnect(0, hCLL), PDU_STATUS_NOERROR, "PDUDisconnect succeeds");
    TEST_ASSERT_EQ(PDUDestroyComLogicalLink(0, hCLL), PDU_STATUS_NOERROR, "PDUDestroyComLogicalLink succeeds");
    TEST_ASSERT_EQ(PDUModuleDisconnect(0), PDU_STATUS_NOERROR, "PDUModuleDisconnect succeeds");
    TEST_ASSERT_EQ(PDUDestruct(), PDU_STATUS_NOERROR, "PDUDestruct succeeds");

    return !g_testFailed;
}

// Test J2534-2 J1962_PINS pin selection from D-PDU pin data
bool TestJ2534PinSelection()
{
    std::cout << "\n=== Test J2534-2 Pin Selection ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA canPins[] = { { 3, 0x50 }, { 11, 0x51 } }; // CAN_H pin 3, CAN_L pin 11
    ComLogicalLink cll(1, 1, deviceID, CLL_ISO15765, nullptr, true, canPins, 2);
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "J2534-2 CAN_PS connect succeeds");

    unsigned long channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)ISO15765_PS, "ISO15765_PS protocol used");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x030B, "J1962_PINS = 0x030B (3/11)");

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    std::vector<UNUM8> frame = { 0x00, 0x00, 0x07, 0xFF, 0x02, 0x10, 0x01 };
    ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)frame.size(), frame.data(), &ctrl, nullptr, ISO15765);
    cop.SetRawMode(true);
    cop.SetJ2534ProtocolId(cll.GetJ2534ProtocolId());
    EventItemPtr pEvt;
    cop.SetChannelId(channelID); cop.SendRecv(pEvt);
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->txHistory.back().msg.ProtocolID,
        (unsigned long)ISO15765_PS, "TX message uses connected _PS ProtocolID");
    pEvt.reset();
    cll.Disconnect();

    SetupMockJ2534();
    MockPassThruOpen(nullptr, &deviceID);
    PDU_PIN_DATA swPin[] = { { 1, 0x55 } }; // Single-wire CAN on pin 1
    ComLogicalLink swCll(1, 2, deviceID, CLL_ISO15765, nullptr, true, swPin, 1);
    TEST_ASSERT_EQ(swCll.Connect(), STATUS_NOERROR, "J2534-2 SW_ISO15765_PS connect succeeds");

    channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)SW_ISO15765_PS, "SW_ISO15765_PS protocol used");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x0100, "J1962_PINS = 0x0100 (SWCAN pin 1)");
    swCll.Disconnect();

    // K-Line on pins 7+8 muxed together (vehicles split modules across both)
    SetupMockJ2534();
    MockPassThruOpen(nullptr, &deviceID);
    PDU_PIN_DATA kPins[] = { { 7, 0x55 }, { 8, 0x55 } };
    ComLogicalLink kCll(1, 3, deviceID, CLL_ISO14230, nullptr, false, kPins, 2);
    TEST_ASSERT_EQ(kCll.Connect(), STATUS_NOERROR, "J2534-2 K-Line 7+8 connect succeeds");

    channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)ISO14230_PS, "ISO14230_PS protocol used for 7+8");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x0708, "J1962_PINS = 0x0708 (K-Line 7+8 mux)");
    kCll.Disconnect();

    // K-Line on pin 8 alone keeps single-pin selection
    SetupMockJ2534();
    MockPassThruOpen(nullptr, &deviceID);
    PDU_PIN_DATA k8Pin[] = { { 8, 0x55 } };
    ComLogicalLink k8Cll(1, 4, deviceID, CLL_ISO14230, nullptr, false, k8Pin, 1);
    TEST_ASSERT_EQ(k8Cll.Connect(), STATUS_NOERROR, "J2534-2 K-Line pin 8 connect succeeds");

    channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)ISO14230_PS, "ISO14230_PS protocol used for pin 8");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x0800, "J1962_PINS = 0x0800 (K-Line pin 8)");
    k8Cll.Disconnect();

    return !g_testFailed;
}

// Test sharing one J2534 channel when multiple CLLs request the same J1962 pins
bool TestSharedPinChannel()
{
    std::cout << "\n=== Test Shared Pin Channel ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA pins[] = { { 6, 0x50 }, { 14, 0x51 } };
    ComLogicalLink first(1, 1, deviceID, CLL_ISO15765, nullptr, true, pins, 2);
    ComLogicalLink second(1, 2, deviceID, CLL_ISO15765, nullptr, true, pins, 2);
    TEST_ASSERT_EQ(first.Connect(), STATUS_NOERROR, "First CLL connects");
    TEST_ASSERT_EQ(second.Connect(), STATUS_NOERROR, "Second CLL shares the pin channel");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "Only one J2534 channel remains open");
    TEST_ASSERT_EQ(g_mockDevice->channels.begin()->second->config[J1962_PINS],
        (unsigned long)0x060E, "Shared channel keeps J1962_PINS = 0x060E");

    second.Disconnect();
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "Channel stays open for first CLL");
    first.Disconnect();
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 0, "Channel closes after last CLL disconnects");

    return !g_testFailed;
}

// Test GMLAN SW-CAN: pin-1 baud default, HV wakeup and 0xFE extended addressing
bool TestGmlanSwCan()
{
    std::cout << "\n=== Test GMLAN SW-CAN ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA swPin[] = { { 1, 0x55 } }; // Single-wire CAN on pin 1
    ComLogicalLink cll(1, 1, deviceID, CLL_ISO15765, nullptr, false, swPin, 1);
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "SW-CAN CLL connects");

    unsigned long channelID = g_mockDevice->channels.begin()->first;
    auto* channel = g_mockDevice->channels[channelID].get();
    TEST_ASSERT_EQ(channel->protocolID, (unsigned long)SW_ISO15765_PS, "SW_ISO15765_PS protocol used");
    TEST_ASSERT_EQ(channel->baudRate, (unsigned long)33333, "SW-CAN baud defaults to 33333");
    TEST_ASSERT_EQ(channel->config[CAN_MIXED_FORMAT], (unsigned long)CAN_MIXED_FORMAT_ON,
        "CAN_MIXED_FORMAT_ON enabled on ISO15765 channel");
    TEST_ASSERT(channel->hasFlowControlFilter, "FLOW_CONTROL_FILTER created");
    TEST_ASSERT_EQ((unsigned long)channel->flowControlMsg.DataSize, (unsigned long)4,
        "Flow-control message is CAN ID field only (DataSize 4)");
    TEST_ASSERT_EQ((int)channel->flowControlMsg.Data[0], 0, "Flow-control CAN ID field is zero");
    for (const auto& kv : channel->filters)
    {
        if (kv.second.type == FLOW_CONTROL_FILTER)
        {
            TEST_ASSERT_EQ((unsigned long)kv.second.mask.DataSize, (unsigned long)4,
                "Mask DataSize equals FlowControl DataSize");
            TEST_ASSERT_EQ((unsigned long)kv.second.pattern.DataSize, (unsigned long)4,
                "Pattern DataSize equals FlowControl DataSize");
        }
    }

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 0;

    // High-voltage wakeup pattern must become a SW_CAN_HV_TX pulse, not a frame.
    std::vector<UNUM8> hvData = { 0x00, 0x00, 0x01, 0x00 };
    ISO15765ComPrimitive hvCop(PDU_COPT_SENDRECV, (UNUM32)hvData.size(), hvData.data(), &ctrl, nullptr, ISO15765);
    hvCop.SetJ2534ProtocolId(cll.GetJ2534ProtocolId());
    EventItemPtr pEvt;
    TEST_ASSERT_EQ((hvCop.SetChannelId(channelID), hvCop.SendRecv(pEvt)), STATUS_NOERROR, "HV wakeup SendRecv succeeds");
    TEST_ASSERT(!channel->txHistory.empty(), "HV wakeup written to channel");
    if (!channel->txHistory.empty())
    {
        const auto& msg = channel->txHistory.back().msg;
        TEST_ASSERT((msg.TxFlags & SW_CAN_HV_TX) != 0, "HV wakeup uses SW_CAN_HV_TX flag");
        TEST_ASSERT_EQ((unsigned long)msg.DataSize, (unsigned long)4, "HV wakeup is 4 bytes");
        TEST_ASSERT_EQ((int)msg.Data[2], 1, "HV wakeup payload preserved");
    }

    // Extended addressing: 0xFE target byte stays ahead of the inserted ISO-TP PCI.
    std::vector<UNUM8> extData = { 0xFE, 0x3E, 0x00 };
    ISO15765ComPrimitive extCop(PDU_COPT_SENDRECV, (UNUM32)extData.size(), extData.data(), &ctrl, nullptr, ISO15765);
    extCop.SetJ2534ProtocolId(cll.GetJ2534ProtocolId());
    TEST_ASSERT_EQ((extCop.SetChannelId(channelID), extCop.SendRecv(pEvt)), STATUS_NOERROR, "Extended-address SendRecv succeeds");
    TEST_ASSERT(!channel->txHistory.empty(), "Extended-address frame written");
    if (!channel->txHistory.empty())
    {
        const auto& msg = channel->txHistory.back().msg;
        TEST_ASSERT_EQ((int)msg.Data[0], 0xFE, "Frame starts with extended address 0xFE");
        TEST_ASSERT_EQ((int)msg.Data[1], 0x02, "Length PCI inserted after extended address");
        TEST_ASSERT_EQ((int)msg.Data[2], 0x3E, "Service byte follows PCI");
        TEST_ASSERT_EQ((unsigned long)msg.DataSize, (unsigned long)4, "Extended SF is FE+PCI+2 bytes");
    }

    cll.Disconnect();
    return !g_testFailed;
}

// Test physical bus switching: HS-CAN (6/14) and SW-CAN (pin 1) CLLs on a
// single-transceiver adapter share one physical channel, switching on demand.
bool TestGmlanBusSwitching()
{
    std::cout << "\n=== Test GMLAN Bus Switching ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA hsPins[] = { { 6, 0x50 }, { 14, 0x51 } };
    PDU_PIN_DATA swPin[] = { { 1, 0x55 } };
    ComLogicalLink hsCll(1, 1, deviceID, CLL_ISO15765, nullptr, false, hsPins, 2);
    ComLogicalLink swCll(1, 2, deviceID, CLL_ISO15765, nullptr, false, swPin, 1);

    TEST_ASSERT_EQ(hsCll.Connect(), STATUS_NOERROR, "HS-CAN CLL connects");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "One physical channel after HS connect");
    TEST_ASSERT_EQ(g_mockDevice->channels.begin()->second->baudRate, (unsigned long)500000,
        "HS-CAN baud defaults to 500000");

    TEST_ASSERT_EQ(swCll.Connect(), STATUS_NOERROR, "SW-CAN CLL connects");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "SW connect parks HS bus (still one channel)");
    TEST_ASSERT_EQ(g_mockDevice->channels.begin()->second->config[J1962_PINS],
        (unsigned long)0x0100, "Active bus is SW-CAN pin 1");

    // A CoP on the parked HS CLL must switch the physical bus back.
    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 0;
    std::vector<UNUM8> data = { 0x10, 0x01 };
    UNUM32 hCoP = hsCll.StartComPrimitive(PDU_COPT_SENDRECV, (UNUM32)data.size(), data.data(), &ctrl, nullptr);
    TEST_ASSERT(hCoP != 0, "HS CoP created");

    bool switchedBack = false;
    for (int i = 0; i < 200 && !switchedBack; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (g_mockDevice->channels.size() == 1)
        {
            auto* ch = g_mockDevice->channels.begin()->second.get();
            auto it = ch->config.find(J1962_PINS);
            switchedBack = it != ch->config.end() && it->second == 0x060E && !ch->txHistory.empty();
        }
    }
    TEST_ASSERT(switchedBack, "HS CoP switched physical bus back to pins 6/14 and transmitted");

    swCll.Disconnect();
    hsCll.Disconnect();
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 0, "All channels closed after disconnect");

    return !g_testFailed;
}

// Test SAE J1850 VPW: pin-select connect on pin 2, idempotent reconnect, SendRecv
bool TestJ1850Vpw()
{
    std::cout << "\n=== Test J1850 VPW ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA vpwPin[] = { { 2, 0x54 } }; // as sent by Tech2Win for SAE_J2190_on_SAE_J1850_VPW
    ComLogicalLink cll(1, 1, deviceID, CLL_J1850VPW, nullptr, true, vpwPin, 1);
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "J1850VPW_PS connect succeeds");
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "second Connect is idempotent");

    unsigned long channelID = g_mockDevice->channels.begin()->first;
    auto* channel = g_mockDevice->channels[channelID].get();
    TEST_ASSERT_EQ(channel->protocolID, (unsigned long)J1850VPW_PS, "J1850VPW_PS protocol used");
    TEST_ASSERT_EQ(channel->config[J1962_PINS], (unsigned long)0x0200, "J1962_PINS = 0x0200 (pin 2)");
    TEST_ASSERT_EQ(channel->baudRate, (unsigned long)10400, "VPW baud defaults to 10400");

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 1;
    std::vector<UNUM8> frame = { 0x6C, 0xF0, 0x01, 0x20 };
    J1850ComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)frame.size(), frame.data(), &ctrl, nullptr, J1850VPW);
    cop.SetJ2534ProtocolId(cll.GetJ2534ProtocolId());

    PASSTHRU_MSG rxMsg = { 0 };
    rxMsg.ProtocolID = J1850VPW_PS;
    rxMsg.DataSize = 4;
    rxMsg.Data[0] = 0x4C; rxMsg.Data[1] = 0xF0; rxMsg.Data[2] = 0x01; rxMsg.Data[3] = 0x60;
    g_mockDevice->PushRxMessage(channelID, rxMsg);

    EventItemPtr pEvt;
    TEST_ASSERT_EQ((cop.SetChannelId(channelID), cop.SendRecv(pEvt)), STATUS_NOERROR, "J1850 SendRecv succeeds");
    TEST_ASSERT(!channel->txHistory.empty(), "J1850 frame written");
    if (!channel->txHistory.empty())
    {
        const auto& msg = channel->txHistory.back().msg;
        TEST_ASSERT_EQ(msg.ProtocolID, (unsigned long)J1850VPW_PS, "TX uses J1850VPW_PS ProtocolID");
        TEST_ASSERT_EQ((unsigned long)msg.DataSize, (unsigned long)4, "TX frame is 4 bytes");
        TEST_ASSERT_EQ((int)msg.Data[0], 0x6C, "TX frame header byte preserved");
    }
    TEST_ASSERT(pEvt != nullptr, "Result event generated");
    if (pEvt)
    {
        auto* pRes = static_cast<PDU_RESULT_DATA*>(pEvt->pData);
        TEST_ASSERT_EQ(pRes->NumDataBytes, 4, "RX frame is 4 bytes");
        TEST_ASSERT_EQ((int)pRes->pDataBytes[3], 0x60, "RX payload byte preserved");
        pEvt.reset();
    }

    cll.Disconnect();
    return !g_testFailed;
}

// Test Unique Response ID Table (ISO 22900-2 s9.4.27/28, CAN subset)
bool TestUniqueRespIdTable()
{
    std::cout << "\n=== Test UniqueRespIdTable ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    UNUM32 usdtParamId = RegisterPduObject(PDU_OBJT_COMPARAM, "CP_CanRespUSDTId");
    TEST_ASSERT(usdtParamId != PDU_ID_UNDEF, "CP_CanRespUSDTId registered");

    PDU_PIN_DATA pins[] = { { 6, 0x50 }, { 14, 0x51 } };
    ComLogicalLink cll(1, 1, deviceID, CLL_ISO15765, nullptr, true, pins, 2);

    // Before any Set: one default entry with PDU_ID_UNDEF (spec 9.4.27)
    PDU_UNIQUE_RESP_ID_TABLE_ITEM* got = nullptr;
    TEST_ASSERT_EQ(cll.GetUniqueRespIdTable(&got), PDU_STATUS_NOERROR, "GetUniqueRespIdTable before Set");
    TEST_ASSERT(got != nullptr && got->NumEntries == 1 && got->pUniqueData[0].UniqueRespIdentifier == PDU_ID_UNDEF,
        "Default entry is PDU_ID_UNDEF");
    if (got) PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(got));

    // Install a table: ECU variant 0x1111 responds on CAN ID 0x7E8
    static UNUM32 respIdValue = 0x7E8;
    PDU_PARAM_ITEM param = {};
    param.ItemType = PDU_IT_PARAM;
    param.ComParamId = usdtParamId;
    param.ComParamDataType = PDU_PT_UNUM32;
    param.ComParamClass = PDU_PC_UNIQUE_ID;
    param.pComParamData = &respIdValue;

    PDU_ECU_UNIQUE_RESP_DATA entry = {};
    entry.UniqueRespIdentifier = 0x1111;
    entry.NumParamItems = 1;
    entry.pParams = &param;

    PDU_UNIQUE_RESP_ID_TABLE_ITEM table = {};
    table.ItemType = PDU_IT_UNIQUE_RESP_ID_TABLE;
    table.NumEntries = 1;
    table.pUniqueData = &entry;

    TEST_ASSERT_EQ(cll.SetUniqueRespIdTable(&table), PDU_STATUS_NOERROR, "SetUniqueRespIdTable succeeds");

    got = nullptr;
    TEST_ASSERT_EQ(cll.GetUniqueRespIdTable(&got), PDU_STATUS_NOERROR, "GetUniqueRespIdTable after Set");
    TEST_ASSERT(got != nullptr && got->NumEntries == 1 && got->pUniqueData[0].UniqueRespIdentifier == 0x1111,
        "Installed entry round-trips");
    if (got) PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(got));

    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "CLL connects (activates working table)");

    unsigned long channelID = g_mockDevice->channels.begin()->first;

    PASSTHRU_MSG rxMsg = { 0 };
    rxMsg.ProtocolID = ISO15765_PS;
    rxMsg.DataSize = 7;
    rxMsg.Data[0] = 0x00; rxMsg.Data[1] = 0x00; rxMsg.Data[2] = 0x07; rxMsg.Data[3] = 0xE8;
    rxMsg.Data[4] = 0x62; rxMsg.Data[5] = 0xF1; rxMsg.Data[6] = 0x90;
    g_mockDevice->PushRxMessage(channelID, rxMsg);

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 1;
    std::vector<UNUM8> frame = { 0x00, 0x00, 0x07, 0xE0, 0x22, 0xF1, 0x90 };
    UNUM32 hCoP = cll.StartComPrimitive(PDU_COPT_SENDRECV, (UNUM32)frame.size(), frame.data(), &ctrl, nullptr);
    TEST_ASSERT(hCoP != 0, "CoP created");

    PDU_EVENT_ITEM* resultEvt = nullptr;
    for (int i = 0; i < 100 && !resultEvt; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        PDU_EVENT_ITEM* evt = nullptr;
        if (cll.GetEvent(evt) && evt && evt->ItemType == PDU_IT_RESULT)
        {
            resultEvt = evt;
        }
        else if (evt)
        {
            TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(evt));
        }
    }
    TEST_ASSERT(resultEvt != nullptr, "Result event received");
    if (resultEvt)
    {
        auto* pRes = static_cast<PDU_RESULT_DATA*>(resultEvt->pData);
        TEST_ASSERT_EQ(pRes->UniqueRespIdentifier, (UNUM32)0x1111, "Result stamped with UniqueRespIdentifier 0x1111");
        TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(resultEvt));
    }

    cll.Disconnect();
    return !g_testFailed;
}

// Test SW-CAN pin-select failure must not silently fall back to hardwired CAN (pins 6/14)
bool TestSwCanNoFallback()
{
    std::cout << "\n=== Test SW-CAN No Fallback ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    // Occupy pin 1 with a manually opened channel so pin selection conflicts.
    unsigned long occupyCh = 0;
    TEST_ASSERT_EQ(MockPassThruConnect(deviceID, CAN_PS, 0, 33333, &occupyCh), STATUS_NOERROR, "occupier connects");
    SCONFIG cfg = { J1962_PINS, 0x0100 };
    SCONFIG_LIST cfgList = { 1, &cfg };
    TEST_ASSERT_EQ(MockPassThruIoctl(occupyCh, SET_CONFIG, &cfgList, nullptr), STATUS_NOERROR, "occupier takes pin 1");

    PDU_PIN_DATA swPin[] = { { 1, 0x55 } };
    ComLogicalLink cll(1, 1, deviceID, CLL_CAN, nullptr, false, swPin, 1);
    long ret = cll.Connect();
    TEST_ASSERT(ret != STATUS_NOERROR, "SW-CAN connect fails when pin 1 is in use (no fallback)");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "No fallback channel opened on wrong pins");

    // With AllowSwCanPinFallback=1 the same failure falls back to hardwired CAN.
    Settings::AllowSwCanPinFallback = true;
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "SW-CAN connect falls back when override enabled");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 2, "Fallback channel opened");
    cll.Disconnect();
    Settings::AllowSwCanPinFallback = false;

    MockPassThruDisconnect(occupyCh);
    return !g_testFailed;
}

// Main test runner
int main()
{
    std::cout << "Starting D-PDU Passthru Unit Tests..." << std::endl;
    std::cout.flush();
    
    int passed = 0;
    int failed = 0;
    
    // Simple test to verify test runner works
    auto simpleTest = []() -> bool {
        std::cout << "  Simple test running..." << std::endl;
        std::cout.flush();
        return true;
    };
    
    auto runTest = [&](bool (*testFunc)(), const char* name) {
        std::cout << "\n>>> Running " << name << " <<<" << std::endl;
        std::cout << "  Calling test function..." << std::endl;
        std::cout.flush();
        g_testFailed = false;
        try {
            std::cout << "  About to call testFunc()" << std::endl;
            std::cout.flush();
            bool result = testFunc();
            std::cout << "  testFunc() returned: " << result << std::endl;
            std::cout.flush();
            if (result) {
                passed++;
                std::cout << ">>> " << name << " PASSED <<<" << std::endl;
            } else {
                failed++;
                std::cout << ">>> " << name << " FAILED <<<" << std::endl;
            }
        } catch (const std::exception& e) {
            failed++;
            std::cerr << ">>> " << name << " EXCEPTION: " << e.what() << std::endl;
        } catch (...) {
            failed++;
            std::cerr << ">>> " << name << " UNKNOWN EXCEPTION" << std::endl;
        }
        std::cout.flush();
        std::cerr.flush();
    };
    
    runTest(simpleTest, "Simple Test");
    runTest(TestJ2534PinSelection, "J2534-2 Pin Selection");
    runTest(TestSharedPinChannel, "Shared Pin Channel");
    runTest(TestGmlanSwCan, "GMLAN SW-CAN");
    runTest(TestGmlanBusSwitching, "GMLAN Bus Switching");
    runTest(TestJ1850Vpw, "J1850 VPW");
    runTest(TestUniqueRespIdTable, "UniqueRespIdTable");
    runTest(TestSwCanNoFallback, "SW-CAN No Fallback");
    runTest(TestApiComLogicalLinkLifecycle, "API ComLogicalLink Lifecycle");
    runTest(TestNullControlData, "Null Control Data");
    runTest(TestControlDataDeepCopy, "Control Data Deep Copy");
    runTest(TestISO15765_FirstFrame, "ISO15765 First Frame");
    runTest(TestISO15765_MultiFrame, "ISO15765 Multi-Frame");
    runTest(TestISO14230_Checksum, "ISO14230 Checksum");
    runTest(TestCAN_ComPrimitive, "CAN ComPrimitive");
    runTest(TestExpectedResponse, "Expected Response Matching");
    runTest(TestTxFlags, "TxFlag Handling");
    runTest(TestComParams, "ComParam Get/Set");
    runTest(TestDelayComPrimitive, "Delay ComPrimitive");
    runTest(TestEventQueue, "Event Queue");
    
    std::cout << "\n===================" << std::endl;
    std::cout << "Results: " << passed << " passed, " << failed << " failed" << std::endl;
    std::cout << "===================" << std::endl;
    std::cout.flush();
    
    TeardownMockJ2534();
    
    return failed > 0 ? 1 : 0;
}