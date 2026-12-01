#pragma once

#include <QtCore/QString>

namespace fhmi::zlg {

// ZLG zlgcan.h device types and model properties from the device property files.
inline constexpr quint32 ZCAN_USBCAN1 = 3;
inline constexpr quint32 ZCAN_USBCAN2 = 4;
inline constexpr quint32 ZCAN_USBCAN_E_U = 20;
inline constexpr quint32 ZCAN_USBCAN_2E_U = 21;
inline constexpr quint32 ZCAN_USBCAN_4E_U = 31;
inline constexpr quint32 ZCAN_USBCAN_8E_U = 34;
inline constexpr quint32 ZCAN_USBCANFD_200U = 41;
inline constexpr quint32 ZCAN_USBCANFD_100U = 42;
inline constexpr quint32 ZCAN_USBCANFD_MINI = 43;
inline constexpr quint32 ZCAN_USBCANFD_800U = 59;
inline constexpr quint32 ZCAN_USBCANFD_400U = 76;

// How a model is set up. The SJA1000 family (USBCAN-I/II) takes BTR0/BTR1 in the init config (ZLG's Timing0/
// Timing1, UM01010101 2.5.5) and also has a baud_rate property; the E-U family only the property "n/baud_rate";
// the CAN FD family the properties n/canfd_abit_baud_rate and n/canfd_dbit_baud_rate, and n/initenal_resistance
// (ZLG's spelling) for its terminal resistor.
enum class Family
{
    Sja1000,
    EU,
    CanFd,
};

struct Model
{
    const char *name; // the card's zlgModel value
    quint32 deviceType;
    int channels; // 0: not known, any channel index is tried
    Family family;
    bool termination; // has n/initenal_resistance in its property file
};

// USBCAN-E-mini manual UM01010101 V1.04 §1.1: fully compatible with USBCAN-E-U.
inline constexpr Model kModels[] = {
    {"USBCAN-I", ZCAN_USBCAN1, 1, Family::Sja1000, false},
    {"USBCAN-I+", ZCAN_USBCAN1, 1, Family::Sja1000, false},
    {"USBCAN-I-mini", ZCAN_USBCAN1, 1, Family::Sja1000, false},
    {"USBCAN-II", ZCAN_USBCAN2, 2, Family::Sja1000, false},
    {"USBCAN-II+", ZCAN_USBCAN2, 2, Family::Sja1000, false},
    {"USBCAN-E-mini", ZCAN_USBCAN_E_U, 1, Family::EU, false},
    {"USBCAN-E-U", ZCAN_USBCAN_E_U, 1, Family::EU, false},
    {"USBCAN-2E-U", ZCAN_USBCAN_2E_U, 2, Family::EU, false},
    {"USBCAN-4E-U", ZCAN_USBCAN_4E_U, 4, Family::EU, false},
    {"USBCAN-8E-U", ZCAN_USBCAN_8E_U, 8, Family::EU, false},
    // No property file for the mini was found: its channel count and terminal resistor are not known.
    {"USBCANFD-100U-mini", ZCAN_USBCANFD_MINI, 0, Family::CanFd, false},
    {"USBCANFD-100U", ZCAN_USBCANFD_100U, 1, Family::CanFd, true},
    {"USBCANFD-200U", ZCAN_USBCANFD_200U, 2, Family::CanFd, true},
    {"USBCANFD-400U", ZCAN_USBCANFD_400U, 4, Family::CanFd, true},
    {"USBCANFD-800U", ZCAN_USBCANFD_800U, 8, Family::CanFd, true},
};

// The bitrates each family's property file offers (n/baud_rate, n/canfd_abit_baud_rate; n/canfd_dbit_baud_rate).
// The CAN FD family's arbitration rates have a fixed 80 % sample point, its data rates 80 % (75 % at 5M).
inline constexpr quint32 kClassicRates[] = {1000000, 800000, 500000, 250000, 125000, 100000, 50000, 20000, 10000};
inline constexpr quint32 kFdArbitrationRates[] = {1000000, 800000, 500000, 250000, 125000, 100000, 50000};
inline constexpr quint32 kFdDataRates[] = {5000000, 4000000, 2000000, 1000000, 800000, 500000, 250000, 125000, 100000};

inline const Model *findModel(const char *name, qsizetype length)
{
    for (const Model &model : kModels) {
        if (qstrlen(model.name) == size_t(length) && qstrncmp(model.name, name, size_t(length)) == 0) {
            return &model;
        }
    }
    return nullptr;
}

inline const Model *findModel(const QString &name)
{
    const QByteArray latin = name.toLatin1();
    return findModel(latin.constData(), latin.size());
}

} // namespace fhmi::zlg
