# FedoraRdp

A per-user build of KDE KRdp for a Fedora Plasma Wayland notebook. The service listens on loopback and uses an SSH tunnel. The patch set adds a file clipboard, audio, microphone support, display handoff and an experimental WebAuthn sign-in path for Edge.

## Copy files between Dolphin and Remmina

Leave clipboard synchronization enabled in the Remmina RDP profile. Drive redirection is unnecessary. Connect through the SSH tunnel.

- **Client to notebook** is on by default. Select files or folders in the local Dolphin window, press **Ctrl+C**, then focus Remmina and press **Ctrl+V** in the remote destination folder.
- **Notebook to client** is optional. Enable both directions on the notebook with the drop-in below. Copy in Dolphin inside the RDP session, switch to the client's Dolphin window and paste there.

Run these commands from the checkout after installing the build. Restarting the service disconnects RDP.

```sh
mkdir -p ~/.config/systemd/user/fedorardp.service.d
install -m 600 clipboard/bidirectional.conf ~/.config/systemd/user/fedorardp.service.d/clipboard.conf
systemctl --user daemon-reload
systemctl --user restart fedorardp.service
```

The `FEDORARDP_CLIPBOARD_FILES` setting accepts `both`, `1` (client to notebook only) or `0` (text only). The launcher disables file transfer on non-loopback listeners. Text works in both directions. Check negotiation after reconnecting with `journalctl --user -u fedorardp -b -g 'file clipboard ready' -n 2`.

### What the other computer can read

