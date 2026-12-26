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
book.setCell(0, 0, 1, "2");
book.setCell(0, 1, 1, "=B1*3");
book.setCell(0, 2, 1, "=MULTIPLE.OPERATIONS(B2,B1,7)");
book.setCell(0, 3, 1, "=DIMCIRC(10,0.01)");
book.setCell(0, 4, 1, "=ROUND(ERF(1),4)");
console.log(book.cellDisplay(0, 1, 1), book.cellDisplay(0, 2, 1), book.cellDisplay(0, 3, 1), book.cellDisplay(0, 4, 1));
book.free();
