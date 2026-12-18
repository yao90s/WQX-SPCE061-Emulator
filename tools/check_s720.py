"""Isolate the 40/60 discrepancy with stock boot, a private RAM-only A/B
control, a second interpreter, and a direct FIR calculation. Run codec_audit.py
with --info first to generate the kernel WAVs and optional 284F image.
"""
import argparse
from array import array
from hashlib import sha256
from pathlib import Path
import re
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import wave

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "emu"))
from unspemu import UnSP

OUT = ROOT / "out/format061"
RESULTS = OUT / "s720"
N = 80  # Compare exactly 20 complete frames, before end-of-stream flushing.


def require(ok, message):
    if not ok:
        raise ValueError(message)


def check_words(rom, new):
    """Check encoded operands directly, without using unspdis or either CPU."""
    d = -0x19 if new else 0
    for addr, words in [
        (0x9ec3, [0x9309, 0x011e, 0xd319, 0x0385]),
        (0x9ece, [0x927c, 0xd319, 0x04cc, 0x9309, 0x00ee, 0xd319, 0x04cd]),
        (0x9ee4, [0x4260, 0x4e02, 0x9268]),
        (0x9eea, [0xd319, 0x037e]),
        (0xa387, [0xd6d5, 0x270a, 0x045b, 0x4713, 0x037e, 0x3e7d]),
        (0xc10b+d, [0x9311, 0x04cc, 0x5e45, 0xd319, 0x04d2]),
        (0xc113+d, [0x9311, 0x04cc, 0x0309, 0x011e]),
        (0xc12c+d, [0x9311, 0x04cc, 0x0309, 0x011e]),
    ]:
        pos = 2*(addr-0x8200)
        require(rom[pos:pos+len(words)*2] == array("H", words).tobytes(), f"ROM {addr:04X}")


def padded(source, width, stride, pad=b"\0\0"):
    return b"".join(source[i:i+2*width] + pad*(stride-width)
                    for i in range(0, len(source), 2*width))


def python_copy(rom, new, raw, reference, width, stride):
    """Run actual ROM code, no host, no IRQ. Poison the 20 unused words."""
    image = bytearray(rom)
    if stride == 40:
        struct.pack_into("<H", image, 2*(0x9ece-0x8200), 0x9268)
    c = UnSP(image)

    def call(addr):
        c.r[0] = 0x7ff
        c.push(0x7000, 0)
        c.push(c.sr, 0)
        c.pc = addr
        reason, _ = c.run(500000, stop_pc={0x7000})
        require(reason == "stop_pc" and c.r[0] == 0x7ff, "Python call")

    ram = c.ram
    ram[6:42] = array("H", raw[:72])
    ram[0x4c0], ram[0x4c3], ram[0x4ce] = 6, 36, 0
    ram[1], ram[2] = 0x8000, 12
    call(0x9ea3)
    ram[0x146:0x15a] = [0x5a5a]*20
    ram[0x4d5], ram[0x4d6] = 0x500, 12*stride
    call(0xc0e7 if new else 0xc100)
    require((ram[0x37e], ram[0x4cc]) == (width, stride), "Python lengths")
    actual = array("H", ram[0x500:0x500+12*stride]).tobytes()
    expected = padded(reference[:24*width], width, stride, b"\x5a\x5a")
    require(actual == expected, "Python copy or marker mismatch")
    return 12*(stride-width)


def reference_fir(data, rom, new):
    """Rebuild DAC register words from FIQ input without CPU emulation.
    4 phases, 8 signed taps, default volume 0x8000, 10-bit DAC alignment.
    284F stages its next input at 0770, one input later than 283D.
    """
    history = [0]*8
    coef = array("h", rom[:0xfc00])
    base = (0xc99d if new else 0xc70a)-0x8200
    taps = [[coef[base+16*p-h:base+16*p-h+8] for p in range(4)] for h in range(8)]
    y = array("H", [0x8000])
    prev = h = 0
    for x in array("h", data):
        for row in taps[h]:
            total = sum(a*b for a, b in zip(history, row))
            high = ((total >> 16)+32768) % 65536 - 32768
            gain = high//2
            v = 32735 if gain >= 4092 else -32768 if gain < -4096 else gain*8
            y.append(((v+32) & 0xffc0) ^ 0x8000)
        history[h] = prev if new else x
        h = (h+1) % 8
        prev = x
    return y.tobytes()


