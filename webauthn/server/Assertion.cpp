// SPDX-License-Identifier: GPL-2.0-or-later
#include "Assertion.h"
#include <QCborArray>
#include <QCborMap>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>
#include <QtEndian>

namespace KRdp::WebAuthn {
using namespace Qt::StringLiterals;

static QString encode64(const QByteArray &data)
{
    return QString::fromLatin1(data.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

static QByteArray decode64(const QString &text)
{
    const auto bytes = QByteArray::fromBase64(text.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    return encode64(bytes) == text ? bytes : QByteArray();
}

static QByteArray digest(const QByteArray &data)
{
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

std::optional<Assertion> Assertion::parse(const QByteArray &request)
{
    if (request.size() > 32768) return {};
    auto input = QJsonDocument::fromJson(request).object();
    const auto ext = input.value(u"extensions").toObject();
    const auto remote = ext.value(u"remoteDesktopClientOverride").toObject();
    // Require Chromium's verified caller context. Do not infer the origin from the RP ID.
    if (!remote.value(u"sameOriginWithAncestors").toBool() || ext.contains(u"appid") || ext.contains(u"payment")) return {};
    Assertion a;
    a.origin = remote.value(u"origin").toString();
    a.rp = input.value(u"rpId").toString();
    const QUrl origin(a.origin, QUrl::StrictMode);
    const auto host = origin.host(QUrl::EncodeUnicode);
    static const QRegularExpression dns(uR"(\A[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?(?:\.[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?)+\z)"_s);
    if (!origin.isValid() || a.origin != u"https://"_s + host || host.size()>253 ||
        !dns.match(host).hasMatch() || !dns.match(a.rp).hasMatch() ||
        !(host == a.rp || host.endsWith(u"."_s + a.rp))) return {};
    const auto challenge = input.value(u"challenge").toString();
    const auto raw = decode64(challenge);
    if (raw.size()<16 || raw.size()>1024) return {};
    // WebAuthn collected client data has a prescribed member order.
    a.clientData = QByteArrayLiteral("{\"type\":\"webauthn.get\",\"challenge\":\"") + challenge.toLatin1()
        + "\",\"origin\":\"" + a.origin.toLatin1() + "\",\"crossOrigin\":false}";
    if (!input.value(u"allowCredentials").isArray()) return {};
    const auto list = input.value(u"allowCredentials").toArray();
    if (list.size()>32) return {};
    for (const auto &item : list) {
        const auto desc = item.toObject();
        auto id = decode64(desc.value(u"id").toString());
        if (desc.value(u"type").toString()!=u"public-key" || id.isEmpty() || id.size()>1024) return {};
        a.allowed.append(id);
    }
    return a;
}

QByteArray Assertion::encode() const
{
    // MS-RDPEWA command 5, CTAP2 authenticatorGetAssertion. Require both presence and verification.
    QCborMap get;
    get.insert(1, rp);
    get.insert(2, digest(clientData));
    QCborArray ids;
    for (const auto &id : allowed)
        ids.append(QCborMap{{u"id"_s,id}, {u"type"_s,u"public-key"_s}});
    if (!ids.isEmpty()) get.insert(3, ids);
    get.insert(5, QCborMap{{u"up"_s,true},{u"uv"_s,true}});
    const QByteArray payload = QByteArray(1, char(2)) + QCborValue(get).toCbor();
    return QCborValue(QCborMap{{u"command"_s,5}, {u"flags"_s,0x00400000},
        {u"timeout"_s,60000}, {u"request"_s,payload}, {u"rpId"_s,rp}}).toCbor();
}

static QCborMap readMap(const QByteArray &data)
{
    QCborParserError error{};
    const auto v = QCborValue::fromCbor(data, &error);
    if (error.error != QCborError::NoError || error.offset!=data.size() || !v.isMap()) return {};
    return v.toMap();
}

QByteArray Assertion::complete(const QByteArray &reply) const
{
    if (reply.size()<5 || reply.size()>65536 || qFromLittleEndian<quint32>(reply.constData())!=0) return {};
    const auto envelope = readMap(reply.mid(4));
    const auto payload = envelope.value(u"response"_s).toByteArray();
    if (envelope.value(u"status"_s).toInteger(-1)!=0 || payload.size()<2 || payload[0]!=0) return {};
    const auto result = readMap(payload.mid(1));
    const auto credential = result.value(1).toMap();
    auto id = credential.value(u"id"_s).toByteArray();
    if (!result.contains(1) && allowed.size()==1) id=allowed.first();
    else if (credential.value(u"type"_s).toString()!=u"public-key") return {};
    if (id.isEmpty() || id.size()>1024 || (!allowed.isEmpty() && !allowed.contains(id))) return {};
    const auto auth = result.value(2).toByteArray();
    const auto signature = result.value(3).toByteArray();
    const auto user = result.value(4).toMap().value(u"id"_s).toByteArray();
    if (auth.size()<37 || auth.size()>4096 || auth.left(32)!=digest(rp.toUtf8()) ||
        (auth[32] & 5)!=5 || signature.isEmpty() || signature.size()>2048 ||
        user.size()>64 || (allowed.isEmpty() && user.isEmpty())) return {};
    QJsonObject response{{u"clientDataJSON"_s, encode64(clientData)}, {u"authenticatorData"_s,encode64(auth)},
                         {u"signature"_s,encode64(signature)}};
    if (!user.isEmpty()) response.insert(u"userHandle"_s,encode64(user));
    return QJsonDocument(QJsonObject{{u"id"_s,encode64(id)}, {u"rawId"_s,encode64(id)},
        {u"type"_s,u"public-key"_s}, {u"authenticatorAttachment"_s,u"cross-platform"_s},
        {u"response"_s,response}, {u"clientExtensionResults"_s,QJsonObject{}}}).toJson(QJsonDocument::Compact);
}
}
