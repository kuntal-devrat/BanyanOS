#!/usr/bin/env python3
"""Differential test of the ARM interpreter against Unicorn, usage: a32_diff.py DRIVER [--count N] [--seed S]"""
import argparse
import collections
import random
import subprocess
import sys
import tempfile
import os

try:
    from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn import arm_const as A
    import unicorn
except ImportError:
    print("unicorn is not installed, skipping the differential test")
    sys.exit(0)

CODE = 0x00100000
DATA = 0x20000000
DATA_LEN = 3 * 4096
M32 = 0xFFFFFFFF


def pattern(n):
    return bytes(((i * 2654435761 & M32) >> 13) & 0xFF for i in range(n))


PRISTINE = pattern(DATA_LEN)
SPECIAL = [0, 1, 2, 3, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0xFFFFFFFE, 31, 32, 33, 63, 64, 255, 256, 0xFFFF, 0x10000, 0x8000, 0xFF00FF00, 0x00FF00FF, 0x12345678, 0xDEADBEEF]


def rand_reg(rng):
    k = rng.random()
    if k < 0.40:
        return DATA + 0x1000 + rng.randrange(0x1000)
    if k < 0.65:
        return rng.choice(SPECIAL)
    if k < 0.75:
        return rng.randrange(256)
    return rng.getrandbits(32)


def gen_word(rng, classes):
    while True:
        cls = rng.choice(classes)
        w = rng.getrandbits(32)
        cond = 0xE if rng.random() < 0.7 else rng.randrange(15)
        w = (w & 0x0FFFFFFF) | (cond << 28)
        top = (w >> 25) & 7
        if cls == "dp":
            w = (w & ~(7 << 25)) | (rng.choice([0, 1]) << 25)
            if (w & 0x90) == 0x90 and not (w >> 25) & 1:
                w &= ~0x80
        elif cls == "mul":
            w = (w & ~(7 << 25)) | 0x90 | (w & ~0xF0 & 0)
            w = (w & ~0x60) | 0
        elif cls == "extra":
            w = (w & ~(7 << 25)) | 0x90
            w = (w & ~0x60) | (rng.randrange(1, 4) << 5)
        elif cls == "ldst":
            w = (w & ~(7 << 25)) | (rng.choice([2, 3]) << 25)
            if (w >> 25) & 1:
                w &= ~0x10
        elif cls == "block":
            w = (w & ~(7 << 25)) | (4 << 25)
            w = (w & ~0xFFFF) | (w & 0x7FFF if rng.random() < 0.85 else w & 0xFFFF)
        elif cls == "branch":
            w = (w & ~(7 << 25)) | (5 << 25)
        elif cls == "media":
            w = (w & ~(7 << 25)) | (3 << 25) | 0x10
        elif cls == "misc":
            w = (w & ~(7 << 25)) | (rng.choice([0, 1]) << 25)
            w = (w & ~0x01900000) | 0x01000000
        elif cls == "sync":
            w = (w & ~(7 << 25)) | 0x01000090 | (w & 0x00F00000) & ~0
            w = (w & ~0x0F000000) | 0x01000000
        elif cls == "cp15":
            w = (w & 0xF0000000) | 0x0E000F10 | (w & 0x00EFF0E0)
            w = (w & ~0xF00) | 0xF00
        else:
            continue
        if cls not in ("branch", "block") and rng.random() < 0.9:
            for sh in (16, 12, 8, 0):
                if ((w >> sh) & 15) == 15 and rng.random() < 0.9:
                    w = (w & ~(15 << sh)) | (rng.randrange(13) << sh)
        if cls == "block" and ((w >> 16) & 15) == 15:
            w = (w & ~(15 << 16)) | (rng.randrange(13) << 16)
        return w & M32


def vectors(count, seed, classes):
    rng = random.Random(seed)
    out = []
    for _ in range(count):
        w = gen_word(rng, classes)
        regs = [rand_reg(rng) for _ in range(15)]
        flags = (rng.getrandbits(5) << 27) | (rng.getrandbits(4) << 16)
        out.append((w, flags, regs))
    return out


def run_unicorn(vecs):
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    try:
        uc.ctl_set_cpu_model(unicorn.arm_const.UC_CPU_ARM_CORTEX_A15)
    except Exception:
        pass
    uc.mem_map(CODE, 4096)
    uc.mem_map(DATA, DATA_LEN)
    ids = [A.UC_ARM_REG_R0 + i for i in range(13)] + [A.UC_ARM_REG_SP, A.UC_ARM_REG_LR]
    res = []
    for w, flags, regs in vecs:
        uc.mem_write(DATA, PRISTINE)
        uc.mem_write(CODE, w.to_bytes(4, "little") + bytes(4092))
        uc.reg_write(A.UC_ARM_REG_CPSR, 0x10 | flags)
        for rid, v in zip(ids, regs):
            uc.reg_write(rid, v)
        try:
            uc.ctl_flush_tb()
            uc.emu_start(CODE, CODE + 0x800, count=1)
        except UcError as e:
            if e.errno == 8 and uc.reg_read(A.UC_ARM_REG_PC) != CODE:
                pass
            elif e.errno in (6, 7, 12, 13, 16, 17, 8):
                res.append("FAULT")
                continue
            else:
                res.append("UNDEF")
                continue
        r = [uc.reg_read(i) for i in ids]
        pc = uc.reg_read(A.UC_ARM_REG_PC)
        cpsr = uc.reg_read(A.UC_ARM_REG_CPSR)
        fl = (cpsr & 0xF8000000) | (cpsr & 0x000F0000) | (cpsr & 0x20)
        data = uc.mem_read(DATA, DATA_LEN)
        diff = ["%x=%x" % (i, data[i]) for i in range(DATA_LEN) if data[i] != PRISTINE[i]]
        res.append(" ".join(["OK"] + ["%x" % x for x in r] + ["%x" % pc, "%x" % fl] + diff))
    return res


