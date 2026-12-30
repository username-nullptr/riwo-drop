#pragma once
#include <riwo/http/transport/connector.h>
#include <QByteArray>

namespace drop {
std::shared_ptr<riwo::http::transport_connector> pinnedConnector(asio::any_io_executor executor,QByteArray pin);
}
