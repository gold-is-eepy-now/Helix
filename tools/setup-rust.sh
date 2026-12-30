#!/bin/sh
# Prepare the Rust toolchain so kernel/Makefile can build the Rust part (docs/44-rust.md).
#
# Helix builds `core` itself for a custom no-SSE, no-red-zone target (build-std), which needs the
# standard library SOURCE next to the compiler. Normally `rustup component add rust-src` gives
# that; where static.rust-lang.org is not reachable this script gets the same files from GitHub
# instead (a sparse checkout of library/ at the tag matching your rustc) and links it where cargo
# looks. It changes only the rustup toolchain directory, never this repository.
set -eu
command -v rustc >/dev/null || { echo "setup-rust: rustc not found (install rustup)"; exit 1; }
SYSROOT=$(rustc --print sysroot)
DEST="$SYSROOT/lib/rustlib/src/rust"
if [ -f "$DEST/library/Cargo.toml" ]; then echo "setup-rust: already set up ($DEST)"; exit 0; fi
if rustup component add rust-src 2>/dev/null && [ -f "$DEST/library/Cargo.toml" ]; then
    echo "setup-rust: installed the rust-src component"; exit 0
fi
VER=$(rustc --version | awk '{print $2}')
CLONE="${HELIX_RUST_SRC:-$HOME/.cache/helix-rust-src}"
echo "setup-rust: rust-src component unavailable; fetching library/ for $VER from GitHub into $CLONE"
rm -rf "$CLONE"
git clone --quiet --depth 1 --filter=blob:none --sparse --branch "$VER" https://github.com/rust-lang/rust.git "$CLONE"
git -C "$CLONE" sparse-checkout set library
mkdir -p "$SYSROOT/lib/rustlib/src"
ln -sfn "$CLONE" "$DEST"
[ -f "$DEST/library/Cargo.toml" ] && echo "setup-rust: ok"
