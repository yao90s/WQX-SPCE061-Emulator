"""Run from any directory with Python 3, GCC and optionally Node + a 283D dump."""
import argparse
from pathlib import Path
import os
import struct
import subprocess
import sys
import tempfile
import wave

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("--rom", type=Path, help="283D 061.dat, enables firmware tests")
parser.add_argument("--cc", default=os.environ.get("CC", "gcc"))
args = parser.parse_args()
if args.rom:
    args.rom = args.rom.resolve()
os.chdir(root)


def build(name, src, *extra):
    exe = out / (name + (".exe" if os.name == "nt" else ""))
    subprocess.run([args.cc, "-std=c99", "-O2", "-Iemu", "-Ihost",
                    "-Warray-bounds=2", "-Werror=array-bounds", src,
                    "emu/spce061a.c", "emu/unsp.c", *extra, "-o", exe], check=True)
    return exe


def run(*cmd, error=None):
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            timeout=120)
    if error is None:
        if result.returncode == 0:
            return result.stdout
    elif result.returncode == 1 and error in result.stdout:
        return
    raise RuntimeError((cmd, result.returncode, result.stdout[-1000:]))


def samples(path):
    with wave.open(str(path)) as f:
        assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (1, 2, 31958)
        n = f.getnframes()
        pcm = struct.unpack("<%dh" % n, f.readframes(n))
    assert struct.unpack_from("<I", path.read_bytes(), 28)[0] == 2 * 31958
    return pcm


def firmware_tests():
    fw = out / "fw.c"
    run("node", "tools/mk_fw_c.js", args.rom, fw)
    host = "host/nc3000_dsp.c"
    probe = build("probe", "host/dsp_probe.c", "-DREF_FW", host, fw)
    assert b"0x8200=10F7 0x8204=283D" in run(probe)
    suite = build("suite", "host/nc3000_conformance.c", host, fw)
    wav = out / "suite.wav"
    source = "testdata/t09_a.a16"
    report = run(suite, source, wav)
    assert b"23 passed, 0 failed" in report
    assert all(v % 64 == 0 for v in samples(wav))
    print("283D ROM mapping and 23 conformance tests passed")

    # The historical fixture captured writes. The first 85 extra timer
    # periods are silent. Permit one DAC step at rounding boundaries.
    player = build("fwstream", "emu/main_linux_fwstream.c", fw)
    run(player, source, wav, "120000000")
    ref = samples(Path("testdata/reference_fwstream_t09a.wav"))
    pcm = samples(wav)
    assert not any(pcm[:85]) and len(pcm) >= len(ref) + 85
    assert all(v % 64 == 0 for v in pcm)
    errors = [abs((x & ~63) - y) for x, y in zip(ref, pcm[85:])]
    assert max(errors) <= 64 and errors.count(0) >= len(ref) * 0.99
    print("A1600 reference: %d/%d exact, max error %d" %
          (errors.count(0), len(ref), max(errors)))

    word = build("word", "host/nc3000_word.c", host, fw)
    rec = out / "records.bin"
    rec.write_bytes(bytes(2))
    stream = out / "test.vnt"
    for mode, size, arg, error in [
            (10, 32 * 18, "0", b"1..31"), (10, 227 * 18, "0", b"1..31"),
            (12, 18, "0x7ef", b"0..2030"), (12, 18, "-1", b"0..2030"),
            (12, 18, "99999999999999999999999", b"0..2030"),
            (13, 18, "-1", b"0..36"), (13, 18, "37", b"0..36"),
            (14, 18, "-1", b"0..14"), (14, 18, "15", b"0..14"),
            (14, 17, "0", b"complete"), (22, 17, "0", b"complete")]:
        stream.write_bytes(bytes(size))
        run(word, rec, wav, str(mode), stream, "0x21", arg, error=error)
    run(word, rec, wav, "22", out / "missing", "0x21", error=b"complete")
    stream.write_bytes(bytes(31 * 18))
    for mode, arg in [(10, "0"), (12, "0x7ee"), (13, "36"), (14, "14")]:
        run(word, rec, wav, str(mode), stream, "0x21", arg)
    print("Word probe: 12 invalid inputs rejected, 4 upper bounds accepted")


with tempfile.TemporaryDirectory() as tmp:
    out = Path(tmp)
    subprocess.run([sys.executable, "test/dac.py"], check=True)
    for test in ("dac", "volume", "i2s"):
        run(build(test, "test/" + test + ".c", "host/nc3000_dsp.c"))
        print(test + " passed")
    if args.rom:
        firmware_tests()
