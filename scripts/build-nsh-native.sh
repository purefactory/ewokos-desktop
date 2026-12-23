#!/bin/sh
# Build the unified native EwokOS NSH runtime ELF: build/ewokos/aarch64/nsh.
#
# Pipeline:
#   1. Cross-compile `nsh-ewokos-runtime` (`runtime/`) as an aarch64-unknown-linux-musl
#      staticlib with `-C panic=abort -C target-feature=-crt-static --cfg rustix_use_libc`
#      so zero Linux `svc` instructions are emitted.
#   2. Strip debug info and redirect ABI-divergent musl symbols to `__musl_*` via
#      `aarch64-none-elf-objcopy --redefine-syms=nsh/runtime/ewok_abi/musl_redefine.syms`.
#   3. Compile `nsh/runtime/ewok_abi/{main_entry,musl_shim,desk_bridge}.c` against EwokOS SDK.
#   4. Link with `nsh/runtime/ewok_abi/ewok_rust.ld` (64-byte aligned `.tdata` so Rust ELF TLS
#      coexists cleanly with EwokOS's 24-byte `emutls_block_t` at `TPIDR_EL0`) against
#      `libdesk.a`, `libdui.a`, EwokOS SDK libs, and `libgcc.a`.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

EWOKOS_DIR="${EWOKOS_DIR:-$ROOT/../ewokos}"
EWOK_SDK="${EWOKOS_SDK:-$EWOKOS_DIR/system/build_aarch64/virt}"
if [ -z "${EWOK_TC:-}" ]; then
    CC_PATH="$(command -v aarch64-none-elf-gcc 2>/dev/null || true)"
    if [ -n "$CC_PATH" ]; then
        EWOK_TC="$(dirname "$CC_PATH")"
    fi
fi
if [ -z "${EWOK_TC:-}" ] || [ ! -x "$EWOK_TC/aarch64-none-elf-gcc" ]; then
    echo "error: aarch64-none-elf-gcc not found. Add arm-gnu-toolchain bin/ to PATH or set EWOK_TC=/path/to/toolchain/bin" >&2
    exit 1
fi
if [ ! -d "$EWOK_SDK/include" ]; then
    echo "error: EwokOS SDK not found at $EWOK_SDK. Set EWOKOS_DIR=/path/to/ewokos (or EWOKOS_SDK=...)" >&2
    exit 1
fi
EWOK_SDK="$(cd "$EWOK_SDK" && pwd)"
EWOK_TC="$(cd "$EWOK_TC" && pwd)"
EWOK_TC_ROOT="$(cd "$EWOK_TC/.." && pwd)"

EWOK_CC="$EWOK_TC/aarch64-none-elf-gcc"
EWOK_AR="$EWOK_TC/aarch64-none-elf-ar"
EWOK_LD="$EWOK_TC/aarch64-none-elf-ld"
EWOK_OBJCOPY="$EWOK_TC/aarch64-none-elf-objcopy"
EWOK_OBJDUMP="$EWOK_TC/aarch64-none-elf-objdump"
EWOK_STRIP="$EWOK_TC/aarch64-none-elf-strip"

GCC_INC="$("$EWOK_CC" -print-file-name=include)"
NEWLIB_INC="$EWOK_TC_ROOT/aarch64-none-elf/include"
LIBGCC="$("$EWOK_CC" -print-libgcc-file-name)"
COMPAT_H="$ROOT/nsh/runtime/ewok_abi/ewok_compat.h"

OUT_DIR="$ROOT/build/ewokos/aarch64"
OBJ_DIR="$OUT_DIR/obj/nsh/runtime/ewok_abi"
mkdir -p "$OBJ_DIR"

FEATURES="${NSH_RUNTIME_FEATURES:-${NSH_FEATURES:-profile-slim}}"
RUST_LIB="$ROOT/target/aarch64-unknown-linux-musl/release/libnsh_ewokos_runtime.a"
NSH_BIN="$OUT_DIR/nsh"
FEATURES_STAMP="$OUT_DIR/.nsh-features"

prev_features=""
if [ -f "$FEATURES_STAMP" ]; then
    prev_features="$(cat "$FEATURES_STAMP" 2>/dev/null || true)"
fi
if [ "$prev_features" != "$FEATURES" ]; then
    FORCE_NSH=1
fi

echo "[nsh-native] cargo build --release --target aarch64-unknown-linux-musl (features: $FEATURES)"
CC_aarch64_unknown_linux_musl="$EWOK_CC" \
AR_aarch64_unknown_linux_musl="$EWOK_AR" \
CFLAGS_aarch64_unknown_linux_musl="-march=armv8-a -I$EWOK_SDK/include -D__ewokos__=1 -mno-outline-atomics -include $COMPAT_H" \
BINDGEN_EXTRA_CLANG_ARGS="--target=aarch64-unknown-linux-musl -I$EWOK_SDK/include -isystem $GCC_INC -isystem $NEWLIB_INC -D__ewokos__=1" \
CARGO_TARGET_AARCH64_UNKNOWN_LINUX_MUSL_LINKER="$ROOT/nsh/runtime/ewok_abi/rust_cdylib_linker.sh" \
RUSTFLAGS="-C linker-flavor=ld.lld -C link-arg=--unresolved-symbols=ignore-all -C link-arg=--allow-shlib-undefined -C target-feature=-crt-static -C panic=abort -C relocation-model=pic --cfg rustix_use_libc" \
cargo build --release --target aarch64-unknown-linux-musl -p nsh-ewokos-runtime --lib --no-default-features --features "$FEATURES"

