// SPDX-License-Identifier: GPL-2.0-or-later
#include "Assertion.h"
#include <QCborArray>
#include <QCborMap>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>
#include <cstdlib>

using namespace Qt::StringLiterals;
using KRdp::WebAuthn::Assertion;

static void check(bool passed, const char *description)
{
    if (!passed) { fprintf(stderr, "FAIL %s\n",description); std::exit(1); }
    printf("OK %s\n",description);
}

int main()
{
    const QByteArray request = R"({"challenge":"AAECAwQFBgcICQoLDA0ODw","rpId":"example.org","allowCredentials":[{"type":"public-key","id":"AQID"}],"extensions":{"remoteDesktopClientOverride":{"origin":"https://login.example.org","sameOriginWithAncestors":true}}})";
    auto a=Assertion::parse(request);
    check(bool(a),"valid same-origin HTTPS context");
    for (auto bad : {"http://login.example.org","https://example.org.invalid","https://notexample.org",
                     "https://login.example.org/path","https://evil.org@login.example.org"}) {
        check(!Assertion::parse(QByteArray(request).replace("https://login.example.org",bad)),"foreign or malformed origin");
    }
    check(!Assertion::parse(QByteArray(request).replace("true","false")),"cross-origin frame");
    check(!Assertion::parse(QByteArray(request).replace("AAECAwQFBgcICQoLDA0ODw","AQ")),"short challenge");
    check(!Assertion::parse(QByteArray(request).replace("AQID","invalid=")),"invalid ID");
    check(!Assertion::parse("{}"),"missing browser context");
    const auto rpc=QCborValue::fromCbor(a->encode()).toMap();
    check(rpc.value(u"command"_s).toInteger()==5 && rpc.value(u"request"_s).toByteArray().at(0)==2,"only getAssertion");
    const auto body=QCborValue::fromCbor(rpc.value(u"request"_s).toByteArray().mid(1)).toMap();
    check(body.value(1).toString()==a->rp && body.value(2).toByteArray()==QCryptographicHash::hash(a->clientData,QCryptographicHash::Sha256),"RP and client data binding");
    check(body.value(5).toMap().value(u"uv"_s).toBool() && body.value(5).toMap().value(u"up"_s).toBool(),"requires user verification and presence");
    auto response=[&](int flags,QByteArray id,QByteArray hash) {
        auto auth=hash;
        auth.append(char(flags)).append(4,'\0');
        QCborMap result;
        result.insert(1,QCborMap{{u"id"_s,id},{u"type"_s,u"public-key"_s}});
        result.insert(2,auth);
        result.insert(3,QByteArrayLiteral("synthetic-test-signature"));
        const QByteArray payload=QByteArray(1,'\0')+QCborValue(result).toCbor();
        return QByteArray(4,'\0').append(QCborValue(QCborMap{{u"status"_s,0},{u"response"_s,payload}}).toCbor());
    };
    const auto hash=QCryptographicHash::hash(a->rp.toUtf8(),QCryptographicHash::Sha256);
    const auto id=QByteArray::fromHex("010203");
    auto reply=response(5,id,hash);
    auto valid=QJsonDocument::fromJson(a->complete(reply)).object();
    check(valid.value(u"rawId").toString()==u"AQID","synthetic reply converted");
    check(a->complete(response(1,id,hash)).isEmpty(),"no verification");
    check(a->complete(response(4,id,hash)).isEmpty(),"no presence");
    check(a->complete(response(5,"other",hash)).isEmpty(),"wrong credential");
    check(a->complete(response(5,id,QByteArray(32,'x'))).isEmpty(),"wrong RP hash");
    check(a->complete(reply.chopped(1)).isEmpty() && a->complete(reply+"!").isEmpty(),"malformed message");
    reply[0]=1;
    check(a->complete(reply).isEmpty(),"failure HRESULT");
}
