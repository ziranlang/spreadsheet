#!/usr/bin/env python3
"""Builds the document engine with the system compiler and runs its C tests.

Address and undefined-behaviour checks are on. Name tests to run only those.
Use ZIRAN_BUILD_JOBS=1 to serialize compiles, sanitizer cases and engine checks.
"""
import concurrent.futures
import os
import pathlib
import subprocess
import sys

import hostile

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent
FORMULA = ROOT.parent / "formula"
ZIP = ROOT.parent / "zip"
CASES = HERE / "cases"
BUILD = ROOT / "build" / "tests"
# workbook.c is the ZX side of the module.
SOURCES = (
    sorted(one for one in ROOT.glob("*.c") if one.name != "workbook.c")
    + [
        FORMULA / name
        for name in "value.c typed.c parse.c evaluate.c format.c rewrite.c".split()
    ]
    + sorted((FORMULA / "functions").glob("*.c"))
    + [ZIP / name for name in "archive.c build.c codecs.c deflate.c".split()]
)
FLAGS = (
    "-std=c99 -g -O1 -Wall -Wextra -Wno-unused-function"
    " -fsanitize=address,undefined,float-cast-overflow"
    " -fno-sanitize-recover=undefined,float-cast-overflow"
).split()


def jobs(default: int) -> int:
    return max(1, min(default, int(os.environ.get("ZIRAN_BUILD_JOBS", default))))


def build(programs: list[pathlib.Path]) -> list[pathlib.Path]:
    """Compiles what changed, up to four files at a time."""
    BUILD.mkdir(parents=True, exist_ok=True)
    compiler = os.environ.get("CC", "cc")
    headers = [
        header
        for folder in (ROOT, FORMULA, FORMULA / "functions", ZIP)
        for header in folder.glob("*.h")
    ]
    headers.append(pathlib.Path(__file__))
    newest = max(header.stat().st_mtime for header in headers)

    def compile_one(source: pathlib.Path) -> str:
        output = BUILD / f"{source.parent.name}-{source.stem}.o"
        changed = max(newest, source.stat().st_mtime)
        if not output.exists() or output.stat().st_mtime < changed:
            subprocess.run(
                [compiler, *FLAGS, "-c", str(source), "-o", str(output)], check=True
            )
        return str(output)

    with concurrent.futures.ThreadPoolExecutor(jobs(4)) as pool:
        objects = list(pool.map(compile_one, SOURCES))
        mains = list(pool.map(compile_one, programs))
    for program, main in zip(programs, mains):
        result = str(BUILD / program.stem)
        subprocess.run(
            [compiler, *FLAGS, main, *objects, "-lm", "-o", result], check=True
        )
    return [BUILD / program.stem for program in programs]


DOCUMENTS = sorted((HERE / "documents").iterdir())
SAFE = {
    "ASAN_OPTIONS": "max_allocation_size_mb=700:allocator_may_return_null=1"
    ":hard_rss_limit_mb=2000"
}


def programs(name: str) -> list[tuple[list[str], str | None]]:
    """The runs of a suite: a command and the cases for its standard input."""
    tool = str(BUILD / name)
    if name == "feed":
        return [([tool], None)]
    if name == "random":
        return [([tool, str(1 + 60 * at), "60"], None) for at in range(4)]
    if name == "steps":
        return [([tool, str(CASES / name)], None) for name in STEPS]
    if name in ("ods_formats", "ods_formulas"):
        return [([tool], (CASES / f"{name}.txt").read_text())]
    if name == "files":
        # The two Calc files rely on saved answers for unknown formulas.
        # The Excel file includes live color scales, bars and icons.
        unsafe = {"full-libreoffice.ods", "names-libreoffice.ods", "full.xlsx"}
        return [
            ([tool, str(document), "--refuse-gnumeric"]
             if ending == "gnumeric" and document.name in unsafe else
             [tool, str(document), str(BUILD / f"{document.name}.{ending}"), ending], None)
            for document in DOCUMENTS
            for ending in ("gnumeric", "ods")
        ]
    if name == "damaged":
        kinds = [
            [str(one) for one in DOCUMENTS if one.suffix == end and test(one)]
            for end, test in (
                (".xlsx", lambda one: True),
                (".gnumeric", lambda one: True),
                (".ods", lambda one: "libre" in one.name),
                (".ods", lambda one: "libre" not in one.name),
            )
        ]
        return [
            ([tool, str(1 + at * 1000000), "1500", *kind], None)
            for at, kind in enumerate(kinds)
        ]
    if name == "hostile":
        files = hostile.write(BUILD / "hostile")
        return [([str(BUILD / "damaged"), "0", "0", str(one)], None) for one in files]
    return [([sys.executable, str(HERE / "compare_xml.py"), str(BUILD / "xml")], None)]


STEPS = (
    "kept.txt follow.txt limits.txt distributions.txt finance.txt duplicate.txt arrays.txt "
    "reference_edits.txt reference_edges.txt"
).split()
SUITES = "random feed steps ods_formats ods_formulas files damaged hostile xml".split()


def run(job: tuple[list[str], str | None]) -> tuple[bool, str]:
    command, cases = job
    try:
        done = subprocess.run(
            command,
            input=cases or "",
            capture_output=True,
            text=True,
            errors="replace",
            env={**os.environ, **SAFE},
            timeout=60,
        )
    except subprocess.TimeoutExpired:
        return False, " ".join(command[1:4]) + " takes too long"
    lines = (done.stderr or done.stdout).strip().split("\n")
    good = done.returncode == 0 and not lines[-1].startswith("0 of 0")
    text = lines[-1:] if good else [" ".join(command[1:3]), *lines[:12]]
    return good, "\n  ".join(text)[:2000]


def main() -> int:
    names = sys.argv[1:] or SUITES
    tools = {"damaged" if name == "hostile" else name for name in names}
    build([HERE / f"{name}.c" for name in sorted(tools)])
    failed = 0
    for name in names:
        with concurrent.futures.ThreadPoolExecutor(jobs(4)) as pool:
            results = list(pool.map(run, programs(name)))
        bad = [text for good, text in results if not good]
        failed += len(bad)
        print(f"{name}: {len(results) - len(bad)} of {len(results)} runs passed")
        for text in bad or ([] if name in ("files", "hostile") else [one for _, one in results]):
            print("  " + text)
    return failed != 0


if __name__ == "__main__":
    raise SystemExit(main())