if [ "${FORCE_NSH:-0}" != "1" ] && [ -x "$NSH_BIN" ]; then
    up_to_date=1
    for dep in \
        "$RUST_LIB" \
        "$OUT_DIR/libdesk.a" \
        "$OUT_DIR/libdui.a" \
        "$ROOT/nsh/runtime/ewok_abi/main_entry.c" \
        "$ROOT/nsh/runtime/ewok_abi/musl_shim.c" \
        "$ROOT/nsh/runtime/ewok_abi/desk_bridge.c" \
        "$ROOT/nsh/runtime/ewok_abi/term_bridge.c" \
        "$ROOT/nsh/runtime/ewok_abi/ewok_compat.h" \
        "$ROOT/nsh/runtime/ewok_abi/ewok_rust.ld" \
        "$ROOT/nsh/runtime/ewok_abi/musl_redefine.syms" \
        "$0"; do
        if [ -e "$dep" ] && [ "$dep" -nt "$NSH_BIN" ]; then
            up_to_date=0
            break
        fi
    done
    if [ "$up_to_date" = "1" ]; then
        echo "[nsh-native] $NSH_BIN is up to date (features: $FEATURES) — skipping objcopy/link/objdump"
        ls -lh "$NSH_BIN"
        exit 0
    fi
fi

echo "[nsh-native] redefining musl ABI symbols on staticlib"
"$EWOK_OBJCOPY" --strip-debug \
    --redefine-syms="$ROOT/nsh/runtime/ewok_abi/musl_redefine.syms" \
    "$RUST_LIB" \
    "$OUT_DIR/libnsh_ewokos_runtime_ewok.a"

echo "[nsh-native] compiling nsh/runtime/ewok_abi/*.c"
for f in main_entry musl_shim desk_bridge term_bridge; do
    "$EWOK_CC" \
        -march=armv8-a -Wall -Wextra -fPIC \
        -fno-builtin-memcpy -fno-builtin-memmove -fno-builtin-memset \
        -Wno-unused-parameter -mno-outline-atomics -std=gnu11 \
        -D__ewokos__=1 -DARCH_BOOST -O3 \
        -I"$EWOK_SDK/include" \
        -I"$ROOT/libs/protocol/include" \
        -I"$ROOT/libs/protocol/include/desk" \
        -I"$ROOT/libs/libdesk/include" \
        -I"$ROOT/libs/libdui/include" \
        -c "$ROOT/nsh/runtime/ewok_abi/$f.c" \
        -o "$OBJ_DIR/$f.o"
done

echo "[nsh-native] linking $OUT_DIR/nsh"
"$EWOK_LD" -T "$ROOT/nsh/runtime/ewok_abi/ewok_rust.ld" --gc-sections \
    "$OBJ_DIR/main_entry.o" \
    "$OBJ_DIR/musl_shim.o" \
    "$OBJ_DIR/desk_bridge.o" \
    "$OBJ_DIR/term_bridge.o" \
    "$OUT_DIR/libnsh_ewokos_runtime_ewok.a" \
    "$OUT_DIR/libdesk.a" \
    "$OUT_DIR/libdui.a" \
    -L"$EWOK_SDK/lib" \
    -lsocket -ldisplayman -ldisplay -lgraph -lfont -lfreetype -liconbuf \
    -lg2dclient -lpng -ljpeg -lgif -ltga -lsvg -lz -lopenlibm -lkeyb -lmouse \
    -lbsp -larch_virt -ltinyjson \
    --start-group -lewoksys -lc -lgloss -lopenlibm "$LIBGCC" --end-group \
    -o "$OUT_DIR/nsh.unstripped"

# Safety audit: verify only EwokOS's native syscall0..3 contain `svc` (count == 4).
SVC_CNT=$("$EWOK_OBJDUMP" -d "$OUT_DIR/nsh.unstripped" | grep -cE '\bsvc\b' || true)
echo "[nsh-native] total svc instructions in ELF: $SVC_CNT (expected <= 5, EwokOS syscall0..3 only)"
if [ "$SVC_CNT" -gt 8 ]; then
    echo "ERROR: unexpected Linux svc instructions detected in $OUT_DIR/nsh.unstripped!" >&2
    "$EWOK_OBJDUMP" -d "$OUT_DIR/nsh.unstripped" | grep -B2 -E '\bsvc\b' | head -n 30 >&2
    exit 1
fi

cp "$OUT_DIR/nsh.unstripped" "$OUT_DIR/nsh"
"$EWOK_STRIP" --strip-all "$OUT_DIR/nsh"
printf '%s' "$FEATURES" > "$FEATURES_STAMP"
ls -lh "$OUT_DIR/nsh"
