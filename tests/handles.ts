import { createWorkbook } from "ziran/spreadsheet/workbook";

function rejected(name: string, use: () => unknown): void {
  try {
    use();
  } catch {
    return;
  }
  throw new Error("accepted stale " + name);
}

const book = createWorkbook()!;
book.setCell(0, 0, 0, "17");
const old = book.snapshot()!;
const copy = book.copyRange(0, 0, 0, 0, 0)!;
old.release();
copy.release();
book.setCell(0, 0, 0, "29");
const current = book.snapshot()!;
const replacement = book.copyRange(0, 0, 0, 0, 0)!;
rejected("snapshot", () => old.cells());
rejected("snapshot URI", () => old.uri());
rejected("restore", () => book.restore(old));
rejected("snapshot release", () => old.release());
rejected("copy", () => copy.rows());
rejected("paste", () => book.pasteRange(0, 1, 0, copy));
rejected("copy release", () => copy.release());
if (!book.restore(current) || !book.pasteRange(0, 1, 0, replacement)) {
  throw new Error("lost replacement");
}
if (book.cellText(0, 1, 0) !== "29") {
  throw new Error("wrong paste");
}
book.free();
const next = createWorkbook()!;
next.setCell(0, 0, 0, "43");
const step = next.snapshot()!;
const clip = next.copyRange(0, 0, 0, 0, 0)!;
rejected("document read", () => book.cellText(0, 0, 0));
rejected("document write", () => book.setCell(0, 0, 0, "61"));
rejected("closed snapshot", () => current.release());
rejected("closed copy", () => replacement.release());
book.free();
if (next.cellText(0, 0, 0) !== "43" || !next.restore(step) || clip.rows() !== 1) {
  throw new Error("stale document changed its replacement");
}
for (let i = 0; i < 600; i++) {
  const another = next.snapshot()!;
  const copied = next.copyRange(0, 0, 0, 0, 0)!;
  if (another.cells() !== 1 || copied.columns() !== 1) {
    throw new Error("reused slot");
  }
  another.release();
  copied.release();
}
if (!next.restore(step) || clip.rows() !== 1) {
  throw new Error("lost live slots");
}
step.release();
clip.release();
next.free();
console.log("PASS released document, undo and clipboard slots");
