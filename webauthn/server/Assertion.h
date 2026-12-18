// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>

namespace KRdp::WebAuthn {
struct Assertion {
    QString origin;
    QString rp;
    QByteArray clientData;
    QList<QByteArray> allowed;

    static std::optional<Assertion> parse(const QByteArray &request);
    QByteArray encode() const;
    QByteArray complete(const QByteArray &reply) const;
};
}
