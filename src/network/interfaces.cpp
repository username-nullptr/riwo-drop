#include "nearby.h"
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QUuid>
#ifdef Q_OS_WIN
#include <iphlpapi.h>
#endif

namespace drop::nearby {
namespace {
InterfaceType interfaceType(const QNetworkInterface& adapter, QString& id)
{
    id = adapter.name();
    // Qt 6.5 has no cellular type. Some modems also present an Ethernet link.
#ifdef Q_OS_WIN
    MIB_IF_ROW2 row{};
    row.InterfaceIndex = adapter.index();
    if (GetIfEntry2(&row)==NO_ERROR) {
        // Windows can reuse an interface index or alias after unplugging an adapter.
        const QUuid guid(row.InterfaceGuid);
        if (!guid.isNull()) id = guid.toString(QUuid::WithoutBraces);
        if (row.Type==IF_TYPE_WWANPP || row.Type==IF_TYPE_WWANPP2 ||
            row.PhysicalMediumType==NdisPhysicalMediumWirelessWan)
            return InterfaceType::Cellular;
    }
#else
    // Match device names only, never user labels or generic PPP connections.
    static const QRegularExpression cellular(
        R"(^(?:wwan\d+|ww[ops]\d+|wwx[0-9a-fA-F]{12}|rmnet(?:_data)?\d+|ccmni\d+|pdp_ip\d+))");
    if (cellular.match(adapter.name()).hasMatch()) return InterfaceType::Cellular;
#endif
    if (adapter.type()==QNetworkInterface::Wifi) return InterfaceType::Wifi;
    return adapter.type()==QNetworkInterface::Ethernet ? InterfaceType::Ethernet : InterfaceType::Unknown;
}
} // namespace

QList<Network> networks()
{
    QList<Network> result;
    for (const auto& iface : QNetworkInterface::allInterfaces()) {
        const auto flags = iface.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) ||
            !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) continue;
        QString id;
        const auto type = interfaceType(iface,id);
        for (const auto& entry : iface.addressEntries()) {
            if (entry.ip().protocol()==QAbstractSocket::IPv4Protocol && !entry.ip().isLoopback()
                && !entry.ip().isNull() && entry.prefixLength()>0)
                result.append(Network{
                    asio::ip::address_v4(entry.ip().toIPv4Address()),
                    asio::ip::address_v4(entry.broadcast().toIPv4Address()),
                    unsigned(entry.prefixLength()),unsigned(iface.index()),
                    flags.testFlag(QNetworkInterface::CanMulticast),type,id,iface.humanReadableName()});
        }
    }
    return result;
}
} // namespace drop::nearby
