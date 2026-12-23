"""Pomiar b_tree_project. Użycie: python eksperyment.py sciezka_do_exe"""
import csv
import random
import re
import subprocess
import sys
import tempfile
from pathlib import Path

IO = re.compile(r"Indeks: odczyty=(\d+), zapisy=(\d+) \| Dane: odczyty=(\d+), zapisy=(\d+)")
END = re.compile(r"dodatkowe I/O przy zamknieciu: (\d+)")
M = 128


def run(exe, folder, d, buffer, n, seed):
    rng = random.Random(seed)
    keys = rng.sample(range(1, 1000000), n + M)
    initial = keys[:n]
    operations = (
        [("I", k) for k in initial]
        + [("R", k) for k in rng.sample(initial, M)]
        + [("U", k) for k in rng.sample(initial, M)]
        + [("I", k) for k in keys[n:]]
        + [("D", k) for k in rng.sample(initial, M)]
    )
    commands = "\n".join(f"{op} {k}" + (" 1 2 3" if op in "IU" else "")
                         for op, k in operations)
    result = subprocess.run([str(exe), "--d", str(d), "--buf", str(buffer)],
                            input=commands + "\nP\nQ\n", cwd=folder, text=True,
                            encoding="ascii", errors="replace", capture_output=True,
                            check=True, timeout=120)
    output = result.stdout
    counts = IO.findall(output)
    assert len(counts) == len(operations) + 1 and not result.stderr, result.stderr
    removed = {k for op, k in operations if op == "D"}
    expected = sorted(set(keys) - removed)
    actual = [int(k) for k in re.findall(r"Klucz:\s*(\d+)\s*\|", output)]
    assert actual == expected, (d, buffer, n, seed)
    for (op, k), counters in zip(operations[n:], counts[n:-1]):
        assert op in "RUID"
        yield dict(d=d, buffer=buffer, N=n, seed=seed, op=op, key=k,
                   ir=counters[0], iw=counters[1], dr=counters[2], dw=counters[3],
                   data_bytes=(folder / "dane.bin").stat().st_size,
                   index_bytes=(folder / "indeks.bin").stat().st_size,
                   closing_writes=int(END.search(output).group(1)))


if __name__ == "__main__":
    exe = Path(sys.argv[1]).resolve(strict=True)
    configs = [(d, 8, n) for d in (2, 4, 8) for n in (256, 1024, 4096)]
    configs += [(d, 32, 4096) for d in (2, 4, 8)]
    fields = "d buffer N seed op key ir iw dr dw data_bytes index_bytes closing_writes".split()
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp, \
            Path("pomiary.csv").open("w", newline="", encoding="utf-8") as file:
        writer = csv.DictWriter(file, fieldnames=fields)
        writer.writeheader()
        for d, buffer, n in configs:
            for seed in (101, 202, 303):
                folder = Path(temp) / f"d{d}-buf{buffer}-n{n}-seed{seed}"
                folder.mkdir()
                writer.writerows(run(exe, folder, d, buffer, n, seed))
            print(f"d={d} bufor={buffer} N={n}: OK", flush=True)
