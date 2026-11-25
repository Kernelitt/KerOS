#!/usr/bin/env python3
import os
import re

SRC = "fasm/LINUX/FASM.ASM"
DST = "user/kfasm/kfasm.asm"

text = open(SRC, "r", encoding="latin-1").read()

header = """format binary as 'bin'
use32

if ~ defined BASE
  BASE = 0xC0300040
end if

org BASE

keros_entry:
	cld
	mov	[saved_esp],esp
	mov	eax,[esp+4]
	mov	[kapi_ptr],eax
	jmp	start

"""

# 1. Заменяем ELF-заголовок на плоский формат и входную обёртку
text = re.sub(
    r"^\s*format\s+ELF executable 3\s*$",
    header.rstrip("\n"),
    text,
    count=1,
    flags=re.M,
)

# 2. Убираем директивы, которые не нужны в flat-режиме
text = re.sub(r"^\s*entry\s+start\s*$", "", text, flags=re.M)
text = re.sub(r"^\s*segment readable executable\s*$", "", text, flags=re.M)
text = re.sub(r"^\s*segment readable writeable\s*$", "", text, flags=re.M)

# 3. Заменяем получение командной строки Linux-типа на нашу
old_cmdline = (
    r"mov\s+\[command_line\],esp\s*\n"
    r"\s*mov\s+ecx,\[esp\]\s*\n"
    r"\s*lea\s+ebx,\[esp\+4\+ecx\*4\+4\]\s*\n"
    r"\s*mov\s+\[environment\],ebx"
)

new_cmdline = (
    "call\tbuild_argv\n"
    "\tmov\t[command_line],argv_block\n"
    "\tmov\t[environment],env_block"
)

text = re.sub(old_cmdline, new_cmdline, text, count=1)

# 4. Заменяем два куска с gettimeofday через int 0x80
text = re.sub(
    r"mov\s+eax,78.*?mov\s+\[start_time\],eax",
    "call\tkeros_time_ms\n\tmov\t[start_time],eax",
    text,
    count=1,
    flags=re.S,
)

text = re.sub(
    r"mov\s+eax,78.*?sub\s+eax,\[start_time\]",
    "call\tkeros_time_ms\n\tsub\teax,[start_time]",
    text,
    count=1,
    flags=re.S,
)

# 5. Подменяем Linux system.inc на KerOS-слой
text = text.replace(
    "include 'system.inc'",
    "include 'system_keros.inc'",
)

# 6. Пути к оригинальным включаемым файлам FASM
text = re.sub(
    r"include\s+'\.\.\\([A-Za-z0-9_]+)\.inc'",
    lambda m: "include '../../fasm/%s.INC'" % m.group(1).upper(),
    text,
)

os.makedirs(os.path.dirname(DST), exist_ok=True)

with open(DST, "w", encoding="latin-1") as f:
    f.write(text)

print("generated", DST)