"""Damaged entries of the store of found proofs (`RATTLE_FOUND`): none may change what a build says.

    py -I found_proofs.py COIL TOOLCHAIN SCRATCH

COIL is a `coil` that places the store (d33240c or later), TOOLCHAIN one whose `antt.dll` knows `RATTLE_FOUND` and whose
standard library is proved. SCRATCH doesn't exist yet. A run takes some minutes. It ends with 1 if a case fails.

A record that the kernel refuses, or that can't be read, is searched again. `found.rs`, beside this file, has the cases
of a record that rests on an axiom: `coil`'s rules allow a library none.
"""

import os
import pathlib
import re
import struct
import subprocess
import sys

HEAD = b"rattle found proofs 1\n"

RULE = """load("@rattle//bazel:rules.bzl", "rattle_library")
rattle_library(name = "{name}", deps = [{deps}]{more})
"""
STD = '"@rattle//library/std"'
PROOFS = """from RattleGenerated.Prelude use ThisTarget
mod proofs ⦃this_target : ThisTarget⦄ where

from Rattle.core.specs.Lemmas.Auto use auto
"""

# `one` and `two`: two answers that don't fit each other's goal.
PAIR = """#![targets("x86_64-linux")]

pub fn one(x: u32) -> u32
    requires { x < 10 }
    ensures { result ≡ x + 1 }
{
    x + 1
}

pub fn two(x: u32) -> u32
    requires { x < 10 }
    ensures { result ≡ x + 2 }
{
    x + 2
}
"""

Entries = dict[bytes, tuple[bytes, bytes]]


def read(path: pathlib.Path) -> Entries:
    data = path.read_bytes()
    assert data.startswith(HEAD), f"{path} is no store"
    at, entries = len(HEAD), {}

    def take(length: int) -> bytes:
        nonlocal at
        at += length
        return data[at - length : at]

    def field() -> bytes:
        return take(struct.unpack("<I", take(4))[0])

    while at < len(data):
        name = field()
        entries[name] = (take(16), field())
    return entries


def write(path: pathlib.Path, entries: Entries) -> None:
    out = bytearray(HEAD)
    for name, (steps, body) in entries.items():
        out += struct.pack("<I", len(name)) + name + steps + struct.pack("<I", len(body)) + body
    path.write_bytes(out)


def pick(entries: Entries, part: str) -> bytes:
    found = [name for name in entries if part in name.decode()]
    assert len(found) == 1, f"{part!r} picks {len(found)} entries of {list(entries)}"
    return found[0]


def swap(entries: Entries) -> None:
    one, two = pick(entries, "one-returns"), pick(entries, "two-returns")
    entries[one], entries[two] = entries[two], entries[one]


