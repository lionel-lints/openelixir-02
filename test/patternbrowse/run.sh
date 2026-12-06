#!/bin/bash
# Pattern page browsing test (host, Linux).
#   test/patternbrowse/run.sh <SD card copy> [own project] [other project]
# Builds the real pattern page, preset manager and sequencer with fatfs_host.c; whatever else they
# call (sound engine, LCD, LEDs, UART, ...) becomes a no-op stub (gen_stubs.py). Runs on a scratch
# copy of the card (it writes the autosave like the device). Build files go to $OUT (/tmp/patternbrowse).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$HERE/../.." && pwd); OUT=${OUT:-/tmp/patternbrowse}
CARD=$1; OWN=${2:-4}; OTHER=${3:-1}
SHIM=$ROOT/test/engine/shim
rm -rf "$OUT"; mkdir -p "$OUT/obj"
SAN=${SAN:+-fsanitize=address -fno-omit-frame-pointer}	#SAN=1: AddressSanitizer (stack traces)
CFLAGS="$SAN -O1 -g -fno-strict-aliasing -fcommon -w -DSTM32F765xx -DUSE_HAL_DRIVER -DFIRMWARE_NAME=\"OE\" -D__fp16=_Float16 -include $SHIM/host_cmsis.h"
INC="-I$SHIM -I$ROOT/Core/Inc -I$ROOT/Drivers/CMSIS/Include -I$ROOT/Drivers/CMSIS/Device/ST/STM32F7xx/Include -I$ROOT/Drivers/STM32F7xx_HAL_Driver/Inc -I$ROOT/Middlewares/JS/STM32_USB_Device_Library/Core/Inc -I$ROOT/Middlewares/JS/STM32_USB_Device_Library/Class/CDC/Inc -I$ROOT/USB_DEVICE_MIDI/Target -I$ROOT/USB_DEVICE_MIDI/App -I$ROOT/FATFS/App -I$ROOT/FATFS/Target -I$ROOT/Middlewares/Third_Party/FatFs/src"
for f in Soundengine/Sequencer/sequencer.c Soundengine/Sequencer/clockSync.c Preset/presetManager.c menu/projectBrowse.c \
		menu/menu.c buttonHandler.c ledHandler.c frontPanelParser.c Soundengine/MIDI/CortexParser.c; do
	gcc -c $CFLAGS $INC "$ROOT/Core/Src/$f" -o "$OUT/obj/$(basename "$f" .c).o"
done
for f in "$HERE"/main.c "$HERE"/fatfs_host.c; do
	gcc -c $CFLAGS $INC "$f" -o "$OUT/obj/harness_$(basename "$f" .c).o"
done
#everything still undefined: a no-op stub (functions return 0, data is zeroed memory)
gcc $SAN -o "$OUT/x" "$OUT"/obj/*.o -lm 2>&1 | grep -o "undefined reference to \`[A-Za-z_0-9]*'" | sed "s/.*\`//; s/'$//" | sort -u > "$OUT/undefined.txt" || true
python3 "$HERE/gen_stubs.py" "$OUT/undefined.txt" "$OUT"/obj/*.o > "$OUT/stubs_gen.c"
gcc -c -w "$OUT/stubs_gen.c" -o "$OUT/obj/stubs_gen.o"
gcc $SAN -o "$OUT/patternbrowse" "$OUT"/obj/*.o -lm
echo "stubbed: $(wc -l < "$OUT/undefined.txt") symbols"
rm -rf "$OUT/card"; cp -r "$CARD" "$OUT/card"
SDROOT="$OUT/card" "$OUT/patternbrowse" "$OWN" "$OTHER"
