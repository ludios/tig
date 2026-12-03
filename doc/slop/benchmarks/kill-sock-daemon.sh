#!/bin/sh
# Kill the process(es) listening on unix socket path $1, and remove the
# socket file.  Scoped: never touches daemons on other sockets (e.g. an
# interactive tig session's daemon on the default socket).
set -eu

sock=$1
if [ -z "$sock" ]; then
	echo "usage: $0 SOCKET_PATH" >&2
	exit 2
fi
# Column 5 of `ss -xlp` is the socket's path; compare it whole, because a
# substring match would also take e.g. "$sock.other".
pids=$(ss -xlp 2>/dev/null | SOCK=$sock awk '$5 == ENVIRON["SOCK"]' | grep -o 'pid=[0-9]*' | cut -d= -f2 | sort -u || true)
if [ -n "$pids" ]; then
	kill $pids 2>/dev/null || true
	sleep 0.3
fi
rm -f "$sock"
