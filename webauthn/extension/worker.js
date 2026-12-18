// SPDX-License-Identifier: GPL-2.0-or-later
// Explicit, one-use forwarding through Chromium's remote desktop API.
const api = chrome.webAuthenticationProxy
const host = 'org.fedorardp.webauthn'
const denied = {name: 'NotAllowedError', message: 'RDP security key request did not complete.'}
let session = null

function badge(text, title) {
    chrome.action.setBadgeText({text})
    chrome.action.setTitle({title})
}

async function stop(s, reason, response) {
    if (!s || session !== s || s.closing) return
    s.closing = true
    clearTimeout(s.timer)
    s.port?.disconnect()
    try {
        if (s.id !== undefined) {
            const result = response ? {responseJson: JSON.stringify(response)} : {error: denied}
            await api.completeGetRequest({requestId: s.id, ...result})
        }
    } catch {
        reason = 'The browser rejected the security key response.'
    } finally {
        if (s.attached) await api.detach().catch(() => {})
        session = null
        badge(reason ? '!' : '', reason || 'Use the RDP security key for one sign-in')
    }
}

function deadline(s, milliseconds) {
    clearTimeout(s.timer)
    s.timer = setTimeout(() => stop(s, 'RDP security key timed out.'), milliseconds)
}

async function toggle() {
    if (!api) return badge('!', 'This browser does not support webAuthenticationProxy.')
    if (session) return stop(session)
    const s = {}
    session = s
    try {
        badge('…', 'Connecting to the RDP client')
        deadline(s, 5000)
        s.port = chrome.runtime.connectNative(host)
        s.port.onDisconnect.addListener(() => {
            void chrome.runtime.lastError
            stop(s, 'Check the native host, RDP connection and WebAuthn setting.')
        })
        s.port.onMessage.addListener(async message => {
            if (s.closing || s !== session) return
            if (message.ready && !s.attached) {
                try {
                    const error = await api.attach()
                    if (error) return stop(s, 'Another extension is handling WebAuthn.')
                    if (s.closing || s !== session) return api.detach()
                    s.attached = true
                    deadline(s, 85000)
                    if (message.statusSupported) s.port.postMessage({status: 'attached'})
                    badge('ON', 'Ready for one security key sign-in. Click to cancel.')
                } catch {
                    stop(s, 'Browser policy or another extension blocked WebAuthn.')
                }
            } else if (s.id !== undefined && message.type === 'public-key') {
                await stop(s, '', message)
            } else {
                stop(s, 'Invalid RDP security key response.')
            }
        })
    } catch {
        stop(s, 'The native messaging host is unavailable.')
    }
}

// The optional prompt host is registered only in Delinea's visible, temporary
// profile. Normal Edge and background renewals continue to need a user action.
let asked = false
async function offerCompactSignIn() {
    if (!api || asked || session) return
    asked = true
    try {
        const answer = await chrome.runtime.sendNativeMessage(host + '.prompt', {prompt: true})
        if (answer?.approved === true && !session) await toggle()
    } catch {
        // No prompt host in this browser profile.
    }
}
chrome.runtime.onStartup.addListener(offerCompactSignIn)
chrome.runtime.onInstalled.addListener(offerCompactSignIn)

chrome.action.onClicked.addListener(toggle)
chrome.commands.onCommand.addListener(name => {
    if (name === 'toggle-key') return toggle()
})

if (api) {
    api.onGetRequest.addListener(({requestId, requestDetailsJson}) => {
        const s = session
        if (!s?.attached || s.closing || s.id !== undefined) {
            return api.completeGetRequest({requestId, error: denied})
        }
        s.id = requestId
        try {
            const options = JSON.parse(requestDetailsJson)
            if (options.extensions?.remoteDesktopClientOverride?.sameOriginWithAncestors !== true) {
                return stop(s, 'Only same-origin sign-ins are supported.')
            }
            deadline(s, 98000)
            badge('KEY', 'Confirm the website on the notebook, then use the key on your RDP client.')
            s.port.postMessage(options)
        } catch {
            stop(s, 'Unable to submit the WebAuthn request.')
        }
    })
    api.onRequestCanceled.addListener(requestId => {
        if (session && session.id === requestId) {
            delete session.id
            stop(session)
        }
    })
    api.onCreateRequest.addListener(({requestId}) => {
        api.completeCreateRequest({requestId, error: {name: 'NotSupportedError', message: 'Registration is disabled.'}})
    })
    api.onIsUvpaaRequest.addListener(({requestId}) => api.completeIsUvpaaRequest({requestId, isUvpaa: false}))
}
