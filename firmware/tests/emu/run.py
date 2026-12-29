#!/usr/bin/env python3
"""The band's real firmware in QEMU (Cortex-M4F): real Zephyr kernel, drivers and Bluetooth host, made-up parts around it.
  run.py build [old] [NAME -D...]   builds; 'old' = without zephyr,deferred-init on the motion sensor
  run.py run NAME "SCENARIO" [s]    one scenario, prints what happens
Needs Zephyr 4.5.1 as in firmware/README.md: ZEPHYR_BASE, west on the PATH, and the SDK with its host tools."""
import os, re, shutil, struct, subprocess, sys, tempfile
from pathlib import Path
HERE = Path(__file__).resolve().parent; FW = HERE.parent.parent; OUT = Path(os.environ.get('EMU_OUT', HERE / 'build'))
Z = Path(os.environ.get('ZEPHYR_BASE', Path.home() / 'zephyrproject/zephyr')); SDK = Path(os.environ.get('ZEPHYR_SDK_INSTALL_DIR') or next(iter(sorted(Z.parent.glob('zephyr-sdk-*')))))
TDK = Z.parent / 'modules/hal/tdk'; P256 = Z.parent / 'modules/crypto/tf-psa-crypto/drivers/p256-m/p256-m'
QEMU = shutil.which('qemu-system-arm') or SDK / 'hosttools/usr/bin/qemu-system-arm'
def build(name, old=False, extra=()):
    m = OUT / name / 'module'; shutil.rmtree(m, ignore_errors=True); shutil.copytree(HERE / 'module', m)
    b = m / 'boards/loop0_emu'; real = FW / 'boards/loop0/loop0'; s = (real / 'loop0.dts').read_text()
    def swap(a, c):
        nonlocal s
        assert s.count(a) == 1, a; s = s.replace(a, c)
    swap('#include <ambiq/ambiq_apollo4p_blue.dtsi>', '#include "rig_soc.dtsi"'); swap('reg = <0x10010000 0x50000>', 'reg = <0x20010000 0x50000>')
    if old: s, n = re.subn(r'(icm45686@0 \{[^}]*?)zephyr,deferred-init;[^\n]*', r'\1', s); assert n == 1
    (b / 'loop0_emu.dts').write_text(s); shutil.copy(real / 'loop0-pinctrl.dtsi', b)
    env = dict(os.environ, ZEPHYR_BASE=str(Z), ZEPHYR_TOOLCHAIN_VARIANT='zephyr', ZEPHYR_SDK_INSTALL_DIR=str(SDK), RIG_FIRMWARE=str(FW), PATH=f"{Z.parent / '.venv/bin'}:{os.environ['PATH']}")
    subprocess.run(['west', 'build', '-b', 'loop0_emu', '-d', str(OUT / name / 'zephyr'), str(FW / 'app'), '--', f'-DEXTRA_ZEPHYR_MODULES={m}', f'-DBOARD_ROOT={m}', *extra], cwd=Z.parent, env=env, check=True)
def host():
    F = ['-std=c11', '-D_GNU_SOURCE', '-g', '-O2', '-w', '-DCONFIG_USE_EMD_ICM45686=1', *(f'-I{p}' for p in (HERE / 'shim', FW / 'tests/whole', HERE, FW / 'tests', FW / 'app/src', FW / 'drivers', FW / 'core', TDK, TDK / 'icm456xx/imu', P256))]
    src = [HERE / 'host.c', HERE / 'host_imu.c', HERE / 'host_radio.c', FW / 'tests/whole/chip_afe.c', FW / 'tests/whole/chip_nand.c', FW / 'core/lp0_core.c', FW / 'core/lp0_raw.c', FW / 'drivers/adpd4100.c', FW / 'drivers/mt29f4g.c', FW / 'drivers/icm45686_tap.c', P256 / 'p256-m.c']
    src += [p for p in (TDK / 'icm456xx/imu').glob('*.c') if p.name in ('inv_imu_driver.c', 'inv_imu_edmp.c', 'inv_imu_transport.c')]
    OUT.mkdir(parents=True, exist_ok=True); subprocess.run(['cc', *F, *map(str, src), '-lm', '-o', str(OUT / 'host')], check=True)
def words(elf):
    d = elf.read_bytes(); off, = struct.unpack_from('<I', d, 28); size, n = struct.unpack_from('<HH', d, 42)
    seg = [struct.unpack_from('<8I', d, off + i * size) for i in range(n)]; low = min((s for s in seg if s[0] == 1 and s[4]), key=lambda s: s[3])
    return low[3], *struct.unpack_from('<II', d, low[1])
def run(name, scenario, limit=55):
    elf = OUT / name / 'zephyr/zephyr/zephyr.elf'; base, sp, pc = words(elf)
    with tempfile.TemporaryDirectory() as t:
        for f in 'ask', 'answer': os.mkfifo(f'{t}/{f}')
        Path(t, 'start').write_bytes(struct.pack('<II', sp, pc)) # the real chip's boot code jumps into the program, QEMU looks at address 0
        q = subprocess.Popen([str(QEMU), '-M', 'mps2-an386', '-display', 'none', '-serial', 'none', '-monitor', 'none', '-icount', 'shift=4,sleep=off', '-semihosting-config', 'enable=on,target=native',
                              '-kernel', str(elf), '-device', 'loader,file=start,addr=0,force-raw=on'], cwd=t, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        h = subprocess.Popen([str(OUT / 'host'), scenario], cwd=t, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors='replace')
        try: out, _ = h.communicate(timeout=limit)
        except subprocess.TimeoutExpired: h.kill(); out = h.communicate()[0] + 'TIME IS UP\n'
        q.kill(); out += q.communicate()[0]
    a2l = SDK / 'gnu/arm-zephyr-eabi/bin/arm-zephyr-eabi-addr2line'
    if not a2l.exists(): a2l = next(SDK.glob('**/arm-zephyr-eabi-addr2line'))
    def names(m):
        r = subprocess.run([str(a2l), '-f', '-s', '-e', str(elf), *(f'{int(x, 16) & ~1:#x}' for x in m[0].replace('pc ', '').replace('lr ', '').split())], capture_output=True, text=True).stdout.split('\n')
        return ' < '.join(f'{f} {w.split(" ")[0]}' for f, w in zip(r[::2], r[1::2]) if f != '??')
    return '\n'.join(re.sub(r'pc [0-9a-f]+ lr [0-9a-f]+( [0-9a-f]+)*', names, l) for l in out.split('\n'))
if __name__ == '__main__':
    a = sys.argv[1:]
    if a[0] == 'build':
        old = 'old' in a[1:2]; rest = a[2:] if old else a[1:]; build(rest[0] if rest else ('old' if old else 'now'), old, rest[1:]); host()
    elif a[0] == 'host': host()
    else: print(run(a[1], a[2], float(a[3]) if len(a) > 3 else 55))
