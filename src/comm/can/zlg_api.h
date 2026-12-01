#pragma once

// The part of ZLG's zlgcan library this program uses, copied from its headers zlgcan.h, canframe.h and typedef.h
// (the Windows x64 "zlgcan二次开发接口函数库" package; the headers carry no version line, the package on
// zlgcan.com is dated 2022.02.24). Device types are those of zlgcan.h; which product is which type follows ZLG's
// manual UM01010101 V3.15 (2021/01/21), table 2.1, and the USBCAN-I-mini manual (V1.02). Channel counts and the
// property names are those of the device property files ZLG ships in kerneldlls/devices_property (usbcan1.xml,
// usbcan2.xml, usbcan-e-u.xml, usbcan-2e-u.xml, usbcan-4e-u.xml, usbcan-8e-u.xml, usbcanfd-100u.xml,
// usbcanfd-200u.xml, usbcanfd-400u.xml, usbcanfd-800u.xml).
//
// The vendor headers and DLLs are not part of this repository; zlgcan.dll is loaded with QLibrary at connect time.

#include "core/zlg_models.h"

#include <QtCore/QtGlobal>

namespace fhmi::zlg {

// typedef.h
using BYTE = quint8;
using UINT = quint32;
using USHORT = quint16;
using UINT64 = quint64;

// zlgcan.h
using DEVICE_HANDLE = void *;
using CHANNEL_HANDLE = void *;
constexpr UINT STATUS_ERR = 0;
constexpr UINT STATUS_OK = 1;
constexpr UINT TYPE_CAN = 0;
constexpr UINT TYPE_CANFD = 1;

constexpr UINT ZCAN_ERROR_CAN_OVERFLOW = 0x0001;
constexpr UINT ZCAN_ERROR_CAN_ERRALARM = 0x0002;
constexpr UINT ZCAN_ERROR_CAN_PASSIVE = 0x0004;
constexpr UINT ZCAN_ERROR_CAN_LOSE = 0x0008;
constexpr UINT ZCAN_ERROR_CAN_BUSERR = 0x0010;
constexpr UINT ZCAN_ERROR_CAN_BUSOFF = 0x0020;

// canframe.h
constexpr UINT CAN_EFF_FLAG = 0x80000000U;
constexpr UINT CAN_RTR_FLAG = 0x40000000U;
constexpr UINT CAN_ERR_FLAG = 0x20000000U;
constexpr UINT CAN_EFF_MASK = 0x1FFFFFFFU;
constexpr BYTE CANFD_BRS = 0x01;

struct can_frame
{
    UINT can_id; // 32 bit MAKE_CAN_ID + EFF/RTR/ERR flags
    BYTE can_dlc; // frame payload length in byte (0 .. CAN_MAX_DLEN)
    BYTE __pad;
    BYTE __res0;
    BYTE __res1;
    BYTE data[8];
};

struct canfd_frame
{
    UINT can_id; // 32 bit MAKE_CAN_ID + EFF/RTR/ERR flags
    BYTE len;    // frame payload length in byte
    BYTE flags;  // additional flags for CAN FD
    BYTE __res0;
    BYTE __res1;
    BYTE data[64];
};

// zlgcan.h declares these before its #pragma pack(push, 1), so they have the compiler's default layout.
struct ZCAN_CHANNEL_INIT_CONFIG
{
    UINT can_type; // TYPE_CAN or TYPE_CANFD
    union
    {
        struct
        {
            UINT acc_code;
            UINT acc_mask;
            UINT reserved;
            BYTE filter;
            BYTE timing0;
            BYTE timing1;
            BYTE mode;
        } can;
        struct
        {
            UINT acc_code;
            UINT acc_mask;
            UINT abit_timing;
            UINT dbit_timing;
            UINT brp;
            BYTE filter;
            BYTE mode;
            USHORT pad;
            UINT reserved;
        } canfd;
    } config;
};

struct ZCAN_CHANNEL_ERR_INFO
{
    UINT error_code;
    BYTE passive_ErrData[3];
    BYTE arLost_ErrData;
};

struct ZCAN_CHANNEL_STATUS
{
    BYTE errInterrupt;
    BYTE regMode;
    BYTE regStatus;
    BYTE regALCapture;
    BYTE regECCapture;
    BYTE regEWLimit;
    BYTE regRECounter;
    BYTE regTECounter;
    UINT Reserved;
};

struct ZCAN_Transmit_Data
{
    can_frame frame;
    UINT transmit_type;
};

struct ZCAN_TransmitFD_Data
{
    canfd_frame frame;
    UINT transmit_type;
};

struct ZCAN_Receive_Data
{
    can_frame frame;
    UINT64 timestamp; // us
};

struct ZCAN_ReceiveFD_Data
{
    canfd_frame frame;
    UINT64 timestamp; // us
};

// The sizes these member lists give with default alignment, so a slip in copying them cannot go unnoticed.
static_assert(sizeof(can_frame) == 16, "zlgcan can_frame");
static_assert(sizeof(canfd_frame) == 72, "zlgcan canfd_frame");
static_assert(sizeof(ZCAN_CHANNEL_INIT_CONFIG) == 32, "zlgcan ZCAN_CHANNEL_INIT_CONFIG");
static_assert(sizeof(ZCAN_Transmit_Data) == 20, "zlgcan ZCAN_Transmit_Data");
static_assert(sizeof(ZCAN_TransmitFD_Data) == 76, "zlgcan ZCAN_TransmitFD_Data");
static_assert(sizeof(ZCAN_Receive_Data) == 24, "zlgcan ZCAN_Receive_Data");
static_assert(sizeof(ZCAN_ReceiveFD_Data) == 80, "zlgcan ZCAN_ReceiveFD_Data");

// zlgcan.h: FUNC_CALL is __stdcall on Windows (meaningless on x64).
#ifdef Q_OS_WIN
#define FHMI_ZLG_CALL __stdcall
#else
#define FHMI_ZLG_CALL
#endif

using ZCAN_OpenDevice_t = DEVICE_HANDLE(FHMI_ZLG_CALL *)(UINT device_type, UINT device_index, UINT reserved);
using ZCAN_CloseDevice_t = UINT(FHMI_ZLG_CALL *)(DEVICE_HANDLE device_handle);
using ZCAN_InitCAN_t = CHANNEL_HANDLE(FHMI_ZLG_CALL *)(DEVICE_HANDLE device_handle, UINT can_index,
                                                       ZCAN_CHANNEL_INIT_CONFIG *pInitConfig);
using ZCAN_StartCAN_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle);
using ZCAN_ResetCAN_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle);
using ZCAN_ReadChannelErrInfo_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle,
                                                        ZCAN_CHANNEL_ERR_INFO *pErrInfo);
using ZCAN_ReadChannelStatus_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle,
                                                       ZCAN_CHANNEL_STATUS *pCANStatus);
using ZCAN_GetReceiveNum_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle, BYTE type);
using ZCAN_Transmit_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle, ZCAN_Transmit_Data *pTransmit, UINT len);
using ZCAN_Receive_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle, ZCAN_Receive_Data *pReceive, UINT len,
                                             int wait_time);
using ZCAN_TransmitFD_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle, ZCAN_TransmitFD_Data *pTransmit,
                                                UINT len);
using ZCAN_ReceiveFD_t = UINT(FHMI_ZLG_CALL *)(CHANNEL_HANDLE channel_handle, ZCAN_ReceiveFD_Data *pReceive, UINT len,
                                               int wait_time);
using ZCAN_SetValue_t = UINT(FHMI_ZLG_CALL *)(DEVICE_HANDLE device_handle, const char *path, const void *value);
} // namespace fhmi::zlg