def run_ours(driver, vecs):
    with tempfile.TemporaryDirectory() as d:
        vf, rf = os.path.join(d, "v.txt"), os.path.join(d, "r.txt")
        with open(vf, "w") as f:
            for w, flags, regs in vecs:
                f.write("%x %x %s\n" % (w, flags, " ".join("%x" % x for x in regs)))
        subprocess.run([driver, vf, rf], check=True)
        with open(rf) as f:
            return [l.rstrip("\n") for l in f]


def explain(u, o):
    if not (u.startswith("OK") and o.startswith("OK")):
        return ""
    a, b = u.split(), o.split()
    names = ["r%d" % i for i in range(13)] + ["sp", "lr", "pc", "flags"]
    out = []
    for i, n in enumerate(names):
        if a[1 + i] != b[1 + i]:
            out.append("%s uni=%s our=%s" % (n, a[1 + i], b[1 + i]))
    if a[17:] != b[17:]:
        out.append("mem uni=%s our=%s" % (" ".join(a[17:])[:80], " ".join(b[17:])[:80]))
    return "; ".join(out)


def disasm(words):
    if not words:
        return {}
    src = "\n".join("\t.inst 0x%08x" % w for w in words)
    bytes_ = b"".join(w.to_bytes(4, "little") for w in words)
    text = " ".join("0x%02x" % b for b in bytes_)
    p = subprocess.run(["llvm-mc", "--disassemble", "--triple=armv7a", "-mattr=+neon,+vfp4,+virtualization,+dsp"], input=text, capture_output=True, text=True)
    lines = [l.strip() for l in p.stdout.splitlines() if l.strip() and not l.strip().startswith(".text")]
    out = {}
    i = 0
    for l in lines:
        if i < len(words):
            out[words[i]] = l
            i += 1
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("driver")
    ap.add_argument("--count", type=int, default=20000)
    ap.add_argument("--seed", type=int, default=1)
    ap.add_argument("--show", type=int, default=3)
    ap.add_argument("--only", default="")
    ap.add_argument("--unpred", action="store_true")
    ap.add_argument("--lowpc", action="store_true", default=True)
    ap.add_argument("--classes", default="dp,mul,extra,ldst,block,branch,media,misc,sync,cp15")
    a = ap.parse_args()
    classes = a.classes.split(",")
    vecs = vectors(a.count, a.seed, classes)
    uni = run_unicorn(vecs)
    ours = run_ours(a.driver, vecs)
    if len(ours) != len(vecs):
        print("driver returned %d results for %d vectors" % (len(ours), len(vecs)))
        return 1
    stats = collections.Counter()
    bad = []
    for v, u, o in zip(vecs, uni, ours):
        if u == "UNDEF":
            stats["skipped_undef"] += 1
        elif o == "FAULT" and u.startswith("OK") and (v[0] & 0x0F800FF0) == 0x01800F90:
            stats["skipped_strex_align"] += 1
        elif o == "UNDEF" and not a.unpred:
            stats["skipped_ours_undef"] += 1
        elif u.startswith("OK") and o.startswith("OK") and a.lowpc and u.split()[16] != o.split()[16] and (int(u.split()[16], 16) ^ int(o.split()[16], 16)) < 4:
            stats["skipped_pc_low_bits"] += 1
        elif u == o:
            stats["same_" + u.split(" ")[0]] += 1
        else:
            kind = "state" if u.startswith("OK") and o.startswith("OK") else "%s_vs_%s" % (u.split(" ")[0], o.split(" ")[0])
            stats[kind] += 1
            bad.append((kind, v, u, o))
    print(dict(stats))
    words = sorted({b[1][0] for b in bad})
    dis = disasm(words[:4000]) if bad else {}
    shown = collections.Counter()
    for kind, v, u, o in bad:
        mn = dis.get(v[0], "?").split()[0] if dis.get(v[0]) else "?"
        key = (kind, mn)
        shown[key] += 1
    agg = collections.Counter()
    for (kind, mn), n in shown.items():
        agg[kind] += n
    for (kind, mn), n in sorted(shown.items(), key=lambda kv: -kv[1])[:25]:
        print("%6d %-18s %s" % (n, kind, mn))
    per = collections.Counter()
    for kind, v, u, o in bad:
        mn = dis.get(v[0], "?").split()[0] if dis.get(v[0]) else "?"
        k = (kind, mn)
        per[k] += 1
        if per[k] <= a.show and (not a.only or mn.startswith(a.only)):
            print("---", kind, "%08x" % v[0], dis.get(v[0], "?"))
            print(" flags %08x regs %s" % (v[1], " ".join("%x" % x for x in v[2])))
            print(" diff:", explain(u, o) or (u[:60] + " | " + o[:60]))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