def signed(data):
    return array("h", (x-32768 for x in array("H", data))).tobytes()


def save_wav(name, data, rate):
    with wave.open(str(RESULTS / name), "wb") as f:
        f.setparams((1, 2, rate, 0, "NONE", "NONE"))
        f.writeframes(data)


def run(args, work):
    exe = work / "trace.exe"
    subprocess.run([args.cc, "-Wall", "-Iemu", "host/s720_trace.c", "emu/unsp.c",
                    "emu/spce061a.c", "host/nc3000_dsp.c", "-o", exe], cwd=ROOT, check=True)
    images = [ROOT / "rom/061.dat"]
    if (OUT / "284F.bin").exists():
        images.append(OUT / "284F.bin")
    log = []
    for path in images:
        rom = path.read_bytes()
        version = f"{int.from_bytes(rom[8:10], 'little'):04X}"
        new = version == "284F"
        check_words(rom, new)
        log.append(f"{version} SHA256={sha256(rom).hexdigest()} raw opcodes verified")
        for name, width, stride in [("celp_1.S48", 60, 60), ("celp_3.S72", 40, 60),
                                    ("celp_3.S72", 40, 40)]:
            variant = "test40" if stride == 40 else "stock"
            raw = subprocess.check_output(["tar", "-xOf", args.info / "1600_4800_Demo.rar",
                                          "Multi_SACM_V0_0_2_Lib/Resource/"+name])[4:]
            (work / "raw").write_bytes(raw)
            with wave.open(str(OUT / (name+".wav")), "rb") as wav:
                ref = wav.readframes(wav.getnframes())
            require(len(ref) == len(raw)//18*8*width, "reference size")
            marker = python_copy(rom, new, raw, ref, width, stride)
            log.append(f"{name} {variant} Python: 12 subframes, {marker} marker words verified")
            stream = padded(ref, width, stride)
            for divider in ([1, 2] if width == 40 and stride == 60 else [1]):
                line = subprocess.check_output([exe, path, "raw", variant, str(divider)],
                                               cwd=work, text=True).strip()
                rate = int(re.search(r"rate=(\d+)", line)[1])
                synth, copy, fiq, dar, dac = [(work / fn).read_bytes() for fn in
                                             ("synth.pcm", "copy.pcm", "fiq.pcm", "dar.bin", "dac.pcm")]
                require(len(synth) >= 2*N*width and synth == ref[:len(synth)], "synthesis")
                require(len(copy) >= 2*N*stride and copy == stream[:len(copy)], "refill")
                # 238 samples of initial DAC half-buffer and 256 of speed history.
                first = 238+256
                require(fiq == (bytes(2*first)+stream)[:len(fiq)], "FIQ input")
                require(len(fiq) >= 2*(first+N*stride), "short trace")
                # Include enough history to compare all 4 phases and the output pipeline.
                end = 8*(first+N*stride+10)
                expected = reference_fir(fiq, rom, new)[:end]
                require(len(dar) >= end and dar[:end] == expected, "FIR/DAR mismatch")
                start = dac.find(signed(expected))
                require(start >= 0 and start % 2 == 0, "latched DAC mismatch")
                block = dac[start+8*first:start+8*(first+N*stride)]
                log += [f"timer_div={divider} {line}",
                        f"  verified {N} subframes, DAC offset={start//2}, "
                        f"DAC samples={len(block)//2} SHA256={sha256(block).hexdigest()}"]
                if divider == 1:
                    save_wav(f"{version}-{name}-{variant}-uart.wav", block, rate)
                    if not new and width == 40:
                        # Longer listening copy. This is an offline reconstruction, no UART.
                        full = signed(reference_fir(stream, rom, new))[:-2]
                        require(full[:len(block)] == block, "offline vs UART")
                        save_wav(f"S720-{variant}-model.wav", full, rate)
        require(rom == path.read_bytes(), "source ROM changed")
    report = "\n".join(log)+"\n"
    print(report, end="")
    (RESULTS / "verification.txt").write_text(report, encoding="utf8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--info", type=Path, default=ROOT.parent / "WQX_NC3K_SYS/info")
    tcc = ROOT / "toolchain/tcc/tcc.exe"
    parser.add_argument("--cc", default=str(tcc) if tcc.is_file() else "gcc")
    RESULTS.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=RESULTS) as temp:
        run(parser.parse_args(), Path(temp))
