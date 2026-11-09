#!/bin/sh
# Runs the verification harness in a throwaway macOS VM (Tart) instead of on this Mac: nothing of the user's audio,
# apps or state is touched, and every run starts from the same image.
#
#   vm.sh image        make the base image "zh-verify" from Cirrus' macOS 15 image (once; again to pick up a newer macOS)
#   vm.sh up           clone zh-verify, boot it silent and headless, install the INSTALLED app and its driver, run zhv doctor
#   vm.sh zhv <args>   run zhv inside the VM; same commands as on the host (start, press, tone, expect, shot, stop …)
#   vm.sh sh <cmd>     run a shell command inside the VM
#   vm.sh down         stop and delete the clone; the evidence stays on the host
#   vm.sh status       images, the running clone, the shared folder
#
# The VM sees $SHARE (on the host) at /Volumes/My Shared Files/zh: the app, zhv, its fixtures, the driver install script,
# and zhv's sessions and evidence (ZHV_HOME), so proofs land on the host as they are written.
set -eu
export PATH=/opt/homebrew/bin:$PATH
REPO=$(cd "$(dirname "$0")/../.." && pwd)
SEED_IMAGE=ghcr.io/cirruslabs/macos-sequoia-base:latest
SEED=zh-seed            # the downloaded Cirrus image, never booted
BASE=zh-verify          # SIP off, permissions granted; never booted after it is built
RUN=zh-verify-run       # the throwaway clone
STATE="$HOME/Library/Caches/ZeroHijackVerify/vm"
SHARE="$STATE/share"
GUEST_SHARE="/Volumes/My Shared Files/zh"
APP="${ZH_APP:-/Applications/Zero Hijack.app}"   # ZH_APP: a build to try without installing it on this Mac

say() { printf '%s\n' "$*"; }
die() { printf 'vm.sh: %s\n' "$*" >&2; exit 1; }
exists() { tart list --quiet 2>/dev/null | grep -qx "$1"; }
running() { tart list 2>/dev/null | awk -v n="$1" '$2 == n && $NF == "running" { f = 1 } END { exit !f }'; }
gexec() { tart exec "$RUN" "$@"; }

# Waits until the guest agent answers (the VM has booted and the admin session is up).
wait_agent() {
    vm=$1; i=0
    until tart exec "$vm" true >/dev/null 2>&1; do
        i=$((i + 1)); [ $i -lt 180 ] || die "$vm did not come up in 3 minutes"
        sleep 1
    done
}

stop_vm() { if running "$1"; then tart stop "$1" >/dev/null 2>&1 || true; fi; }

case "${1:-}" in
image)
    exists "$SEED" || { say "downloading $SEED_IMAGE (about 25 GB)"; tart clone "$SEED_IMAGE" "$SEED"; }
    B="$BASE-build"
    stop_vm "$B"; exists "$B" && tart delete "$B"
    tart clone "$SEED" "$B"

    # Cirrus' image already has what the harness needs: SIP off, auto-login, passwordless sudo, and Accessibility, Screen
    # Recording and event posting granted to tart-guest-agent (the process `tart exec` runs commands under). Check that,
    # and push Sequoia's monthly Screen Recording re-approval far out, so a clone of an old image still captures silently.
    tart run "$B" --no-graphics --no-audio >/dev/null 2>&1 &
    wait_agent "$B"
    tart exec "$B" csrutil status | grep -q disabled || die "SIP is on in $SEED_IMAGE; the permission checks below would fail"
    tart exec "$B" sh -c '
        agent=$(realpath /opt/homebrew/bin/tart-guest-agent)
        for svc in kTCCServiceAccessibility kTCCServiceScreenCapture kTCCServicePostEvent; do
            n=$(sudo sqlite3 "/Library/Application Support/com.apple.TCC/TCC.db" "select count(*) from access where service = '"'"'$svc'"'"' and client = '"'"'$agent'"'"' and auth_value = 2")
            [ "$n" -ge 1 ] || { echo "missing $svc for $agent"; exit 1; }
        done
        defaults write "$HOME/Library/Group Containers/group.com.apple.replayd/ScreenCaptureApprovals" "$agent" -date "3024-01-01 00:00:00 +0000" || true
        sudo pmset -a sleep 0 displaysleep 0 >/dev/null
    ' || die "the image lacks a permission the harness needs"
    tart stop "$B" --timeout 60 >/dev/null

    stop_vm "$BASE"; exists "$BASE" && tart delete "$BASE"
    tart rename "$B" "$BASE"
    say "built $BASE"
    ;;

up)
    exists "$BASE" || die "no $BASE image: run vm.sh image"
    [ -d "$APP" ] || die "no $APP on this Mac: sh Tools/install-app.sh"
    [ -x "$REPO/Tools/verify/zhv" ] || "$REPO/Tools/verify/build.sh"
    stop_vm "$RUN"; exists "$RUN" && tart delete "$RUN"
    mkdir -p "$SHARE/runs"
    rm -rf "$SHARE/app" "$SHARE/tools"; mkdir -p "$SHARE/app" "$SHARE/tools"
    ditto "$APP" "$SHARE/app/Zero Hijack.app"
    cp "$REPO/Tools/verify/zhv" "$REPO/Tools/install-driver.sh" "$SHARE/tools/"
    cp -R "$REPO/Tools/verify/fixtures" "$SHARE/tools/fixtures"
    tart clone "$BASE" "$RUN"
    tart run "$RUN" --no-graphics --no-audio --dir="zh:$SHARE" >/dev/null 2>&1 &
    wait_agent "$RUN"
    i=0; until gexec test -d "$GUEST_SHARE/tools"; do i=$((i + 1)); [ $i -lt 60 ] || die "the shared folder did not mount"; sleep 1; done
    gexec sudo ditto "$GUEST_SHARE/app/Zero Hijack.app" "/Applications/Zero Hijack.app"
    gexec sh "$GUEST_SHARE/tools/install-driver.sh" | tail -1
    "$0" zhv doctor
    ;;

zhv)
    shift
    running "$RUN" || die "no VM running: vm.sh up"
    gexec env ZHV_HOME="$GUEST_SHARE" "$GUEST_SHARE/tools/zhv" "$@"
    ;;

sh)
    shift
    running "$RUN" || die "no VM running: vm.sh up"
    gexec /bin/sh -c "$*"
    ;;

down)
    if running "$RUN"; then "$0" zhv stop >/dev/null 2>&1 || true; fi
    stop_vm "$RUN"
    exists "$RUN" && tart delete "$RUN"
    say "deleted $RUN; evidence in $SHARE/runs"
    ;;

status)
    tart list | awk 'NR == 1 || $2 ~ /^zh-/'
    say "share: $SHARE"
    ;;

*)
    sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
    ;;
esac
