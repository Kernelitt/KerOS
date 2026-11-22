#!/usr/bin/env bash
set -u
FAILED=0
ok(){  printf '  \033[32mOK\033[0m   %s\n' "$1"; }
bad(){ printf '  \033[31mFAIL\033[0m %s\n' "$1"; FAILED=1; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT

echo "== versions =="
fasm 2>&1 | head -1
clang --version | head -1
ld.lld --version 2>/dev/null | head -1 || echo "ld.lld: NOT FOUND"
qemu-system-i386 --version 2>/dev/null | head -1 || echo "qemu-system-i386: NOT FOUND"
echo

# --- 1. FASM: загрузочный сектор, который реально что-то делает ---
cat > "$T/t.asm" <<'EOF'
format binary
use16
org 0x7C00
start:
    mov dx, 0x402
    mov al, 'Q'
    out dx, al
.h: cli
    hlt
    jmp .h
rb 510-($-start)
dw 0xAA55
EOF
fasm "$T/t.asm" "$T/t.bin" >/dev/null 2>&1
if [ "$(stat -c%s "$T/t.bin" 2>/dev/null)" = 512 ]; then ok "fasm -> 512 байт"; else bad "fasm binary"; fi
[ "$(tail -c2 "$T/t.bin" | xxd -p)" = "55aa" ] && ok "сигнатура 0x55AA" || bad "сигнатура"

# --- 2. FASM: ELF32-объект (нужен для entry.asm) ---
cat > "$T/e.asm" <<'EOF'
format ELF
section '.text' executable
public _start
_start:
    mov eax, 1
    ret
EOF
fasm "$T/e.asm" "$T/e.o" >/dev/null 2>&1
readelf -h "$T/e.o" 2>/dev/null | grep -q ELF32 && ok "fasm -> ELF32" || bad "fasm ELF"

# --- 3. clang: кросс-компиляция в i686 ---
echo 'int f(int a){return a*2+1;}' > "$T/c.c"
clang --target=i686-elf -march=i686 -ffreestanding -fno-pic -fno-pie \
      -c "$T/c.c" -o "$T/c.o" 2>"$T/c.err"
readelf -h "$T/c.o" 2>/dev/null | grep -q 'Intel 80386' && ok "clang -> i386" || { bad "clang target"; cat "$T/c.err"; }

# --- 4. lld: линковка + higher-half AT() + objcopy ---
cat > "$T/l.ld" <<'EOF'
ENTRY(_start)
SECTIONS { . = 0xC0100000;
  .text : AT(ADDR(.text) - 0xC0000000) { *(.text) } }
EOF
ld.lld -m elf_i386 -nostdlib -T "$T/l.ld" -o "$T/k.elf" "$T/e.o" "$T/c.o" 2>"$T/l.err"
if [ -f "$T/k.elf" ]; then
  ok "ld.ltd link"
  objcopy -O binary "$T/k.elf" "$T/k.bin" && ok "objcopy -> flat binary"
else bad "lld link"; cat "$T/l.err"; fi

# --- 5. QEMU: реально грузит сектор и debugcon работает ---
truncate -s 1M "$T/t.bin"
timeout 5 qemu-system-i386 -drive file="$T/t.bin",format=raw \
        -display none -serial null -no-reboot -no-shutdown \
        -debugcon file:"$T/dbg.log" -global isa-debugcon.iobase=0x402 \
        >/dev/null 2>&1
grep -q Q "$T/dbg.log" 2>/dev/null && ok "QEMU грузит + debugcon (порт 0x402)" || bad "QEMU/debugcon"

# --- 6. Bochs: пути к BIOS ---
echo; echo "== Bochs BIOS =="
ls -1 /usr/share/bochs/BIOS-bochs-latest 2>/dev/null || echo "BIOS-bochs-latest: не в /usr/share/bochs"
find /usr/share -iname 'VGABIOS*' -o -iname 'vgabios*.bin' 2>/dev/null

echo; [ $FAILED = 0 ] && echo "ВСЁ ГОТОВО" || echo "ЕСТЬ ПРОБЛЕМЫ — см. FAIL выше"