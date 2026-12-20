#!/bin/sh
# SPDX-License-Identifier: MIT-0
# scion-apple-check: on-device healthcheck for Apple ID, App Store, AppSync, and CoreFP services.
set -u

ok()   { printf '[OK]   %s\n' "$*"; }
warn() { printf '[WARN] %s\n' "$*"; }
fail() { printf '[FAIL] %s\n' "$*"; rc=1; }

rc=0

# 1. Kernel boot-args (sweetspeed keystore/pclass + compat switches)
bootargs=$(sysctl -n kern.bootargs 2>/dev/null || true)
if [ -n "$bootargs" ]; then
    ok "kern.bootargs readable"
    for arg in ios-auth-compat=0 appstore-compat=0 appsync=0; do
        case " $bootargs " in
        *" $arg "*) warn "boot-arg disables suite: $arg" ;;
        esac
    done
else
    warn "cannot read kern.bootargs"
fi

# 2. Installed compatibility libraries & tools
for p in \
    /usr/lib/libunixnu_ios_auth_compat.dylib \
    /usr/libexec/unixnu-anisetted \
    /usr/lib/libscion_mescal.dylib \
    /usr/lib/libscion_store.dylib \
    /usr/lib/libscion_fairplay.dylib \
    /usr/lib/libscion_mad.dylib \
    /usr/libexec/scion-fairplayd \
    /usr/lib/UniXNUAppSync.dylib \
    /usr/lib/libunixnu-ldid.dylib \
    /usr/libexec/unixnu-appinst \
    /usr/libexec/unixnu-corefp-helper; do
    if [ -f "$p" ]; then
        ok "present: $p"
    else
        warn "missing: $p"
    fi
done

# 3. Live loopback Anisette-v3 daemon (127.0.0.1:6969)
if command -v curl >/dev/null 2>&1; then
    ani=$(curl -fsS --max-time 5 http://127.0.0.1:6969/ 2>/dev/null || true)
    if printf '%s' "$ani" | grep -q "X-Apple-I-MD"; then
        ok "unixnu-anisetted (127.0.0.1:6969) returned live Anisette v3 headers"
    else
        fail "unixnu-anisetted (127.0.0.1:6969) did not return X-Apple-I-MD"
    fi

    # 4. Live loopback sapd Mescal storefront signer (127.0.0.1:8099/sign)
    if [ -x /private/var/db/scion-sapd/sapd-ios ]; then
        sig_len=$(printf 'scion-healthcheck' | curl -fsS --max-time 10 -X POST --data-binary @- http://127.0.0.1:8099/sign 2>/dev/null | wc -c | tr -d ' ')
        if [ "${sig_len:-0}" -gt 0 ]; then
            ok "sapd (127.0.0.1:8099/sign) returned $sig_len-byte Mescal signature"
        else
            fail "sapd (127.0.0.1:8099/sign) did not return a signature (check Wi-Fi and /private/var/db/scion-sapd/sapd.log)"
        fi
    else
        warn "sapd-ios not installed at /private/var/db/scion-sapd/sapd-ios"
    fi
else
    warn "curl not installed; skipping HTTP probes for unixnu-anisetted and sapd"
fi

# 5. CoreFP helper socket
if [ -S /private/var/run/unixnu-corefp-helper.sock ]; then
    ok "unixnu-corefp-helper socket active (/private/var/run/unixnu-corefp-helper.sock)"
else
    warn "unixnu-corefp-helper socket not active"
fi

exit "$rc"
