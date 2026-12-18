#!/bin/sh
# Lock the inactive session if the server exits while the remote display is active.
id=$(loginctl show-user "$USER" -P Display)
[ "$(loginctl show-session "$id" -P Active)" = yes ] || loginctl lock-session "$id"
