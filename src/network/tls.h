#pragma once
#include <riwo/http/server/tls.h>
#include <QString>

class QSslConfiguration;

namespace drop {
riwo::http::server_tls_context_ptr sessionCertificate(const QString& address, QByteArray& fingerprint,
                                                      const riwo::http::protocol_policy& protocols,
                                                      std::shared_ptr<const QSslConfiguration>* receiver = nullptr);
}
