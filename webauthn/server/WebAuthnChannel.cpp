// SPDX-License-Identifier: GPL-2.0-or-later
#include "WebAuthnChannel.h"
#include "krdp_logging.h"
#include <QCborMap>
#include <QtEndian>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>

namespace KRdp::WebAuthn {
using namespace Qt::StringLiterals;

void Channel::open(HANDLE manager)
{
    if (attempted || qgetenv("FEDORARDP_WEBAUTHN")!="1") return;
    attempted = true;
    qCInfo(KRDP) << "WebAuthn: requesting client channel";
    LPSTR buffer = nullptr;
    DWORD size = 0;
    if (!WTSQuerySessionInformationA(manager, WTS_CURRENT_SESSION, WTSSessionId, &buffer, &size)) {
        qCWarning(KRDP) << "WebAuthn: session lookup failed";
        return;
    }
    DWORD session = 0;
    if (size==sizeof(session)) memcpy(&session,buffer,size);
    WTSFreeMemory(buffer);
    if (size!=sizeof(session)) {
        qCWarning(KRDP) << "WebAuthn: invalid session ID size";
        return;
    }
    char name[] = "WebAuthN_Channel";
    channel = WTSVirtualChannelOpenEx(session,name,WTS_CHANNEL_OPTION_DYNAMIC);
    if (!channel) qCWarning(KRDP) << "WebAuthn: could not open the dynamic channel";
    clock.start();
}

bool Channel::sendRequest(QByteArray packet)
{
    ULONG written=0;
    return WTSVirtualChannelWrite(channel,packet.data(),ULONG(packet.size()),&written) && written==ULONG(packet.size());
}

bool Channel::listenLocal()
{
    // Linux abstract sockets have no filesystem ACL. Check the peer UID on BOTH ends.
    listener = socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if (listener<0) return false;
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const QByteArray name = QByteArrayLiteral("org.fedorardp.webauthn.") + QByteArray::number(getuid());
    if (name.size()>=qsizetype(sizeof(addr.sun_path))) return false;
    memcpy(addr.sun_path+1,name.constData(),name.size());
    return bind(listener,reinterpret_cast<sockaddr *>(&addr),socklen_t(offsetof(sockaddr_un,sun_path)+1+name.size()))==0 &&
           listen(listener,1)==0;
}

void Channel::finish()
{
    if (prompt.state()!=QProcess::NotRunning) {
        prompt.kill();
        prompt.waitForFinished(100);
    }
    if (browser>=0) ::close(std::exchange(browser,-1));
    assertion.reset();
    phase = Phase::Idle;
}

void Channel::close()
{
    finish();
    if (listener>=0) ::close(std::exchange(listener,-1));
    if (channel) WTSVirtualChannelClose(std::exchange(channel,nullptr));
}

void Channel::receive(const QByteArray &packet)
{
    if (phase==Phase::Version && packet.size()==8 && qFromLittleEndian<quint32>(packet.constData())==0 &&
        qFromLittleEndian<quint32>(packet.constData()+4)>0) {
        if (!listenLocal()) {
            qCWarning(KRDP) << "WebAuthn: local endpoint unavailable, errno" << errno;
            close();
            return;
        }
        qCInfo(KRDP) << "WebAuthn redirection ready";
        phase=Phase::Idle;
    } else if (phase==Phase::Reply && assertion) {
        auto body = assertion->complete(packet);
        if (!body.isEmpty() && browser>=0) send(browser,body.constData(),body.size(),MSG_NOSIGNAL);
        finish();
    } else {
        qCWarning(KRDP) << "WebAuthn: unexpected channel response";
        close();
    }
}

void Channel::update()
{
    if (!channel || (poll.isValid() && poll.elapsed()<40)) return;
    poll.start();
    if (phase==Phase::Opening) {
        PVOID info=nullptr;
        DWORD size=0;
        if (!WTSVirtualChannelQuery(channel,WTSVirtualChannelReady,&info,&size)) {
            qCWarning(KRDP) << "WebAuthn: client declined or closed the channel";
            close();
            return;
        }
        const bool ready=size==sizeof(BOOL) && *static_cast<BOOL *>(info);
        WTSFreeMemory(info);
        if (!ready) {
            if (clock.elapsed()>15000) {
                qCWarning(KRDP) << "WebAuthn: client channel did not open within 15 seconds";
                close();
            }
            return;
        }
        // Command 8 only negotiates the API version. No key discovery.
        if (!sendRequest(QCborValue(QCborMap{{u"command"_s,8}}).toCbor())) {
            qCWarning(KRDP) << "WebAuthn: failed to request API version";
            close();
            return;
        }
        phase=Phase::Version;
        clock.restart();
    }
    ULONG size=0;
    if (WTSVirtualChannelRead(channel,0,nullptr,0,&size)) {
        if (!size || size>65536) { close(); return; }
        QByteArray packet(size,Qt::Uninitialized);
        ULONG received=0;
        if (!WTSVirtualChannelRead(channel,0,packet.data(),size,&received) || received!=size) { close(); return; }
        receive(packet);
        return;
    }
    if (phase==Phase::Version) {
        if (clock.elapsed()>15000) {
            qCWarning(KRDP) << "WebAuthn: API version negotiation timed out";
            close();
        }
        return;
    }
    if (phase==Phase::Idle) {
        browser=accept4(listener,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC);
        if (browser<0) return;
        ucred peer{};
        socklen_t len=sizeof(peer);
        if (getsockopt(browser,SOL_SOCKET,SO_PEERCRED,&peer,&len)!=0 || peer.uid!=getuid() ||
            send(browser,"ready",5,MSG_NOSIGNAL)!=5) { finish(); return; }
        phase=Phase::Request;
        clock.restart();
    }
    if (phase==Phase::Request) {
        QByteArray packet(32768,Qt::Uninitialized);
        auto n=recv(browser,packet.data(),packet.size(),MSG_TRUNC);
        if (n<0 && errno==EAGAIN && clock.elapsed()<90000) return;
        if (n<=0 || n>packet.size()) { finish(); return; }
        packet.resize(n);
        assertion=Assertion::parse(packet);
        if (!assertion) { finish(); return; }
        prompt.setStandardOutputFile(QProcess::nullDevice());
        prompt.setStandardErrorFile(QProcess::nullDevice());
        prompt.start(u"/usr/bin/kdialog"_s,{u"--title"_s,u"FedoraRdp · WebAuthn"_s,
            u"--warningyesno"_s,u"Use the security key on the connected RDP client to sign in?\n\nWebsite: %1\nRelying party: %2\n\nApprove only a request you just started."_s.arg(assertion->origin,assertion->rp)});
        phase=Phase::Consent;
        clock.restart();
        return;
    }
    // A canceled request must never be reassigned to the next browser call.
    char marker;
    if (browser>=0 && (recv(browser,&marker,1,MSG_PEEK)>=0 || errno!=EAGAIN)) {
        if (phase!=Phase::Reply) { finish(); return; }
        ::close(std::exchange(browser,-1));
    }
    if (phase==Phase::Consent) {
        prompt.waitForFinished(1);
        if (clock.elapsed()>30000 || prompt.error()==QProcess::FailedToStart) { finish(); return; }
        if (prompt.state()!=QProcess::NotRunning) return;
        if (prompt.exitStatus()!=QProcess::NormalExit || prompt.exitCode()!=0) { finish(); return; }
        if (!sendRequest(assertion->encode())) { close(); return; }
        clock.restart();
        phase=Phase::Reply;
    }
    // A late reply cannot be correlated reliably by FreeRDP. Retire this channel on timeout.
    if (phase==Phase::Reply && clock.elapsed()>65000) {
        qCWarning(KRDP) << "WebAuthn: no client response, reconnect to reset the channel";
        close();
    }
}
}
