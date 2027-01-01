#!/usr/bin/env bash
# Build the local GitHub release assets for the current version.
set -euo pipefail

cd "$(dirname "$0")/.."
VERSION=$(sed -n 's/^#define ZEROS_VERSION "\(.*\)"/\1/p' kernel/include/zerox/version.h)
if [ -z "$VERSION" ]; then
    echo "make-release: ZEROS_VERSION not found" >&2
    exit 1
fi
TAG="v$VERSION"
DIST="dist/$TAG"
NOTES="docs/RELEASE_NOTES_${VERSION}.md"

if [ ! -f "$NOTES" ]; then
    echo "make-release: missing $NOTES" >&2
    exit 1
fi

make iso recovery-iso "build/zeros-disk.img" "build/zeros-gpt-disk.img"

rm -rf "$DIST"
mkdir -p "$DIST"
cp build/zeros.iso "$DIST/zeros-$TAG-x86_64.iso"
cp build/zeros-recovery.iso "$DIST/zeros-recovery-$TAG-x86_64.iso"
cp build/zeros-disk.img "$DIST/zeros-disk-$TAG-x86_64.img"
cp build/zeros-gpt-disk.img "$DIST/zeros-gpt-disk-$TAG-x86_64.img"
cp "$NOTES" "$DIST/RELEASE_NOTES.md"
(
    cd "$DIST"
    sha256sum zeros-*.iso zeros-*.img RELEASE_NOTES.md > SHA256SUMS
)

echo "Release assets ready in $DIST:"
ls -lh "$DIST"
echo
cat "$DIST/SHA256SUMS"
echo
echo "Tag: $TAG"
echo "Publish with: git tag -a $TAG -m 'ZerOS $VERSION' && git push origin main --tags"
echo "Then create the GitHub release and attach the files from $DIST."
