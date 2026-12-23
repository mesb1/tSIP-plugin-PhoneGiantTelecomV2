/** \file
    \note endpoint size = 64B = const
*/

/*
	Copyright 2009 Tomasz Ostrowski, http://tomeko.net. All rights reserved.

	Redistribution and use in source and binary forms, with or without modification, are
	permitted provided that the following conditions are met:

	   1. Redistributions of source code must retain the above copyright notice, this list of
		  conditions and the following disclaimer.

	   2. Redistributions in binary form must reproduce the above copyright notice, this list
		  of conditions and the following disclaimer in the documentation and/or other materials
		  provided with the distribution.

	THIS SOFTWARE IS PROVIDED 'AS IS' AND ANY EXPRESS OR IMPLIED
	WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND
	FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL COPYRIGHT HOLDER OR
	CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
	CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
	SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON
	ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
	NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF
	ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

#include "HidDevice.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include "HidHeaders.h"
extern "C"
{
#include HID_SDI_HEADER
#include <setupapi.h>
}
#include <dbt.h>

#include <sstream>
#include <iostream>
#include <algorithm>
#include <assert.h>

using namespace nsHidDevice;
using namespace std;

HidDevice::SERROR HidDevice::tabErrorsName[E_ERR_LIMIT] =
{
    { E_ERR_INV_PARAM,                  "Invalid parameter" },
    { E_ERR_NOTFOUND,                   "Device not found" },
    { E_ERR_IO,                         "Error calling I/O function" },
    { E_ERR_TIMEOUT,                    "Timeout" },
    { 0,		                        "No error" }
};

/** \brief Get short error message
*/
std::string HidDevice::GetErrorDesc(int ErrorCode)
{
    int a=0;
    std::stringstream stream;
    //stream << (std::string)"B³¹d ";
    //stream << static_cast<int>(ErrorCode) + ". ";
    while (tabErrorsName[a].nCode > 0)
    {
        if (tabErrorsName[a].nCode == ErrorCode)
        {
            stream << tabErrorsName[a].lpName;
            return stream.str();
        }
        a++;
    }
    return stream.str();
}

void HidDevice::UnicodeToAscii(char *buffer)
{
    unsigned short  *unicode = (unsigned short*)buffer;
    char            *ascii = buffer;
    while (*unicode)
    {
        if (*unicode >= 256)
            *ascii++ = '?';
        else
            *ascii++ = *unicode++;
    }
    *ascii++ = 0;
}

HidDevice::HidDevice():
        handle(INVALID_HANDLE_VALUE),
        readHandle(INVALID_HANDLE_VALUE),
        writeHandle(INVALID_HANDLE_VALUE),
        hEventObject(NULL),
        rawMode(false),
        rawInLen(0),
        rawOutLen(0)
{
    pOverlapped = new OVERLAPPED;
    HidD_GetHidGuid(&hidGuid);
}

HidDevice::~HidDevice()
{
    OVERLAPPED *o = (OVERLAPPED*)pOverlapped;
    delete o;
    Close();
}

void HidDevice::GetHidGuid(GUID *guid)
{
    *guid = hidGuid;
}

/** Converts device path to printable ASCII, non-ASCII / control characters are shown as \\uXXXX */
static std::string PathForLog(const wchar_t *p)
{
    std::string out;
    char buf[8];
    for (; *p; p++) {
        if (*p >= 0x20 && *p < 0x7F) {
            out += static_cast<char>(*p);
        } else {
            sprintf(buf, "\\u%04X", static_cast<unsigned int>(*p));
            out += buf;
        }
    }
    return out;
}

