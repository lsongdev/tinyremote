#!/bin/bash
set -euo pipefail
fail() { echo "tinyremote service: $*" >&2; exit 1; }
usage() { echo 'Usage: macos/service.sh install|plan [--listen IP] [--port PORT] [--token-file FILE] [--binary FILE] | start|stop|status|uninstall'; }
[[ $(uname -s) == Darwin ]] || fail 'macOS only'
role=${1:-help}; [[ $# == 0 || $role == help || $role == --help || $role == -h ]] && { usage; exit 0; }
shift
[[ $EUID != 0 ]] || fail 'run as the desktop user; sudo is requested only for system files'
here=$(cd "$(dirname "$0")" && pwd -P)
uid=$(id -u); arch=$(uname -m); [[ $arch != x86_64 ]] || arch=amd64
base='/Library/Application Support/TinyRemote'
data="$HOME/Library/Application Support/TinyRemote"
logs="$HOME/Library/Logs/TinyRemote"
agent=org.lsong.tinyremote.host; daemon=org.lsong.tinyremote.input
agent_file="$HOME/Library/LaunchAgents/$agent.plist"
daemon_file="/Library/LaunchDaemons/$daemon.plist"
templates="$here/Packaging/launchd"
listen=127.0.0.1; port=7444; token="$data/token"; binary="$here/../build/tinyremoted-darwin-$arch"
while (( $# )); do
    [[ $# -ge 2 ]] || fail 'missing option value'
    case "$1" in
        --listen) listen=$2;; --port) port=$2;; --token-file) token=$2;; --binary) binary=$2;;
        *) fail "unknown option $1";;
    esac
    shift 2
done
[[ $token == /* ]] || token="$PWD/$token"
[[ $port =~ ^[0-9]{1,5}$ ]] && (( 10#$port > 0 && 10#$port <= 65535 )) || fail 'invalid port'
[[ $listen =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]] || fail 'invalid IPv4 address'
IFS=. read -r a b c d <<< "$listen"
for o in "$a" "$b" "$c" "$d"; do [[ $o =~ ^(0|[1-9][0-9]{0,2})$ ]] && (( o <= 255 )) || fail 'invalid IPv4 address'; done
(( a == 127 || a == 10 || (a == 172 && b >= 16 && b <= 31) || (a == 192 && b == 168) || (a == 100 && b >= 64 && b <= 127) || (a == 169 && b == 254) )) || fail 'use loopback or private IPv4'

validate_token() {
    local value LC_ALL=C
    value=$(<"$1")
    # Darwin regex repetition is limited to 255; the optional character allows 256.
    [[ $value =~ ^[[:space:]]*[[:graph:]]{8,255}[[:graph:]]?[[:space:]]*$ ]] || fail 'token must be 8–256 printable ASCII characters (no spaces)'
}
loaded() { /bin/launchctl print "$1" >/dev/null 2>&1; }
stop_jobs() {
    if loaded "gui/$uid/$agent"; then /bin/launchctl bootout "gui/$uid/$agent"; fi
    if [[ -f $daemon_file ]] && /usr/bin/sudo /bin/launchctl print "system/$daemon" >/dev/null 2>&1; then /usr/bin/sudo /bin/launchctl bootout "system/$daemon"; fi
}
render_host() {
    cp "$templates/$agent.plist" "$1"
    # Some macOS plutil versions insert rather than replace array elements.
    # Remove the placeholder before inserting its replacement at the same index.
    plutil -remove ProgramArguments.3 "$1"
    plutil -insert ProgramArguments.3 -string "$listen" "$1"
    plutil -remove ProgramArguments.5 "$1"
    plutil -insert ProgramArguments.5 -string "$port" "$1"
    plutil -remove ProgramArguments.7 "$1"
    plutil -insert ProgramArguments.7 -string "$token" "$1"
    plutil -replace StandardOutPath -string "$logs/host.log" "$1"
    plutil -replace StandardErrorPath -string "$logs/host.log" "$1"
    plutil -lint "$1" >/dev/null
}
# Keep root-executed files in protected, root-owned locations.
root_dir_ok() { [[ -d $1 && ! -L $1 && $(stat -f '%u' "$1") == 0 ]] && (( (8#$(stat -f '%Lp' "$1") & 022) == 0 )); }
case "$role" in
    plan|install)
        temp=$(mktemp -d); trap 'rm -rf "$temp"' EXIT
        render_host "$temp/host.plist"
        [[ $role != plan ]] || { cat "$temp/host.plist" "$templates/$daemon.plist"; exit 0; }
        # Reject an invalid existing token before installing anything.
        if [[ -f $token && ! -L $token && -r $token ]]; then validate_token "$token"; fi
        [[ -x $binary && -f $binary ]] || fail 'build the binary first'
        /usr/bin/codesign --verify --strict "$binary"
        [[ ! -e $agent_file && ! -L $agent_file && ! -e $daemon_file && ! -L $daemon_file ]] || fail 'uninstall existing services first'
        for p in /Library '/Library/Application Support' /Library/LaunchDaemons; do root_dir_ok "$p" || fail "unsafe directory: $p"; done
        [[ ! -L $base && ! -L $base/tinyremoted ]] || fail 'unsafe installation path'
        if [[ -e $base ]]; then root_dir_ok "$base" || fail 'unsafe installation directory'; fi
        umask 077; mkdir -p "$data" "$logs" "$(dirname "$agent_file")"
        if [[ $token == "$data/token" && ! -e $token && ! -L $token ]]; then (set -C; openssl rand -hex 6 > "$token"); fi
        [[ -f $token && ! -L $token && $(stat -f '%u' "$token") == "$uid" ]] && (( (8#$(stat -f '%Lp' "$token") & 077) == 0 )) || fail 'token file must exist and be owner-only'
        validate_token "$token"
        /usr/bin/sudo /usr/bin/install -d -o root -g wheel -m 755 "$base"
        /usr/bin/sudo /usr/bin/install -o root -g wheel -m 755 "$binary" "$base/tinyremoted"
        /usr/bin/codesign --verify --strict "$base/tinyremoted"
        /usr/bin/sudo /usr/bin/install -o root -g wheel -m 644 "$templates/$daemon.plist" "$daemon_file"
        install -m 644 "$temp/host.plist" "$agent_file"
        echo "Installed. Token file: $token. Run $0 start after stopping the foreground Host."
        ;;
    start)
        [[ -f $agent_file && -f $daemon_file ]] || fail 'install both jobs first'
        /usr/bin/sudo /bin/launchctl enable "system/$daemon"
        if ! /usr/bin/sudo /bin/launchctl print "system/$daemon" >/dev/null 2>&1; then /usr/bin/sudo /bin/launchctl bootstrap system "$daemon_file"; fi
        /bin/launchctl enable "gui/$uid/$agent"
        if ! loaded "gui/$uid/$agent"; then /bin/launchctl bootstrap "gui/$uid" "$agent_file"; fi
        ;;
    stop) stop_jobs;;
    status) for job in "gui/$uid/$agent" "system/$daemon"; do if loaded "$job"; then echo "$job: loaded"; else echo "$job: not loaded"; fi; done;;
    uninstall) stop_jobs; rm -f "$agent_file"; if [[ -f $daemon_file ]]; then /usr/bin/sudo /bin/rm -f "$daemon_file" "$base/tinyremoted"; fi;;
    *) usage; exit 2;;
esac
