"""Rebuild annotated NC3000 listings and probe codec paths with the local CPU.
From repo root: python tools/codec_audit.py [--info ../WQX_NC3K_SYS/info]
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import subprocess
import wave

import unspdis as dis

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "out" / "format061"
EXE = OUT / "probe.exe"
BASE = 0x8200
LOG = []


def note(line):
    LOG.append(line)
    print(line)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def listing(img, version):
    """Seed static descent from vectors and verified dispatch tables.
    Represent every other word as data, including unreachable code/padding.
    """
    new = version == 0x284F
    delta = -0x19 if new else 0
    cmd = 0xCB84 if new else 0xCB72
    roots = img.words(0xFC00, 11) + img.words(cmd, 45)
    for addr, count in [(0xACD3, 8), (0xAD48, 6), (0xB166, 8)]:
        roots.extend(img.words(addr + delta, count))
    for addr in (0x890F, 0x89A3):
        roots.extend(addr + 8*i for i in range(17))
    roots.extend(0xB752 + delta + 5*i for i in range(1, 16))
    for addr in (0xB7AB, 0xB7CD, 0xB929, 0xB94B, 0xB96F):
        roots.extend(addr + delta + 3*i for i in range(1, 9))

    code = {}
    for addr in roots:
        if addr not in code:
            code.update(dis.follow(img, addr, 0x7E00)[0])
    labels = {
        0x8200: "image_header", 0x8254: "S200_header", 0x826F: "S200_init",
        0x82C6: "S200_decode", 0x8357: "S200_speed", 0x8659: "read_bits",
        0x994D: "S200_profiles", 0x9E98: "S200_speed_profiles",
        0x9EA3: "CELP_init", 0x9ED6: "S4872_decode", 0x9EE2: "S48_60_samples",
        0x9EE6: "S72_40_samples", 0xA08F: "CELP_read_byte",
        0xA34C: "CELP_synthesis", 0xA694: "S600_decode", 0xA6B7: "S600_read_9_words",
        0xAADD: "MS01_init", 0xAB0E: "MS01_decode", cmd: "commands",
        cmd+45: "reset", img.word(cmd+9): "start_99", 0xFC00: "vectors",
        0xC6EB if new else 0xC8C6: "init_dispatch",
        0xC757 if new else 0xC94B: "decode_dispatch",
        0xC41E if new else 0xC437: "play",
        0xC4E1 if new else 0xC4EF: "record",
        0xD1F0 if new else 0xD1BF: "TTS_segments",
        0xD256 if new else 0xD225: "TTS_decode",
    }
    for addr, name in [(0xB5CB, "DVR_init"), (0xB5D0, "DVR_encode"),
                       (0xB5D6, "A1600_init"), (0xB5E6, "A1600_decode"),
                       (0xBBA3, "words_per_frame"), (0xC100, "refill_PCM")]:
        labels[addr + delta] = name
    refs = {}
    for addr, (op, nxt, dec) in code.items():
        require(not dec.bad and (dec.length == 1 or addr+1 not in code), f"decode {addr:04X}")
        target = nxt if op == 0x9F0F else dec.target
        if isinstance(target, int):
            refs.setdefault(target, []).append(f"{addr:04X}")
    lines = [f"; {version:04X} u'nSP word addresses, LE. .word = unclassified/data",
             f"; SHA256 {digest(img.data)}"]
    pc = BASE
    while pc < 0x10000:
        if pc in labels:
            lines.append(f"\n{labels[pc]}:  ; {pc:04X}  " + " ".join(sorted(refs.get(pc, []))))
        if pc in code:
            op, nxt, dec = code[pc]
            raw = f"{op:04X}" + (f" {nxt:04X}" if dec.length == 2 else "")
            extra = dis.comment(dec.text, pc)
            if dec.kind == "call" and dec.target in labels:
                extra = "  ; " + labels[dec.target]
            lines.append(f"{pc:04X}: {raw:9s} {dec.text}{extra}")
            pc += dec.length
        else:
            end = pc + 1
            while end < min(pc+8, 0x10000) and end not in code and end not in labels:
                end += 1
            lines.append(f"{pc:04X}: .word " + " ".join(f"{v:04X}" for v in img.words(pc, end-pc)))
            pc = end
    (OUT / f"{version:04X}.asm").write_text("\n".join(lines)+"\n", encoding="utf8")
    note(f"{version:04X} mapped SHA256={digest(img.data[:0xfc00])} instructions={len(code)}")


def profiles(img):
    rows = {}
    for i, addr in enumerate(img.words(0x994D, 11), 1):
        v = img.words(addr, 16)
        bits = sum(v[7:13])
        samples = v[0]*v[1]
        speed = img.word(img.word(0x9E97+i))
        require(img.word(speed+12*5) == v[1], "speed table")
        rows[i] = (bits, samples)
        note(f"S200 {i:02d} @{addr:04X} {bits} bits / {v[0]}x{v[1]} samples = "
             f"{8000*bits//samples} bps")
    return rows


def checks(path, version):
    img = dis.Image(path)
    require(img.word(0x8204) == version, "unexpected ROM")
    listing(img, version)
    rows = subprocess.check_output([EXE, path, "scan"], text=True)
    (OUT / f"{version:04X}-99.txt").write_text(rows, encoding="ascii")
    play, rec = ("C437", "C4EF") if version == 0x283D else ("C41E", "C4E1")
    ids = {0: 3, 0x10: 2, 0x20: 0, 0x21: 4, 0x22: 5}
    expected = [f"{i:02X} {ids.get(i,1)} {play if i < 128 else rec}" for i in range(256)]
    require(rows.splitlines() == expected, "selector mismatch")
    note(f"{version:04X} 99 xx: 256/256 matched")
    note(subprocess.check_output([EXE, path, "record"], text=True).strip())


def probe(images, name, mode, count, data, samples, save=True):
    src = OUT / "input.bin"
    dst = OUT / "decoded.pcm"
    src.write_bytes(data)
    results = []
    for path in images:
        result = subprocess.run([EXE, path, mode, str(count), src, dst],
                                stderr=subprocess.PIPE, text=True)
        require(result.returncode == 0, f"{path.name} {name}: {result.stderr}")
        pcm = dst.read_bytes()
        require(len(pcm) == samples*2, name + " output length")
        if mode == "20":
            marker = 20 if samples == count*160 else 0
            require(result.stderr.strip().endswith(f"marker_in_tail={marker}"), name + " refill")
        results.append((pcm, result.stderr.strip()))
    require(all(x == results[0] for x in results), name + " version difference")
    pcm, trace = results[0]
    note(f"{name} {trace} samples={samples} pcm_sha256={digest(pcm)}")
    if save:
        with wave.open(str(OUT / (name+".wav")), "wb") as wav:
            wav.setparams((1, 2, 8000, 0, "NONE", "NONE"))
            wav.writeframes(pcm)
    return pcm


def demos(images, info, rows):
    rar = info / "1600_4800_Demo.rar"

    def extract(member):
        return subprocess.check_output(["tar", "-xOf", rar, "Multi_SACM_V0_0_2_Lib/"+member])

    for name in ("celp_1.S48", "celp_3.S72"):
        data = extract("Resource/"+name)
        require(int.from_bytes(data[:4], "little") == len(data)-4, name)
        payload = data[4:]
        tag = 1 if name.endswith("48") else 2
        if tag == 1:
            require(payload.endswith(b"\xff"*3), "S48 trailer")
            payload = payload[:-3]
        require(len(payload) % 18 == 0 and all(b >> 4 == tag for b in payload[::18]), name)
        frames = len(payload)//18
        probe(images, name, "20", frames, payload, frames*(240 if tag == 1 else 160))
    for name in ("503_0800.res", "503_1000.res", "503_3360.res"):
        data = extract("Resource/"+name)
        bits, size = rows[int.from_bytes(data[4:6], "little")]
        count = (len(data)-6)*8//bits
        probe(images, name, "10", count, data, count*size)
    data = extract("TTS/Tts1_S600.bin")[:8*18]
    a, b = [probe(images, "S600-"+p, p, 8, data, 8*240, False) for p in ("21", "22")]
    require(a == b and any(a), "S600 wrapper")
    files = sorted(info.rglob("*.48k"))
    if files:
        frames = 0
        for f in files:
            data = f.read_bytes()
            require(data[4:18] == b"SUNPLUS SPEECH" and data[-3:] == b"\xff"*3, f.name)
            body = data[48:-3]
            require(len(body)%18 == 0 and all(x>>4 == 1 for x in body[::18]), f.name)
            frames += len(body)//18
        note(f".48k files={len(files)} frames={frames} tag=1")
        f = next((f for f in files if f.name == "1.48k"), files[0])
        body = f.read_bytes()[48:-3]
        probe(images, f.name, "20", len(body)//18, body, len(body)//18*240)
    vnt = info / "视听教材/口语会话/一般品质/场景一.vnt"
    if vnt.exists():
        with vnt.open("rb") as fh:
            data = fh.read(6+500*5)
        require(data[4:6] == b"\x08\x00", "VNT profile")
        probe(images, "VNT-2000", "10", 500, data, 500*160)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--info", type=Path, help="NC3000 info directory containing the demo RAR")
    tcc = ROOT / "toolchain/tcc/tcc.exe"
    parser.add_argument("--cc", default=str(tcc) if tcc.is_file() else "gcc")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    subprocess.run([args.cc, "-Wall", "-Iemu", "host/codec_probe.c", "emu/unsp.c",
                    "host/nc3000_dsp.c", "emu/spce061a.c",
                    "-o", EXE], cwd=ROOT, check=True)
    images = [ROOT / "rom/061.dat"]
    checks(images[0], 0x283D)
    nand = ROOT / "host/firmware_061_nand.c"
    if nand.exists():
        words = re.findall(r"0x([0-9a-fA-F]{4})", nand.read_text(encoding="utf8").split("{", 1)[1])
        images.append(OUT / "284F.bin")
        images[-1].write_bytes(struct.pack("<32256H", *(int(x, 16) for x in words)))
        checks(images[-1], 0x284F)
    note(f"Checking PCM and trace equality across {len(images)} image(s)")
    rows = profiles(dis.Image(images[0]))
    for index, (bits, size) in rows.items():
        data = struct.pack("<IH", 2+bits, index) + bytes(bits)
        probe(images, f"zero-{index}", "10", 8, data, 8*size, False)
    data = (ROOT / "ref/gpce063_samples/S200_f2_3360.bin").read_bytes()
    bits, size = rows[int.from_bytes(data[4:6], "little")]
    count = (len(data)-6)*8//bits
    probe(images, "f2_3360", "10", count, data, count*size)
    if args.info:
        demos(images, args.info, rows)
    (OUT / "results.txt").write_text("\n".join(LOG)+"\n", encoding="utf8")


if __name__ == "__main__":
    main()
