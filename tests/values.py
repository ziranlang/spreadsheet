"""Runs the module on ZX, interpreted, as native code and in Chromium. All engines give the
same results to the last digit for the same cases and documents. Sines in C come from another
library and differ in the last bit. workbook.ts then uses the module as an editor does.
"""

import base64
import concurrent.futures
import json
import math
import os
import pathlib
import subprocess

import run

ZIRAN = run.ROOT.parent.parent
# A caller sharing the SDK can select its compiler without relinking it.
COMPILER = pathlib.Path(os.environ.get("ZIRAN_COMPILER", ZIRAN / "ziran"))
FOLDER = run.BUILD / "engines"
ENGINES = ("zx", "native", "web")
CASES = [run.FORMULA / "tests" / "cases" / f"{name}.txt" for name in ("everyday", "chosen")]

PROGRAM = """import { createWorkbook, openWorkbook } from "ziran/spreadsheet/workbook";

const digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

function decode(text: string, size: number): Uint8Array {
  const out = new Uint8Array(size + 2);
  let at = 0;
  for (let i = 0; i < text.length; i += 4) {
    let value = 0;
    for (let j = 0; j < 4; j++) {
      value = value * 64 + digits.indexOf(text[i + j]);
    }
    out[at++] = (value >> 16) & 255;
    out[at++] = (value >> 8) & 255;
    out[at++] = value & 255;
  }
  return out.subarray(0, size);
}

function sumOf(bytes: Uint8Array): number {
  let a = 1;
  let b = 0;
  for (let at = 0; at < bytes.length; at++) {
    a = (a + bytes[at]) % 65521;
    b = (b + a) % 65521;
  }
  return b * 65536 + a;
}

const lines: string[] = [];

function calculate(cases: string): void {
  let book = createWorkbook()!;
  let body = false;
  let sheet = 0;
  for (const line of cases.split("\\n")) {
    const tab = line.indexOf("\\t");
    if (line.startsWith("sheet ")) {
      if (body) {
        book.free();
        book = createWorkbook()!;
        body = false;
      }
      sheet = book.sheetCount();
      book.addSheet(line.slice(6));
    } else if (tab > 0 && line[0] === "=") {
      body = true;
      book.setCell(0, 149, 29, line.slice(0, tab));
      const value = book.cellValue(0, 149, 29);
      if (value === null) {
        lines.push("empty");
      } else if (typeof value === "string") {
        lines.push('"' + value + '"');
      } else if (typeof value === "number") {
        lines.push(Object.is(value, -0) ? "-0" : String(value));
      } else if (typeof value === "boolean") {
        lines.push(value ? "TRUE" : "FALSE");
      } else {
        lines.push(value.error);
      }
    } else if (tab > 0 && line[0] >= "A" && line[0] <= "Z") {
      book.setCell(
        sheet,
        Number(line.slice(1, tab)) - 1,
        line.charCodeAt(0) - 65,
        line.slice(tab + 1)
      );
    }
  }
}

function save(name: string, bytes: Uint8Array): void {
  const book = openWorkbook(bytes, name);
  for (const kind of ["gnumeric", "ods"]) {
    const saved = book.fileBytes("x." + kind);
    lines.push(kind + " " + (saved === null ? "0 1" : saved.length + " " + sumOf(saved)));
  }
}

"""


def values() -> str:
    text = PROGRAM
    for cases in CASES:
        text += f"calculate({json.dumps(cases.read_text(), ensure_ascii=False)});\n"
    for document in run.DOCUMENTS:
        data, size = packed(document.name)
        text += f'save("{document.name}", decode("{data}", {size}));\n'
    return text + 'console.log(lines.join("\\n") + "\\nend");\n'


def interface() -> str:
    names = ("charts.xlsx", "objects.gnumeric")
    lines = [
        f'documents["{name}"] = decode("{packed(name)[0]}", {packed(name)[1]});'
        for name in names
    ]
    helper = PROGRAM[PROGRAM.index("const digits") : PROGRAM.index("function sumOf")]
    text = (run.HERE / "workbook.ts").read_text()
    return text.replace("// The documents come here.", helper + "\n".join(lines))


