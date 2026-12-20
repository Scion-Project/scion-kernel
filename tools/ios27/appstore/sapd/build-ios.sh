#!/bin/sh
# Build the on-device sapd Mescal storefront signer on macOS (Xcode) or Linux (theos), outside both source trees.
# Ported from HakiOS (oosexgang/hakios-xnu-kernel tools/sapd/build-ios.sh, MIT) with macOS Xcode SDK support.
set -eu
src=$(cd "$(dirname "$0")" && pwd)
host_os=$(uname -s)
out=${1:?usage: build-ios.sh NEW-OUTPUT-DIRECTORY}

if [ "$host_os" = Darwin ]; then
    SDK=${SDK:-$(xcrun --sdk iphoneos --show-sdk-path)}
    AR_TOOL=${AR_TOOL:-$(xcrun --sdk iphoneos --find ar)}
    RANLIB_TOOL=${RANLIB_TOOL:-$(xcrun --sdk iphoneos --find ranlib)}
    INT_TOOL=${INT_TOOL:-$(xcrun --sdk iphoneos --find install_name_tool)}
    JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
    test -d "$SDK/System/Library/Frameworks" || { echo 'check Xcode iphoneos SDK' >&2; exit 1; }
else
    : "${SDK:?set SDK to the absolute path of the iPhoneOS SDK}"
    : "${LD64:?set LD64 to the absolute path of the cctools linker}"
    AR_TOOL=${AR_TOOL:-/usr/bin/llvm-ar}
    RANLIB_TOOL=${RANLIB_TOOL:-/usr/bin/llvm-ranlib}
    INT_TOOL=${INT_TOOL:-/usr/bin/llvm-install-name-tool}
    JOBS=${JOBS:-$(nproc)}
    test -d "$SDK/System/Library/Frameworks" && test -x "$LD64" || { echo 'check SDK and LD64' >&2; exit 1; }
fi

cache=${XDG_CACHE_HOME:-$HOME/.cache}
test ! -e "$out" || { echo "$out already exists" >&2; exit 1; }
mkdir -p "$(dirname "$out")"
out=$(cd "$(dirname "$out")" && pwd)/$(basename "$out")
stage=$(mktemp -d "$(dirname "$out")/.sapd.XXXXXX")
work=$(mktemp -d)
trap 'rm -rf "$work" "$stage"' EXIT
cd "$work"

module=github.com/majd/ipatool/v2@v2.7.0
go mod download "$module"
cp -R "$(go env GOMODCACHE)/$module" ipatool
chmod -R u+w ipatool
mkdir ipatool/cmd/sapd
cp "$src/main.go" ipatool/cmd/sapd/
cp "$src/../../apple-services/apple-roots.pem" ipatool/cmd/sapd/apple-roots.pem
mkdir ipatool/cmd/sap-assets
cp "$src/cache.go.in" ipatool/cmd/sap-assets/main.go
# ipatool validates all four files and obtains any missing bundle from Apple's update.
(cd ipatool && XDG_CACHE_HOME="$cache" go run ./cmd/sap-assets)

archive=${UNICORN_TARBALL:-$work/unicorn.tar.gz}
if [ -z "${UNICORN_TARBALL:-}" ]; then
    curl -fL --retry 3 https://github.com/unicorn-engine/unicorn/archive/refs/tags/2.1.4.tar.gz -o "$archive"
fi
if command -v sha256sum >/dev/null 2>&1; then
    echo "ea8863f095a0136388694e5a6063afd9bb7650e30243dd6251af59c5ce5601f4  $archive" | sha256sum -c -
else
    echo "ea8863f095a0136388694e5a6063afd9bb7650e30243dd6251af59c5ce5601f4  $archive" | shasum -a 256 -c -
fi
tar -xzf "$archive"
patch -d unicorn-2.1.4 -p1 < ipatool/tools/patches/unicorn-ios.patch

# Unicorn's configure invokes the compiler directly, without CMake's flags.
export SDK
for cc in clang clang++; do
    if [ "$host_os" = Darwin ]; then
        real_cc=$(xcrun --sdk iphoneos --find "$cc")
        cat > "$cc" <<EOF
#!/bin/sh
exec "$real_cc" -target arm64-apple-ios16.5 -isysroot "\$SDK" -Qunused-arguments "\$@"
EOF
    else
        export LD64
        cat > "$cc" <<EOF
#!/bin/sh
exec /usr/bin/$cc -target arm64-apple-ios16.5 -isysroot "\$SDK" -Qunused-arguments --ld-path="\$LD64" "\$@"
EOF
    fi
    chmod +x "$cc"
done

cmake -S unicorn-2.1.4 -B build -G Ninja -DCMAKE_SYSTEM_NAME=Darwin -DCMAKE_SYSTEM_PROCESSOR=arm64 \
    -DCMAKE_OSX_SYSROOT="$SDK" -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET=16.5 \
    -DCMAKE_C_COMPILER="$work/clang" -DCMAKE_CXX_COMPILER="$work/clang++" \
    -DCMAKE_AR="$AR_TOOL" -DCMAKE_RANLIB="$RANLIB_TOOL" -DCMAKE_INSTALL_NAME_TOOL="$INT_TOOL" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF -DUNICORN_ARCH=x86 -DUNICORN_BUILD_TESTS=OFF -DUNICORN_INSTALL=OFF
cmake --build build --parallel "$JOBS"

cd ipatool
CGO_ENABLED=1 GOOS=ios GOARCH=arm64 CC="$work/clang" \
    CGO_LDFLAGS="-Wl,-force_load,$work/build/libunicorn.a -Wl,-export_dynamic -framework CoreFoundation -framework IOKit" \
    go build -trimpath -ldflags='-s -w' -o "$stage/sapd-ios" ./cmd/sapd

if [ "$host_os" = Darwin ]; then
    codesign --force --sign - --pagesize "${SCION_PAGE_SIZE:-4096}" \
        --identifier org.scion.sapd --entitlements "$src/sapd-ent.plist" "$stage/sapd-ios"
else
    ldid -S"$src/sapd-ent.plist" "$stage/sapd-ios"
fi

mkdir -p "$stage/sap-cache/apple-assets-v2"
if [ "$host_os" = Darwin ]; then
    sap_cache_dir="$HOME/Library/Caches/ipatool/sap/apple-assets-v2"
else
    sap_cache_dir="$cache/ipatool/sap/apple-assets-v2"
fi
for file in CommerceKit CommerceCore CoreFP CoreFP.icxs; do
    cp "$sap_cache_dir/$file" "$stage/sap-cache/apple-assets-v2/"
done
# The stamp 88-appstore.sh compares: this source's main.go, this script and the root CA bundle, in that order.
if command -v sha256sum >/dev/null 2>&1; then
    cat "$src/main.go" "$src/build-ios.sh" "$src/../../apple-services/apple-roots.pem" | sha256sum | awk '{print $1}' > "$stage/.sapd-stamp"
else
    cat "$src/main.go" "$src/build-ios.sh" "$src/../../apple-services/apple-roots.pem" | shasum -a 256 | awk '{print $1}' > "$stage/.sapd-stamp"
fi
mv "$stage" "$out"
echo "SAPD_DIR=$out"
