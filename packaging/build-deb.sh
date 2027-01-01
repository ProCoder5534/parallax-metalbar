#!/bin/sh
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="1.0.0"
PKG_NAME="parallax-metalbar"
ARCH="amd64"
STAGE="$ROOT/dist/${PKG_NAME}_${VERSION}_${ARCH}"
OUT_DEB="$ROOT/dist/${PKG_NAME}_${VERSION}_${ARCH}.deb"

cd "$ROOT"
make -j"$(nproc)"

rm -rf "$STAGE" "$OUT_DEB"
mkdir -p \
    "$STAGE/DEBIAN" \
    "$STAGE/usr/bin" \
    "$STAGE/usr/lib/systemd/user" \
    "$STAGE/usr/share/doc/${PKG_NAME}" \
    "$STAGE/usr/share/pixmaps"

# Install stripped release executable
install -Dm755 "$ROOT/metalbar" "$STAGE/usr/bin/metalbar"
strip --strip-unneeded "$STAGE/usr/bin/metalbar"

# Install safe X11/i3 session wrapper
install -Dm755 "$ROOT/packaging/metalbar-launch" "$STAGE/usr/bin/metalbar-launch"

# Install systemd --user unit
install -Dm644 "$ROOT/packaging/metalbar.service" "$STAGE/usr/lib/systemd/user/metalbar.service"

# Install docs & Parallax logo asset
install -Dm644 "$ROOT/README.md" "$STAGE/usr/share/doc/${PKG_NAME}/README.md"
if [ -f "$ROOT/assets/parallax_linux_logo.jpg" ]; then
    install -Dm644 "$ROOT/assets/parallax_linux_logo.jpg" "$STAGE/usr/share/pixmaps/parallax-logo.jpg"
fi

# Control metadata
install -Dm644 "$ROOT/packaging/control" "$STAGE/DEBIAN/control"

# Post-install reminder (does not force-enable globally without user choice)
cat > "$STAGE/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = "configure" ]; then
    echo "parallax-metalbar installed."
    echo "Enable for your user with:  systemctl --user enable --now metalbar.service"
fi
EOF
chmod 755 "$STAGE/DEBIAN/postinst"

# Build package (root-owned paths inside archive)
dpkg-deb --root-owner-group --build "$STAGE" "$OUT_DEB"
rm -rf "$STAGE"
ls -lh "$OUT_DEB"
echo "Package ready: $OUT_DEB"