def cut(entries: Entries) -> None:
    one = pick(entries, "one-returns")
    steps, body = entries[one]
    entries[one] = (steps, body[: len(body) // 2])


def renamed(old: bytes, new: bytes, part: str):
    def damage(entries: Entries) -> None:
        name = pick(entries, part)
        steps, body = entries[name]
        assert len(old) == len(new) and old in body, f"{old!r} is not in the body"
        entries[name] = (steps, body.replace(old, new))

    return damage


def moved(entries: Entries) -> None:
    """Gives every piece that a body names another number of the same length, as a function that is added can."""
    digits = bytes.maketrans(b"0123456789", b"1234567890")
    total = 0
    for name, (steps, body) in entries.items():
        other, count = re.subn(rb"piece'[0-9_]+", lambda found: found[0].translate(digits), body)
        entries[name] = (steps, other)
        total += count
    assert total, "no body names a piece"


class Crates:
    def __init__(self, coil: str, toolchain: str, scratch: pathlib.Path) -> None:
        self.coil = coil
        self.root = scratch / "project" / "crates"
        self.state = scratch / "state"
        kept = {key: value for key, value in os.environ.items() if not key.startswith("COIL_")}
        self.environment = kept | {
            "COIL_HOME": str(scratch / "home"), "COIL_TOOLCHAIN": toolchain, "COIL_STATE": str(self.state),
            "COIL_SWEEP_WAIT": "1",
        }
        self.turn = 0
        self.failed: list[str] = []

    def add(self, name: str, rule: str, files: dict[str, str]) -> None:
        for path, text in ({"BUILD.bazel": rule} | files).items():
            file = self.root / name / path
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text, encoding="utf-8", newline="\n")

    def change(self, name: str, old: str, new: str) -> None:
        file = self.root / name / "src" / "lib.rt"
        text = file.read_text(encoding="utf-8")
        assert text.count(old) == 1, old
        file.write_text(text.replace(old, new), encoding="utf-8", newline="\n")

    def build(self, name: str, *words: str) -> tuple[int, str]:
        # `coil` keeps the answer of a text that it built: each build here has a text of its own.
        self.turn += 1
        with (self.root / name / "src" / "lib.rt").open("a", encoding="utf-8", newline="\n") as source:
            source.write(f"// turn {self.turn}\n")
        done = subprocess.run(
            [self.coil, "build", str(self.root / name), *words], env=self.environment, capture_output=True,
            encoding="utf-8", errors="replace",
        )
        return done.returncode, done.stdout + done.stderr

    def store(self, name: str) -> pathlib.Path:
        return self.state / "found" / f"crates_{name}_{name}.theorem"

    def check(self, case: str, holds: bool, said: str) -> None:
        print(("ok   " if holds else "FAIL ") + case + ("" if holds else f":\n{said[-1500:]}"), flush=True)
        if not holds:
            self.failed.append(case)


def counts(said: str, name: str) -> tuple[int, int, int]:
    """The proofs that the store gave, all that it was asked for, and those of it that the kernel refused. `coil` says
    nothing of a step that took none."""
    line = rf"{name}\.theorem: (\d+) of (\d+) proofs were found earlier[^\n]*?(?:\. (\d+) no longer fitted[^\n]*)?\n"
    found = re.search(line, said)
    return (int(found[1]), int(found[2]), int(found[3] or 0)) if found else (0, 0, 0)


def is_proved(code: int, said: str) -> bool:
    return code == 0 and "the whole crate is proved" in said


def errors(said: str) -> list[str]:
    return [line for line in said.splitlines() if line.startswith("error")]


def damaged(crates: Crates) -> None:
    crates.add("pair", RULE.format(name="pair", deps=STD, more=""), {
        "src/lib.rt": PAIR, "proofs/Lib.antt": PROOFS + "\npub ruleset default_tactic = (auto)\n",
    })
    code, said = crates.build("pair")
    crates.check("an empty store: proved, nothing found", is_proved(code, said) and counts(said, "pair") == (0, 0, 0), said)
    store = crates.store("pair")
    whole = read(store)
    code, said = crates.build("pair")
    total = counts(said, "pair")[0]
    crates.check("a full store: proved, all found", is_proved(code, said) and counts(said, "pair") == (total, total, 0) != (0, 0, 0), said)
    for case, damage, lost in (
        ("two proofs swapped", swap, 2), ("one proof cut short", cut, 1), ("one name changed", renamed(b"Nat", b"Nas", "one-returns"), 1),
    ):
        entries = dict(whole)
        damage(entries)
        write(store, entries)
        code, said = crates.build("pair")
        crates.check(f"{case}: proved, {lost} searched", is_proved(code, said) and counts(said, "pair")[0] == total - lost, said)

    entries = dict(whole)
    moved(entries)
    write(store, entries)
    code, said = crates.build("pair")
    crates.check("every piece moved: proved, all found", is_proved(code, said) and counts(said, "pair") == (total, total, 0), said)

    write(store, whole)
    crates.change("pair", "result ≡ x + 2", "result ≡ x + 3")
    crates.change("pair", "    x + 2\n", "    x + 3\n")
    code, said = crates.build("pair")
    used, _, refused = counts(said, "pair")
    crates.check("a changed promise with the old record: refused, then proved", is_proved(code, said) and refused > 0, said)

    write(store, whole)
    crates.change("pair", "result ≡ x + 3", "result ≡ x + 9")
    code, said = crates.build("pair")
    write(store, whole)
    without_code, without = crates.build("pair", "--again")
    crates.check(
        "a false promise: the same errors with and without the store",
        code != 0 and without_code != 0 and errors(said) == errors(without) != [], said + without,
    )


def main() -> None:
    coil, toolchain, scratch = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3]).resolve()
    scratch.mkdir(parents=True)
    crates = Crates(str(pathlib.Path(coil).resolve()), toolchain, scratch)
    damaged(crates)
    print(f"{len(crates.failed)} cases failed" if crates.failed else "all cases hold")
    sys.exit(1 if crates.failed else 0)


main()