int HidDevice::Open(int VID, int PID, char *vendorName, char *productName, int minInputReportLen)
{
    rawMode = false;
    HDEVINFO                            deviceInfoList;
    SP_DEVICE_INTERFACE_DATA            deviceInfo;
    SP_DEVICE_INTERFACE_DETAIL_DATA_W   *deviceDetails = NULL;
    DWORD                               size;
    int                                 i, openFlag = 0;  /* may be FILE_FLAG_OVERLAPPED */
    int                                 errorCode = E_ERR_NOTFOUND;
    HIDD_ATTRIBUTES                     deviceAttributes;

    char tmp[64];
    diag.clear();
    deviceInfoList = SetupDiGetClassDevs(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_INTERFACEDEVICE);
    if (deviceInfoList == INVALID_HANDLE_VALUE) {
        sprintf(tmp, "SetupDiGetClassDevs failed, error %lu", GetLastError());
        diag += tmp;
        diag += "\n";
    }
    deviceInfo.cbSize = sizeof(deviceInfo);
    for (i=0;;i++)
    {
        if (handle != INVALID_HANDLE_VALUE)
        {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
        }
        if (!SetupDiEnumDeviceInterfaces(deviceInfoList, 0, &hidGuid, i, &deviceInfo)) {
            sprintf(tmp, "%d HID interface(s) enumerated", i);
            diag += tmp;
            diag += "\n";
            break;
        }
        // check actual size to allocate buffer
        SetupDiGetDeviceInterfaceDetailW(deviceInfoList, &deviceInfo, NULL, 0, &size, NULL);
        if (deviceDetails != NULL)
            free(deviceDetails);
        deviceDetails = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)malloc(size);
        // documented value: 6 (DWORD + one WCHAR) for 32-bit, 8 for 64-bit; sizeof() may include padding with some compilers
#ifdef _WIN64
        deviceDetails->cbSize = 8;
#else
        deviceDetails->cbSize = 6;
#endif
        // call using allocated buffer
        SetupDiGetDeviceInterfaceDetailW(deviceInfoList, &deviceInfo, deviceDetails, size, &size, NULL);

        // note: writing/reading may be unsupported
        // wide API: device instance ID may contain non-ASCII characters (e.g. garbage serial number string under Wine),
        // which are lost in ANSI conversion and make CreateFileA fail with ERROR_INVALID_NAME
        handle = CreateFileW(deviceDetails->DevicePath, GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, NULL, OPEN_EXISTING, openFlag, NULL);
        if (handle == INVALID_HANDLE_VALUE)
        {
            diag += PathForLog(deviceDetails->DevicePath);
            sprintf(tmp, ": CreateFile failed, error %lu", GetLastError());
            diag += tmp;
            diag += "\n";
            continue;
        }

        // check VID + PID
        deviceAttributes.Size = sizeof(deviceAttributes);
        deviceAttributes.VendorID = 0;
        deviceAttributes.ProductID = 0;
        BOOL attrOk = HidD_GetAttributes(handle, &deviceAttributes);
        diag += PathForLog(deviceDetails->DevicePath);
        sprintf(tmp, ": VID:PID %04X:%04X%s", deviceAttributes.VendorID, deviceAttributes.ProductID,
            attrOk ? "" : " (HidD_GetAttributes failed)");
        diag += tmp;
        if (deviceAttributes.VendorID != VID || deviceAttributes.ProductID != PID) {
            diag += "\n";
            continue;
        }

        if (minInputReportLen > 0)
        {
            int inLen = 0, outLen = 0, featLen = 0;
            int lenStatus = GetReportLengths(inLen, outLen, featLen);
            sprintf(tmp, ", report lengths in %d out %d feature %d%s\n", inLen, outLen, featLen,
                lenStatus != 0 ? " (HidP_GetCaps failed)" : "");
            diag += tmp;
            if (lenStatus != 0 || inLen < minInputReportLen)
                continue;
        }

        errorCode = E_ERR_NOTFOUND;
        if (vendorName != NULL)
        {
            char buffer[512];
            if (!HidD_GetManufacturerString(handle, buffer, sizeof(buffer)))
            {
                errorCode = E_ERR_IO;
                continue;
            }
            UnicodeToAscii(buffer);
            if (strcmp(vendorName, buffer) != 0)
                continue;
        }
        if (productName != NULL)
        {
            char buffer[512];
            if (!HidD_GetProductString(handle, buffer, sizeof(buffer)))
            {
                errorCode = E_ERR_IO;
                continue;
            }
            UnicodeToAscii(buffer);
            if (strcmp(productName, buffer) != 0)
                continue;
        }
        break;
    }

    if (handle != INVALID_HANDLE_VALUE)
    {
        path = PathForLog(deviceDetails->DevicePath);
        pathW = deviceDetails->DevicePath;
        errorCode = CreateReadWriteHandles(pathW);
    }

    SetupDiDestroyDeviceInfoList(deviceInfoList);
    if (deviceDetails != NULL)
        free(deviceDetails);
    return errorCode;
}

