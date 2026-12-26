/* Editor acceptance on the replacement engine alone, with an in-memory file. */
import { createWorkbook, openWorkbook } from "ziran/spreadsheet/workbook";

function check(name: string, got: unknown, wanted: unknown): void {
  if (got !== wanted) throw new Error(`${name} got ${got}, expected ${wanted}`);
}

function reopen(filename: string): void {
  const source = createWorkbook()!;
  source.renameSheet(0, "Data");
  source.addSheet("Report");
  source.setCell(0, 0, 0, "3");
  source.setCell(0, 1, 0, "5");
  source.setCell(0, 2, 0, "7");
  source.setCell(0, 3, 0, "11");
  source.setCell(0, 4, 0, "=SUM(A1:A4)");
  source.setCell(1, 0, 0, "=Data!A5");
  check("before save", source.cellValue(1, 0, 0), 26);
  const bytes = source.fileBytes(filename)!;
  source.free();
  const book = openWorkbook(bytes, filename);
  check("reopened", book.cellValue(1, 0, 0), 26);
  const before = book.snapshot()!;
  check("delete", book.editStructure(0, 1, 1, true, false), true);
  check("range", book.cellText(0, 3, 0), "=SUM(A1:A3)");
  check("reference", book.cellText(1, 0, 0), "=Data!A4");
  check("recalculated", book.cellValue(1, 0, 0), 21);
  check("undo", book.restore(before), true);
  before.release();
  check("restored range", book.cellText(0, 4, 0), "=SUM(A1:A4)");
  check("restored reference", book.cellText(1, 0, 0), "=Data!A5");
  check("restored value", book.cellValue(1, 0, 0), 26);
  book.free();
  console.log(filename, "passed");
}

reopen("model.gnumeric");
reopen("model.ods");
