import { createWorkbook } from "ziran/spreadsheet/workbook";

const book = createWorkbook()!;
book.setCell(0, 0, 0, "=IF(TRUE,1,DDE(1,2,3))");
book.setCell(0, 1, 0, "=DDE(1,2,3)");
book.setCell(0, 2, 0, "=IMABS(\"3+4i\")");
book.setCell(0, 3, 0, "=NT_PHI(60)");
book.setCell(0, 4, 0, "=SLOPE({3,5,7},{1,2,3})");
console.log(JSON.stringify(book.importOmissions()));
console.log(JSON.stringify(book.unsupportedFunctions()));
console.log(book.cellDisplay(0, 2, 0), book.cellDisplay(0, 3, 0), book.cellDisplay(0, 4, 0));
book.free();
