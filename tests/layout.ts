import { createWorkbook } from "ziran/spreadsheet/workbook";

const book = createWorkbook()!;
book.setCell(0, 1000000, 16383, "7");
book.formatRange(0, 5, 2, 7, 4, 522);
book.formatRange(0, 1, 0, 1, 2, 513);
book.setRowsHidden(0, 12, 33, true);
book.setColumnWidth(0, 2, 4, 120);
const layout = book.sheetLayout(0, 5);
if (
  !layout ||
  layout.features.length !== 0 ||
  layout.cells.length !== 1 ||
  layout.cells[0].row !== 1000000 ||
  layout.cells[0].column !== 16383 ||
  layout.styles[0].startRow !== 5 ||
  layout.styles[0].endCol !== 4 ||
  layout.merges[0].endCol !== 2 ||
  !layout.rows[0].hidden ||
  layout.rows[0].last !== 33 ||
  layout.columns[0].points !== 90 ||
  book.sheetLayout(0, 4) !== null ||
  book.sheetLayout(1, 5) !== null
) {
  throw new Error("Incomplete sparse layout or missing limit");
}
book.setArray(0, 10, 0, 11, 0, "={1;2}");
if (!book.sheetLayout(0, 10)?.features.includes("arrayFormula")) {
  throw new Error("Sparse layout missed array relationship");
}
book.free();
console.log("Sparse layout passed");

const plain = createWorkbook()!;
plain.setName("Sheet_Title", `="${plain.sheetName(0)}"`, 0);
plain.setName("Print_Area", "=#REF!", 0);
if (plain.sheetLayout(0, 2)?.features.length !== 0) {
  throw new Error("Default print metadata on a plain sheet");
}
plain.setCell(0, 0, 0, "=Sheet_Title");
if (!plain.sheetLayout(0, 2)?.features.includes("definedNames")) {
  throw new Error("Used sheet title would be lost");
}
plain.setCell(0, 0, 0, "1");
plain.setName("Print_Area", "=A1:B2", 0);
if (!plain.sheetLayout(0, 2)?.features.includes("definedNames")) {
  throw new Error("Explicit print area would be lost");
}
plain.free();

const sections = createWorkbook()!;
for (let i = 299; i >= 0; i--) {
  sections.formatRange(0, i * 2, 1, i * 2, 3, 513);
}
const report = sections.sheetLayout(0, 300);
if (!report || report.merges.length !== 300) {
  throw new Error("Incomplete merged sections");
}
for (let i = 0; i < 300; i++) {
  if (report.merges[i].startRow !== i * 2 || report.merges[i].endCol !== 3) {
    throw new Error("Merged sections out of order");
  }
}
sections.free();
