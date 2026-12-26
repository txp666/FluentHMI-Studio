#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QString>

namespace fhmi::OpcUaPki {

QString defaultPkiDir();

bool ensureClientCertificate(const QString &pkiDir, QByteArray *certDer, QByteArray *keyDer,
                             QString *error = nullptr,
                             const QString &appUri = QStringLiteral("urn:fluenthmi:client"));

QList<QByteArray> loadTrustedCertificates(const QString &pkiDir);

bool saveTrustedCertificate(const QString &pkiDir, const QByteArray &derBytes, QString *error = nullptr);

QString certificateThumbprintSha256(const QByteArray &derBytes);

QString certificateSubjectSummary(const QByteArray &derBytes);

} // namespace fhmi::OpcUaPki
