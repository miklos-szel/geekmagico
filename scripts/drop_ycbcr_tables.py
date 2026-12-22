"""Leave Arduino_GFX's YCbCr conversion out of the build.

Arduino_DataBus::writeYCbCrPixels() is virtual, so the linker keeps it although
nothing here calls it, and with it 6.8KB of lookup tables. They are .rodata,
which on the ESP8266 is DRAM: that is 6.8KB of heap as well as flash.

The library offers no switch, so this guards the function body in the
downloaded copy under .pio/libdeps. It runs before every build and does
nothing once the guard is in place. If a library update changes the function,
the build stops here rather than quietly growing back.
"""

from pathlib import Path

Import("env")  # noqa: F821

GUARD = "GFX_NO_YCBCR"
SIGNATURE = (
    "void Arduino_DataBus::writeYCbCrPixels("
    "uint8_t *yData, uint8_t *cbData, uint8_t *crData, uint16_t w, uint16_t h)\n{\n"
)

source = (
    Path(env.subst("$PROJECT_LIBDEPS_DIR"))  # noqa: F821
    / env.subst("$PIOENV")  # noqa: F821
    / "GFX Library for Arduino/src/Arduino_DataBus.cpp"
)

if source.exists():
    text = source.read_text()
    if GUARD not in text:
        start = text.find(SIGNATURE)
        end = text.find("\n}\n", start)
        if start < 0 or end < 0:
            raise SystemExit(f"drop_ycbcr_tables.py: writeYCbCrPixels not recognised in {source}")
        body = start + len(SIGNATURE)
        source.write_text(f"{text[:body]}#ifndef {GUARD}\n{text[body:end]}\n#endif{text[end:]}")