def packed(name: str) -> tuple[str, int]:
    data = (run.HERE / "documents" / name).read_bytes()
    return base64.b64encode(data + bytes(-len(data) % 3)).decode(), len(data)


def command(*words: object) -> str:
    done = subprocess.run(
        [str(word) for word in words], cwd=ZIRAN, capture_output=True, text=True
    )
    if done.returncode:
        raise RuntimeError(f"{words[:3]}: {(done.stderr or done.stdout)[-1500:]}")
    return done.stdout


def build(name: str, text: str) -> None:
    (FOLDER / "web").mkdir(parents=True, exist_ok=True)
    source = FOLDER / f"{name}.ts"
    source.write_text(text)
    command(COMPILER, "build", source, "--target", "zx", "-o", FOLDER / f"{name}.zx")


def on(engine: str, name: str) -> list[str]:
    image = FOLDER / f"{name}.zx"
    if engine == "zx":
        text = command(COMPILER, "run", image)
    elif engine == "native":
        command(COMPILER, "build", image, "--target", "native", "-o", FOLDER / name)
        text = command(FOLDER / name)
    else:
        web = FOLDER / "web" / name
        command(COMPILER, "build", image, "--target", "web", "-o", web)
        text = command("node", run.HERE / "browser.ts", web)
    lines = text.split("\n")
    return lines[: lines.index("end")] if "end" in lines else lines


def step(first: str, second: str) -> int:
    """How far two results lie apart in steps of a double, 9 for further than two."""
    if first == second:
        return 0
    try:
        a, b = float(first), float(second)
    except ValueError:
        return 9
    if a.hex() == b.hex():
        return 0
    near = math.nextafter(a, b)
    return 1 if near == b else 2 if math.nextafter(near, b) == b else 9


def compare(name: str, wanted: list[str], lines: list[str], allowed: int) -> bool:
    steps = [step(one, other) for one, other in zip(wanted, lines)]
    near = steps.count(1) + steps.count(2)
    wrong = [at for at, count in enumerate(steps) if count > allowed]
    print(
        f"{name}: {len(steps) - len(wrong)} of {len(wanted)} results are the same"
        + (f", {near} of them but for the last bit" if near else "")
    )
    if len(wanted) != len(lines):
        print(f"  received {len(lines)} results, expected {len(wanted)}")
    for at in wrong[:12]:
        print(f"  {at}: {wanted[at][:80]}, not {lines[at][:80]}")
    return not wrong and len(wanted) == len(lines)


def main() -> int:
    [tool] = run.build([run.HERE / "values.c"])
    wanted: list[str] = []
    for cases in CASES:
        wanted += command(tool, cases).split("\n")[:-1]
    wanted += command(tool, "/dev/null", *run.DOCUMENTS).split("\n")[:-1]
    names = ("values", "workbook")
    with concurrent.futures.ThreadPoolExecutor(run.jobs(3)) as pool:
        list(pool.map(build, names, (values(), interface())))
        jobs = {
            (engine, name): pool.submit(on, engine, name)
            for engine in ENGINES
            for name in names
        }
        results = {}
        good = True
        for (engine, name), job in jobs.items():
            try:
                results[engine, name] = job.result()
            except RuntimeError as error:
                print(f"{engine}: {error}")
                good = False
    first = results.get(("zx", "values"), [])
    good = compare("ZX and C", wanted, first, 2) and good
    charts = (run.CASES / "charts.txt").read_text().split("\n")[:-1]
    for engine in ENGINES:
        good = compare(f"{engine}", first, results.get((engine, "values"), []), 0) and good
        lines = results.get((engine, "workbook"), [])
        drawn = [json.loads(line[7:]) for line in lines if line.startswith("CHARTS ")]
        wrong = [line for line in lines[:-1] if not line.startswith("CHARTS ")]
        wrong += [] if drawn == [charts] else ["the charts are others: " + str(drawn)[:3000]]
        print(f"{engine}: as an editor, {lines[-1:]}, {len(wrong)} wrong")
        for line in wrong:
            print("  " + line)
        good = good and not wrong
    return not good


if __name__ == "__main__":
    raise SystemExit(main())
