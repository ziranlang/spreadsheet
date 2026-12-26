/* Uses a workbook as an editor does. Every line it prints names something that is wrong,
 * the last one says "end". values.py fills in the documents. */

import {
  createWorkbook,
  openWorkbook,
  type Workbook
} from "ziran/spreadsheet/workbook";

const documents: Record<string, Uint8Array> = {};
let checked = 0;

function same(name: string, value: unknown, wanted: unknown): void {
  const text = JSON.stringify(value);
  checked++;
  if (text !== JSON.stringify(wanted)) {
    console.log(`${name}: ${text}, not ${JSON.stringify(wanted)}`);
  }
}

function shown(book: Workbook, sheet: number, rows: number, columns: number): string[] {
  const lines: string[] = [];
  for (let row = 0; row < rows; row++) {
    const cells: string[] = [];
    for (let column = 0; column < columns; column++) {
      cells.push(book.cellDisplay(sheet, row, column));
    }
    lines.push(cells.join("|"));
  }
  return lines;
}

function edits(): void {
  const book = createWorkbook()!;
  same("sheets", [book.sheetCount(), book.sheetName(0)], [1, "Sheet1"]);
  const table = [
    ["Tea", "3.5", "=B1*2"],
    ["Milk", "1.25", "=B2*2"],
    ["All", "=SUM(B1:B2)", "=SUM(C1:C2)"]
  ];
  table.forEach((line, row) =>
    line.forEach((text, column) => book.setCell(0, row, column, text))
  );
  same("table", shown(book, 0, 3, 3), [
    "Tea|3.50|7",
    "Milk|1.25|2.50",
    "All|4.75|9.50"
  ]);
  const before = book.snapshot()!;
  book.editStructure(0, 1, 1, true, true);
  same("inserted", book.cellText(0, 3, 1), "=SUM(B1:B3)");
  book.setCell(0, 1, 1, "10");
  same("in between", book.cellDisplay(0, 3, 1), "14.75");
  book.restore(before);
  same(
    "undone",
    [book.cellText(0, 2, 1), book.cellDisplay(0, 2, 1)],
    ["=SUM(B1:B2)", "4.75"]
  );
  const clip = book.copyRange(0, 0, 2, 2, 2)!;
  book.pasteRange(0, 0, 4, clip);
  same("pasted", book.cellText(0, 0, 4), "=D1*2");
  book.addSheet("Other sheet");
  book.setCell(1, 0, 0, "=Sheet1!B3+1");
  book.renameSheet(0, "Shop");
  same(
    "renamed",
    [book.cellText(1, 0, 0), book.cellValue(1, 0, 0)],
    ["=Shop!B3+1", 5.75]
  );
  book.setName("Price", "=Shop!$B$1");
  book.setCell(1, 1, 0, "=Price*10");
  same("name", book.cellValue(1, 1, 0), 35);
  book.setCell(1, 2, 0, "=1/0");
  same("error", book.cellValue(1, 2, 0), { error: "#DIV/0!" });
  book.setCell(1, 3, 0, "=DDE(1,2,3)");
  same("unsupported functions", book.unsupportedFunctions(), ["DDE"]);
  same(
    "not there yet",
    [book.cellText(1, 3, 0), book.cellDisplay(1, 3, 0)],
    ["=DDE(1,2,3)", "#UNSUPPORTED!"]
  );
  book.free();
}

function text(content: string): Uint8Array {
  const bytes = new Uint8Array(content.length);
  for (let at = 0; at < content.length; at++) {
    bytes[at] = content.charCodeAt(at);
  }
  return bytes;
}

function csv(): void {
  const source = 'Item,Price\n"Tea, green",3.5\n"Say ""hi""",=B2*2\n007,TRUE\n';
  const book = openWorkbook(text(source), "shop.csv");
  same("CSV", shown(book, 0, 4, 2), [
    "Item|Price",
    "Tea, green|3.50",
    'Say "hi"|7',
    "7|TRUE"
  ]);
  same("CSV sheet", book.sheetName(0), "shop.csv");
  const bytes = book.fileBytes("copy.csv")!;
  let saved = "";
  for (let at = 0; at < bytes.length; at++) {
    saved += String.fromCharCode(bytes[at]);
  }
  same("CSV saved", saved, 'Item,Price\n"Tea, green",3.5\n"Say ""hi""",7\n7,TRUE\n');
  same("unknown format", book.fileBytes("copy.doc"), null);
}

function refused(name: string, bytes: Uint8Array): string {
  try {
    openWorkbook(bytes, name);
    return "opened";
  } catch (error) {
    return (error as Error).message;
  }
}

function broken(): void {
  same(
    "empty file",
    refused("a.xlsx", new Uint8Array(0)),
    "The file is not a workbook"
  );
  same("other file", refused("a.ods", text("Hello")), "The file is not a workbook");
  const whole = documents["charts.xlsx"];
  same(
    "half a file",
    refused("a.xlsx", whole.subarray(0, whole.length >> 1)) !== "opened",
    true
  );
}

function charts(): void {
  const first: string[] = [];
  for (const kind of ["xlsx", "gnumeric", "ods"]) {
    const opened = openWorkbook(documents["charts.xlsx"], "charts.xlsx");
    const book =
      kind === "xlsx"
        ? opened
        : openWorkbook(opened.fileBytes("x." + kind)!, "x." + kind);
    const lines: string[] = [];
    for (let sheet = 0; sheet < book.sheetCount(); sheet++) {
      for (let at = 0; at < book.chartCount(sheet); at++) {
        const chart = book.chart(sheet, at)!;
        const series = chart.plots.flatMap((plot) => plot.series);
        lines.push(
          [
            chart.title,
            chart.plots.map((plot) => plot.kind + "/" + plot.grouping).join("+"),
            chart.legend,
            series.map((one) => `${one.name}:${one.values.join(",")}`).join(";")
          ].join(" | ")
        );
      }
    }
    if (kind === "xlsx") {
      first.push(...lines);
      console.log("CHARTS " + JSON.stringify(lines));
    } else {
      same("charts in ." + kind, lines, first);
    }
  }
}

function objects(): void {
  const book = openWorkbook(documents["objects.gnumeric"], "objects.gnumeric");
  const before = book.getObjects(0);
  same("objects", before.length > 0, true);
  same("objects set", book.setObjects(0, before), true);
  same("objects kept", book.getObjects(0), before);
  const plain = openWorkbook(documents["charts.xlsx"], "charts.xlsx");
  const count = plain.chartCount(0);
  plain.setObjects(0, plain.getObjects(0));
  same("charts beside objects", plain.chartCount(0), count);
}

// The documents come here.
edits();
csv();
broken();
charts();
objects();
console.log(`${checked} checked`);
console.log("end");