int HidDevice::CreateReadWriteHandles(const std::wstring &path)
{
    writeHandle = CreateFileW (path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE,
        (LPSECURITY_ATTRIBUTES)NULL,
        OPEN_EXISTING,
        0,
        NULL);
    if (writeHandle == INVALID_HANDLE_VALUE)
        return E_ERR_IO;
	readHandle = CreateFileW	(path.c_str(), GENERIC_READ,
		FILE_SHARE_READ|FILE_SHARE_WRITE,
		(LPSECURITY_ATTRIBUTES)NULL,
		OPEN_EXISTING,
		FILE_FLAG_OVERLAPPED,
		NULL);
    if (readHandle == INVALID_HANDLE_VALUE)
        return E_ERR_IO;

	if (hEventObject == 0)
	{
		hEventObject = CreateEvent
			(NULL,  // security
			TRUE,   // manual reset (call ResetEvent)
			TRUE,   // initial state = signaled
			"");    // name
        if (hEventObject == NULL)
            return E_ERR_OTHER;
        ((OVERLAPPED*)pOverlapped)->hEvent = hEventObject;
        ((OVERLAPPED*)pOverlapped)->Offset = 0;
        ((OVERLAPPED*)pOverlapped)->OffsetHigh = 0;
	}
	return 0;
}


int HidDevice::GetReportLengths(int &inputLen, int &outputLen, int &featureLen)
{
    if (rawMode) {
        inputLen = rawInLen;
        outputLen = rawOutLen;
        featureLen = 0;
        return 0;
    }
    PHIDP_PREPARSED_DATA PreparsedData;
    if (HidD_GetPreparsedData(handle, &PreparsedData) == FALSE)
        return E_ERR_IO;
    HIDP_CAPS Capabilities;
    NTSTATUS status = HidP_GetCaps(PreparsedData, &Capabilities);
    HidD_FreePreparsedData(PreparsedData);
    if (status != HIDP_STATUS_SUCCESS)
        return E_ERR_IO;
    inputLen = Capabilities.InputReportByteLength;
    outputLen = Capabilities.OutputReportByteLength;
    featureLen = Capabilities.FeatureReportByteLength;
    return 0;
}

int HidDevice::DumpCapabilities(std::string &dump)
{
    if (rawMode)
        return E_ERR_IO;
    PHIDP_PREPARSED_DATA	PreparsedData;

    // returns a pointer to a buffer containing the information about the device's capabilities.
    if (HidD_GetPreparsedData(handle, &PreparsedData) == FALSE)
        return E_ERR_IO;

    HIDP_CAPS Capabilities;
    if (HidP_GetCaps(PreparsedData, &Capabilities) != HIDP_STATUS_SUCCESS)
        return E_ERR_IO;

    std::stringstream stream;
    stream << "Usage Page: " << hex << Capabilities.UsagePage << endl;
    stream << dec;
    stream << "Input Report Byte Length: " << Capabilities.InputReportByteLength << endl;
    stream << "Output Report Byte Length: " << Capabilities.OutputReportByteLength << endl;
    stream << "Feature Report Byte Length: " << Capabilities.FeatureReportByteLength << endl;
    stream << "Number of Link Collection Nodes: " << Capabilities.NumberLinkCollectionNodes << endl;
    stream << "Number of Input Button Caps: " << Capabilities.NumberInputButtonCaps << endl;
    stream << "Number of InputValue Caps: " << Capabilities.NumberInputValueCaps << endl;
    stream << "Number of InputData Indices: " << Capabilities.NumberInputDataIndices << endl;
    stream << "Number of Output Button Caps: " << Capabilities.NumberOutputButtonCaps << endl;
    stream << "Number of Output Value Caps: " << Capabilities.NumberOutputValueCaps << endl;
    stream << "Number of Output Data Indices: " << Capabilities.NumberOutputDataIndices << endl;
    stream << "Number of Feature Button Caps: " << Capabilities.NumberFeatureButtonCaps << endl;
    stream << "Number of Feature Value Caps: " << Capabilities.NumberFeatureValueCaps << endl;
    stream << "Number of Feature Data Indices: " << Capabilities.NumberFeatureDataIndices << endl;

    dump = stream.str();
    HidD_FreePreparsedData(PreparsedData);
    return 0;
}