Both ends use [FreeRDP's FUSE clipboard](https://github.com/FreeRDP/FreeRDP/blob/3.33.1/client/common/client_cliprdr_file.c). The destination gets temporary local URLs. Applications, including previewers, can read the selection before you paste. Use this only with a trusted peer. Keep the connection and clipboard selection unchanged until the copy finishes. Replacing the clipboard or disconnecting retires the offer. Copying never deletes the originals.

Sending from the notebook requires a KDE file selection with local URLs. Plain text, browser links, special files, symlinks and FUSE mounts are excluded. The server sends relative names and checks file identity, size and modification time when serving data. A selection can contain up to 16,384 entries including subfolders. Relative names are limited to 259 UTF-16 code units by the file descriptor format.

The notebook needs FreeRDP 3.32 or newer with FUSE support and access to `/dev/fuse`. The client must support streamed files and clipboard locking. Tested with [Remmina 1.4.44](https://gitlab.com/Remmina/Remmina/-/blob/v1.4.44/plugins/rdp/rdp_cliprdr.c) on Plasma Wayland.

### Clipboard stops after a large copy on Fedora 45

The Fedora build `freerdp-3.34.2-1.fc45` can stop the clipboard channel in both directions while the desktop keeps working. Look for `totalLength 1600 changed to ... midway, discarding` followed by `CheckEventHandle failed with error 13!` in the server journal. FreeRDP incorrectly compared the length of the last chunk to the first. [Upstream corrected this in 3.35.0](https://github.com/FreeRDP/FreeRDP/commit/ad1dbac0a175c85d9158c8322167ce84369500e2).

Prefer a fixed Fedora package when available. For the affected build, run the following on the notebook after installing KRdp. The restart disconnects the current RDP session.

```sh
./clipboard/install-freerdp-fix.sh
systemctl --user restart fedorardp.service
journalctl --user -u fedorardp -b -g 'Using the FedoraRdp clipboard fix' -n 1
```

The script checks the Fedora source RPM and upstream patch, rebuilds just the core library with Podman, and tests it against the host. It leaves system packages untouched. The launcher uses the private copy only for the matching Fedora package. After a package update, restart FedoraRdp to use the system library again. To roll back manually, move `~/.local/opt/fedorardp-fixes/freerdp-3.34.2-1.fc45` out of the fixes directory and restart the service.

## Try a security key

Use this with a trusted notebook and a trusted RDP client. The key stays plugged into the Linux computer running Remmina. The RDP connection must already be authenticated. This feature cannot sign you into RDP itself.

1. On the client, use Remmina 1.4.44 or later built with FreeRDP 3.25 or later and the RDPEWA channel. Enable **Share WebAuthn (FIDO2) credentials** in the RDP profile. Connect again after changing the setting.
2. On the notebook, install the build, register the native host and enable WebAuthn as described below. In Edge, open `edge://extensions`, enable developer mode if permitted, select **Load unpacked** and choose the checkout's `webauthn/extension` directory. Pin **FedoraRdp Security Key**. Extension ID `ajepakcdbodeiifllpdonlmgoljkphjh`.
3. Open an HTTPS site where you already registered the key. Press **Ctrl+Shift+8** in the focused Edge window or click the extension once **before** starting the security-key sign-in. Wait for **ON** or the desktop notification **RDP security key ready**. This arms one request for up to 85 seconds. Pressing the shortcut or clicking again cancels it. After updating the unpacked extension, reload it in `edge://extensions` and check for shortcut conflicts in `edge://extensions/shortcuts`.
4. Choose the security key on the site. Review the exact website and relying party in the notebook's KDE confirmation dialog. Only approve a sign-in you just initiated. Enter the key PIN in the client's own prompt if required, then touch the key. The extension detaches when the operation finishes.

An exclamation mark means the request failed. Hover over the extension for details. Verify that the new connection negotiated the channel with `journalctl --user -u fedorardp -b --grep='WebAuthn redirection ready'`. When the channel is absent, ordinary RDP should still work.

**Scope** — Existing-key authentication only. The implementation requests user presence and verification and rejects responses missing either flag. It supports ordinary HTTPS origins on the default port and same-origin frames. It does not enroll keys, enumerate credentials, expose a USB device, handle cross-origin sign-in frames or implement advanced WebAuthn extensions. Desktop applications can use it through a supported browser profile with the extension loaded. A successful channel negotiation does not prove a real key works with any particular identity provider.

## Delinea sign-in without a shortcut

Delinea's compact Edge window can register the optional startup helper in its temporary profile. When the RDP WebAuthn channel is available, choose **Use RDP key** before starting sign-in. Choosing **Continue without** or letting the dialog expire leaves forwarding off. If a QR code is already open, cancel that request before trying again.

To prepare one request automatically in this window, set a per-user preference on the notebook.

```sh
config="${XDG_CONFIG_HOME:-$HOME/.config}/fedorardp"
mkdir -p "$config"
printf '%s\n' prefer-rdp > "$config/delinea-key"
```

Set the file to `ask` to restore the prompt or `off` to disable startup activation. The preference only affects visible Delinea sign-ins while the per-user channel is listening. Ordinary Edge keeps its toolbar action and keyboard shortcut. The website confirmation, PIN and key touch still apply. The 85-second readiness window begins when Edge attaches the extension.

## Build and install

Use Fedora KDE or a Fedora-based immutable desktop with Podman, Git, KDialog, Python 3, OpenSSL and an existing working KRdp setup. This build targets the Qt minor version of the machine running the build. The default service expects this checkout under `~/bitrusted/FedoraRdp`. Adjust the unit paths if using another directory.

```sh
./build.sh
mkdir -p ~/.config/systemd/user
ln -s "$PWD/fedorardp.service" ~/.config/systemd/user/fedorardp.service
systemctl --user daemon-reload
```

The build pins the KDE revision in `UPSTREAM`, applies the ordered patches, copies in the clipboard and WebAuthn sources, runs their tests, verifies the dynamic loader and swaps in the new directory. It preserves any previous build in a dated backup. Use `STAGE_ONLY=1 ./build.sh` for a build without installation.

The supplied user unit expects the owner's encrypted systemd credential at `~/.local/share/krdpserver/rdp-password.cred` and an existing KRdp user. Provision it with your normal credential-management process. Keep certificates, credentials, personal profiles and local login automation out of Git. The default exclusive configuration can unlock the user's existing Plasma session following RDP authentication. Use only a trusted client and keep the listener on loopback. Review the shared-mode fallback in `start.sh` before deployment.

```sh
# Optional WebAuthn support for Edge Stable
python3 webauthn/register.py
mkdir -p ~/.config/systemd/user/fedorardp.service.d
install -m 600 webauthn/enable.conf ~/.config/systemd/user/fedorardp.service.d/webauthn.conf
systemctl --user daemon-reload
systemctl --user enable fedorardp.service
# Run from a local console or separate SSH connection after RDP disconnects.
systemctl --user restart fedorardp.service
```

Copy `notebook.remmina.example` to a local profile. Replace the example tunnel endpoint, fill in user names and verify the host and server identities. Personal settings stay outside the repository. For rollback, disable the WebAuthn drop-in, remove the extension and its user-specific native messaging manifest, then reload the user manager and restart the service when disconnected. Restore the previous installation directory if needed.

## Sound through Guacamole

Patch 910 sends PCM audio in the older Wave format to clients that announce an audio channel version below 8. Apache Guacamole is one of them. Newer clients keep using Wave2 with AAC, Opus or PCM.

In the Guacamole connection, leave **Support audio in console** (`console-audio`) and **Disable audio** (`disable-audio`) off. The first one asks the server to play sound on its own speakers, so nothing is redirected. Reconnect after changing the settings.

Check the negotiation with `journalctl --user -u fedorardp -b -g 'Audio:' -n 20`. It should report `using PCM Wave PDUs` and `negotiated PCM`. While connected, the default output is the **Remote Desktop** sink. An application pinned to another output stays there until you move it.

Guacamole cannot use the SSH tunnel by itself. Listening on a LAN address with `RDP_ADDRESS` exposes the login to that network, so restrict the port to the Guacamole host with a firewall rule.

## Files and long text through Guacamole

Guacamole's clipboard only carries text. For files, use its shared drive. `guacd` offers the drive to the browser itself, so this works although KRdp has no drive redirection:

1. In the Guacamole connection, turn on **Enable drive** (`enable-drive`) and set a **Drive name** (`drive-name`) and a **Drive path** (`drive-path`). The path is a directory that `guacd` can write to. With Docker, mount a host directory there.
2. Mount the same directory on the Fedora computer, for example with SSHFS or Samba. The drive does not appear in the desktop session by itself.
3. Reconnect. Drop files on the Guacamole window to upload them, or press Ctrl+Alt+Shift and open the shared drive to upload and download.

Everyone who can open a connection with this drive path can read its files. Folders created from the Fedora side may not be writable for `guacd`.

Pasting a long text (about 800 characters or more) can stop the clipboard in both directions until you reconnect. That is the Fedora 45 problem described in [Clipboard stops after a large copy on Fedora 45](#clipboard-stops-after-a-large-copy-on-fedora-45), and the same fix applies.

## Virtual displays on Fedora KDE and Aurora

Patch 909 sizes the virtual monitor from the authenticated RDP client's initial desktop request. This avoids starting at 1024 × 768 on systems where the first stream keeps its original size. The width is rounded down to a multiple of 16 and the height to an even value, matching patch 901. Missing or out-of-range dimensions fall back to 1024 × 768. Explicit monitor selections and the existing display-manager handoff are unchanged.

To check the initial size, connect with a specific desktop resolution, run `kscreen-doctor -o` in the remote session, then disconnect and reconnect with a different size. For example, 1920 × 1080 should stay unchanged and 3396 × 1321 should give 3392 × 1320. Check the physical sign-in screen and the session lock after disconnect. Dynamic resizing still depends on the client and the capture stack.

If the remote window stays blank, check `journalctl --user -u fedorardp.service -b` for `No encoder could be created`. A system with only the Fedora `noopenh264` placeholder needs a working encoder for H.264. If systemd reports `243/CREDENTIALS` after an OS replacement, re-provision the encrypted user credential on the current system before testing the display.

## Verification

- The Fedora 45 workaround runs `clipboard/tests/fragments.cpp` with synthetic WTS channel reads. It covers short final chunks, file lists, a 64 KiB response and subsequent messages on the same connection.
- `clipboard/tests/run.sh` checks format selection, stale replies, file paths, range reads and revoked offers during the build. With a C++20 compiler, Qt 6 Core and FreeRDP development headers installed, run `clipboard/tests/run.sh --fuse` on a host with FUSE to test a binary read, URI encoding and selection cleanup. Both modes use synthetic data and leave the desktop clipboard alone.
- `webauthn/tests/run.sh` needs a compiler and Qt 6 Core headers. It runs in the build container and uses synthetic fixtures.
- `python3 webauthn/tests/native.py` checks the extension ID and rejects an unrecognized native caller.
- `webauthn/tests/channel.sh` exercises the installed build with a disposable loopback account and SDL FreeRDP. It checks API-version negotiation and rejection of an invalid request without touching a key. Run while disconnected from RDP.
- `./test.sh` checks graphics delivery on a separate loopback port. Run on an unlocked desktop when displaying the desktop locally is appropriate.

## Implementation and trust boundary

The Chromium [Web Authentication Proxy API](https://developer.chrome.com/docs/extensions/reference/api/webAuthenticationProxy) provides the browser-validated caller context. The extension requests only that API and native messaging. The [Edge native messaging host](https://learn.microsoft.com/en-us/microsoft-edge/extensions/developer-guide/native-messaging) uses a per-user Linux socket. Both endpoints check the peer UID and the host checks the installed server executable. Processes running as the same desktop user are part of the trust boundary. The server requires interactive approval before forwarding a sign-in and only accepts a response for the outstanding operation. A timeout retires the channel until reconnection. Browser cancellation discards the response. A client PIN prompt may still need dismissal.

The wire format targets FreeRDP's [RDPEWA client](https://github.com/FreeRDP/FreeRDP/tree/3.34.1/channels/rdpewa/client) and the [Microsoft channel specification](https://learn.microsoft.com/en-us/openspecs/windows_protocols/ms-rdpewa/68f2df2e-7c40-4a93-9bb0-517e4283a991). Requests and replies are handled in memory. Keep FreeRDP trace logging off during real sign-ins.

## Patch provenance

The base project is [KDE KRdp](https://invent.kde.org/plasma/krdp). The patches incorporate work from KDE merge requests [239](https://invent.kde.org/plasma/krdp/-/merge_requests/239), [305](https://invent.kde.org/plasma/krdp/-/merge_requests/305) and [311](https://invent.kde.org/plasma/krdp/-/merge_requests/311). Patch 313 is included upstream. Local patches cover GDM handoff, video alignment, standby inhibition, first login, audio continuity, WebAuthn, the file clipboard, initial monitor sizing and audio for older clients. Upstream files retain their copyright and license notices. See the SPDX identifiers and license texts in `LICENSES/`.
