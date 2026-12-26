#pragma once
#include <riwo/http/server/tls.h>
#include <QString>

namespace drop {
riwo::http::server_tls_context_ptr sessionCertificate(const QString& address, QByteArray& fingerprint,
                                                      const riwo::http::protocol_policy& protocols);
}
