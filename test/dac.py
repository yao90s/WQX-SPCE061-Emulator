"""Run with python test/dac.py. No firmware required."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "emu"))
from unsp061 import SPCE061A

m = SPCE061A(b"")
write, read = m.cpu.write, m.cpu.read
for v in range(65536):
    write(0x7017, v ^ 0xffff)
    write(0x7016, v)
    assert read(0x7017) == m.dac1 == ((v ^ 0xffff) & 0xffc0)
    assert read(0x7016) == m.dac2 == (v & 0xffc0)
    assert m.audio.pop() == (v & 0xffc0) - 32768
    assert not m.audio

write(0x702a, 0xa8)
write(0x700b, 0x30)
write(0x700a, 0xfffc)
write(0x7017, 0x1234)
write(0x7016, 0)
write(0x7016, 0x8020)
m.tick(7)
assert m.dac2 == 0xffc0 and not m.audio
m.tick(9)
assert m.dac1 == 0x1200 and m.audio == [0, 0]
write(0x702a, 0x40)
write(0x7016, 0xffff)
m.tick(8)
write(0x700c, 0xfffe)
m.tick(4)
write(0x702a, 0x60)
m.tick(8)
assert m.audio == [0, 0, 32704, 32704, 32704]
m.audio.clear()
write(0x7016, 0)
write(0x702a, 2)
m.tick(8)
write(0x702a, 0xa8)
m.tick(8)
assert not m.audio
write(0x7016, 0x20)
m.fire_audio()
assert m.audio == [-32768]
print("Python DAC checks passed")