void HidDevice::Close(void)
{
    rawMode = false;
    if (handle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    if (writeHandle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(writeHandle);
        writeHandle = INVALID_HANDLE_VALUE;
    }
    if (readHandle != INVALID_HANDLE_VALUE)
    {
        CloseHandle(readHandle);
        readHandle = INVALID_HANDLE_VALUE;
    }
}

int HidDevice::WriteReport(enum E_REPORT_TYPE type, int id, const unsigned char *buffer, int len)
{
    BOOL status = 0;
    DWORD   bytesWritten;
    char sendbuf[65];
    memset(sendbuf, 0, sizeof(sendbuf));
    sendbuf[0] = id;
    assert (len < (int)sizeof(sendbuf));
    memcpy(sendbuf+1, buffer, std::min((int)sizeof(sendbuf)-1, len));

    switch (type)
    {
    case E_REPORT_IN:
        return E_ERR_INV_PARAM;
    case E_REPORT_OUT:
        status = WriteFile(writeHandle, sendbuf, len+1, &bytesWritten, NULL);

        break;
    case E_REPORT_FEATURE:
        status = HidD_SetFeature(handle, sendbuf, sizeof(sendbuf));
        break;
    default:
        return E_ERR_INV_PARAM;
    }
    return status == 0 ? E_ERR_IO : 0;
}

/* ------------------------------------------------------------------------ */

int HidDevice::ReadReport(enum E_REPORT_TYPE type, int id, char *buffer, int *len, int timeout)
{
    BOOL status = 0;
    DWORD bytesRead = 0;
    DWORD result;

    int outBufSize = *len;

    char rcvbuf[65];
    memset(rcvbuf, 0, sizeof(rcvbuf));
    rcvbuf[0] = id;
    assert (*len < (int)sizeof(rcvbuf));
    *len += 1;

    switch (type)
    {
    case E_REPORT_IN:
        if (rawMode) {
            // Unix hidraw read returns report data only, without report ID byte (device does not use numbered reports)
            status = ReadFile(readHandle, rcvbuf + 1, *len - 1, &bytesRead, (LPOVERLAPPED)pOverlapped);
        } else {
            status = ReadFile(readHandle, rcvbuf, *len, &bytesRead, (LPOVERLAPPED)pOverlapped);
        }
        if( !status )
        {
            if( GetLastError() == ERROR_IO_PENDING )
            {
                result = WaitForSingleObject(hEventObject, timeout);
                switch (result)
                {
                case WAIT_OBJECT_0:
                    *len = outBufSize;
                    ResetEvent(hEventObject);
                    memcpy(buffer, rcvbuf+1, *len);
                    return 0;
                case WAIT_TIMEOUT:
                    result = CancelIo(readHandle);
                    ResetEvent(hEventObject);
                    return E_ERR_TIMEOUT;
                default:
                    ResetEvent(hEventObject);
                    return E_ERR_IO;
                }
            } else {
                return E_ERR_IO;
            }
        }
        else
        {
            *len = outBufSize;
            memcpy(buffer, rcvbuf+1, *len);
            return 0;
        }
        break;
    case E_REPORT_OUT:
        return E_ERR_INV_PARAM;
    case E_REPORT_FEATURE:
        // Capabilities.FeatureReportByteLength?
        status = HidD_GetFeature(handle, rcvbuf, *len);
        if (status)
            memcpy(buffer, rcvbuf+1, std::min<int>(*len, outBufSize));
        break;
    default:
        return E_ERR_INV_PARAM;
    }
    return status == 0 ? E_ERR_IO : 0;
}


/* ------------------------------------------------------------------------ */
/* Unix hidraw access under Wine                                              */
/* ------------------------------------------------------------------------ */

static std::wstring WidenAscii(const std::string &s)
{
    return std::wstring(s.begin(), s.end());
}

static std::string IntToStr(int v)
{
    std::stringstream ss;
    ss << v;
    return ss.str();
}

/** Reads whole (small) file, Wine's \\?\unix\ prefix allows to open Unix files, e.g. sysfs entries */
static bool ReadSmallFile(const std::wstring &path, std::string &out)
{
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    char buf[512];
    DWORD n = 0;
    while (out.size() < 8192 && ReadFile(h, buf, sizeof(buf), &n, NULL) && n > 0)
        out.append(buf, n);
    CloseHandle(h);
    return true;
}

/** Finds input / output report lengths in HID report descriptor: Report Count (0x95, n), Report Size (0x75, 8),
    Input (0x81) or Output (0x91). Returned lengths include one byte for report ID. */
static void ParseReportLengths(const std::string &d, int &inLen, int &outLen)
{
    for (size_t i = 0; i + 4 < d.size(); i++) {
        if ((unsigned char)d[i] == 0x95 && (unsigned char)d[i + 2] == 0x75 && (unsigned char)d[i + 3] == 0x08) {
            int count = (unsigned char)d[i + 1];
            if ((unsigned char)d[i + 4] == 0x81)
                inLen = count + 1;
            else if ((unsigned char)d[i + 4] == 0x91)
                outLen = count + 1;
        }
    }
}

int HidDevice::OpenUnixHidraw(int VID, int PID, const std::string &device, int minInputReportLen)
{
    Close();
    rawMode = false;
    diag += "Unix hidraw:\n";

    std::string node;       // e.g. hidraw0
    int inLen = 0, outLen = 0;

    if (!device.empty()) {
        size_t pos = device.find_last_of('/');
        node = (pos == std::string::npos) ? device : device.substr(pos + 1);
        diag += "using configured device " + device + "\n";
        std::string desc;
        if (ReadSmallFile(WidenAscii("\\\\?\\unix\\sys\\class\\hidraw\\" + node + "\\device\\report_descriptor"), desc))
            ParseReportLengths(desc, inLen, outLen);
    } else {
        for (int n = 0; n < 64 && node.empty(); n++) {
            std::string name = "hidraw" + IntToStr(n);
            std::string base = "\\\\?\\unix\\sys\\class\\hidraw\\" + name + "\\device\\";
            std::string uevent;
            if (!ReadSmallFile(WidenAscii(base + "uevent"), uevent))
                continue;
            size_t p = uevent.find("HID_ID=");
            unsigned int bus = 0, vid = 0, pid = 0;
            if (p == std::string::npos || sscanf(uevent.c_str() + p, "HID_ID=%x:%x:%x", &bus, &vid, &pid) != 3) {
                diag += name + ": no HID_ID\n";
                continue;
            }
            std::string line = name + ": VID:PID ";
            char tmp[32];
            sprintf(tmp, "%04X:%04X", vid, pid);
            line += tmp;
            if ((int)vid != VID || (int)pid != PID) {
                diag += line + "\n";
                continue;
            }
            int i = 0, o = 0;
            std::string desc;
            if (ReadSmallFile(WidenAscii(base + "report_descriptor"), desc))
                ParseReportLengths(desc, i, o);
            line += ", report lengths in " + IntToStr(i) + " out " + IntToStr(o) + "\n";
            diag += line;
            // descriptor unreadable (0) = accept; otherwise require expected report size (device may have several interfaces)
            if (i != 0 && i < minInputReportLen)
                continue;
            node = name;
            inLen = i;
            outLen = o;
        }
        if (node.empty()) {
            diag += "no matching hidraw device found\n";
            return E_ERR_NOTFOUND;
        }
    }

    if (inLen == 0)
        inLen = minInputReportLen;
    if (outLen == 0)
        outLen = minInputReportLen;

    std::string unixPath = "/dev/" + node;
    std::wstring pathNt = WidenAscii("\\\\?\\unix\\dev\\" + node);
    int status = CreateReadWriteHandles(pathNt);
    if (status != 0) {
        char tmp[64];
        sprintf(tmp, "opening %s failed, error %lu\n", unixPath.c_str(), GetLastError());
        diag += tmp;
        Close();
        return E_ERR_IO;
    }
    diag += "opened " + unixPath + "\n";
    rawMode = true;
    rawInLen = inLen;
    rawOutLen = outLen;
    path = unixPath;
    pathW = WidenAscii(unixPath);
    return 0;
}
