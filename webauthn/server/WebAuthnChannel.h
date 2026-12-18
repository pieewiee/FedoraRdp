// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "Assertion.h"
#include <QElapsedTimer>
#include <QProcess>
#include <freerdp/channels/wtsvc.h>

namespace KRdp::WebAuthn {
// Accessed exclusively on the FreeRDP peer thread.
class Channel {
public:
    Channel() = default;
    Channel(const Channel &) = delete;
    Channel &operator=(const Channel &) = delete;
    ~Channel() { close(); }
    void open(HANDLE manager);
    void update();
    void close();
    bool active() const { return channel != nullptr; }
private:
    enum class Phase { Opening, Version, Idle, Request, Consent, Reply };
    Phase phase = Phase::Opening;
    HANDLE channel = nullptr;
    int listener = -1;
    int browser = -1;
    bool attempted = false;
    QElapsedTimer clock;
    QElapsedTimer poll;
    QProcess prompt;
    std::optional<Assertion> assertion;
    bool sendRequest(QByteArray packet);
    void finish();
    bool listenLocal();
    void receive(const QByteArray &packet);
};
}
