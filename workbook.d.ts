// Generated from the ZX01 image descriptor table.
export interface Workbook {
  free: () => void;
  revision: () => number;
  importOmissions: () => string[];
  unsupportedFunctions: () => string[];
  sheetLayout: (arg0: number, arg1: number) => SheetLayout | null;
  sheetCount: () => number;
  sheetName: (arg0: number) => string;
  sheetVisible: (arg0: number) => boolean;
  setSheetVisible: (arg0: number, arg1: boolean) => boolean;
  addSheet: (arg0: string) => boolean;
  renameSheet: (arg0: number, arg1: string) => boolean;
  duplicateSheet: (arg0: number, arg1: string) => boolean;
  moveSheet: (arg0: number, arg1: number) => boolean;
  deleteSheet: (arg0: number) => boolean;
  setSheetTabColor: (arg0: number, arg1: number) => boolean;
  sheetTabColor: (arg0: number) => TabColor | null;
  rows: (arg0: number) => number;
  columns: (arg0: number) => number;
  cellCount: () => number;
  cellText: (arg0: number, arg1: number, arg2: number) => string;
  cellDisplay: (arg0: number, arg1: number, arg2: number) => string;
  cellValue: (arg0: number, arg1: number, arg2: number) => CellValue;
  setCell: (arg0: number, arg1: number, arg2: number, arg3: string) => boolean;
  setArray: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: number,
    arg4: number,
    arg5: string
  ) => boolean;
  setName: (arg0: string, arg1: string | null, arg2?: number) => boolean;
  evaluate: () => void;
  evaluateChanged: (arg0: number) => void;
  editStructure: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: boolean,
    arg4: boolean
  ) => boolean;
  rowHidden: (arg0: number, arg1: number) => boolean;
  colHidden: (arg0: number, arg1: number) => boolean;
  setRowsHidden: (arg0: number, arg1: number, arg2: number, arg3: boolean) => boolean;
  setColumnsHidden: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: boolean
  ) => boolean;
  colWidth: (arg0: number, arg1: number) => number;
  rowHeight: (arg0: number, arg1: number) => number;
  setColumnWidth: (arg0: number, arg1: number, arg2: number, arg3: number) => boolean;
  setRowHeight: (arg0: number, arg1: number, arg2: number, arg3: number) => boolean;
  colDistancePts: (arg0: number, arg1: number, arg2: number) => number;
  rowDistancePts: (arg0: number, arg1: number, arg2: number) => number;
  cellMerge: (arg0: number, arg1: number, arg2: number) => MergeRange | null;
  cellStyle: (arg0: number, arg1: number, arg2: number) => CellStyle | null;
  styleRange: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: number,
    arg4: number,
    arg5: number,
    arg6: number,
    arg7: boolean
  ) => boolean;
  formatRange: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: number,
    arg4: number,
    arg5: number
  ) => boolean;
  getObjects: (arg0: number) => SheetObject[];
  setObjects: (arg0: number, arg1: SheetObject[]) => boolean;
  copyRange: (
    arg0: number,
    arg1: number,
    arg2: number,
    arg3: number,
    arg4: number
  ) => Clipboard | null;
  pasteRange: (arg0: number, arg1: number, arg2: number, arg3: Clipboard) => boolean;
  snapshot: () => Snapshot | null;
  restore: (arg0: Snapshot) => boolean;
  csvText: (arg0?: number) => string | null;
  fileBytes: (arg0: string) => Uint8Array | null;
  chartCount: (arg0: number) => number;
  chart: (arg0: number, arg1: number) => SheetChart | null;
}

export interface SheetLayout {
  id: number;
  features: string[];
  cells: CellPosition[];
  styles: MergeRange[];
  merges: MergeRange[];
  rows: AxisSpan[];
  columns: AxisSpan[];
  defaultWidth: number;
  defaultHeight: number;
}

export interface CellPosition {
  row: number;
  column: number;
}

export interface AxisSpan {
  first: number;
  last: number;
  points: number;
  hidden: boolean;
}

export interface TabColor {
  bgRgba: number;
  fgRgba: number;
  hasBg: boolean;
  hasFg: boolean;
}

export type CellValue = number | string | boolean | null | CellError;

export interface CellError {
  error: string;
}

export interface MergeRange {
  startRow: number;
  startCol: number;
  endRow: number;
  endCol: number;
}

export interface CellStyle {
  dataBarRgba: number;
  dataBarStart: number;
  dataBarEnd: number;
  iconSet: string;
  iconIndex: number;
  hideValue: boolean;
  bgRgba: number;
  fgRgba: number;
  hasBg: boolean;
  hasFg: boolean;
  bold: boolean;
  italic: boolean;
  underline: boolean;
  strike: boolean;
  alignH: number;
  alignV: number;
  indent: number;
  script: number;
  wrap: boolean;
  fontSize: number;
  fontName: string;
  format: string;
  borderTopRgba: number;
  borderBottomRgba: number;
  borderLeftRgba: number;
  borderRightRgba: number;
  borderTopWidth: number;
  borderBottomWidth: number;
  borderLeftWidth: number;
  borderRightWidth: number;
  /** Double-line edges, with top, bottom, left and right in bits 0 through 3. */
  doubleBorders: number;
}

export interface SheetObject {
  kind: number;
  row: number;
  column: number;
  endRow: number;
  endColumn: number;
  value: number;
  label: string;
  source?: string;
  nativeIndex?: number;
}

export interface Clipboard {
  rows: () => number;
  columns: () => number;
  release: () => void;
}

export interface Snapshot {
  cells: () => number;
  uri: () => string;
  release: () => void;
}

export interface SheetChart {
  left: number;
  top: number;
  right: number;
  bottom: number;
  title: string;
  legend: string;
  axes: ChartAxis[];
  plots: ChartPlot[];
}

export interface ChartAxis {
  name: string;
  title: string;
  minimum: number | null;
  maximum: number | null;
  step: number | null;
  logarithmic: boolean;
  reversed: boolean;
  hidden: boolean;
  grid: boolean;
  format: string;
}

export interface ChartPlot {
  geography?: string;
  underflow?: number;
  overflow?: number;
  aggregate?: boolean;
  binWidth?: number;
  binCount?: number;
  leftClosed?: boolean;
  inclusiveQuartiles?: boolean;
  kind: string;
  grouping: string;
  second: boolean;
  varied: boolean;
  filled: boolean;
  gap: number;
  overlap: number;
  hole: number;
  angle: number;
  series: ChartSeries[];
}

export interface ChartSeries {
  name: string;
  color: string;
  points: ChartPoint[];
  labels: string[];
  x: (number | null)[];
  values: (number | null)[];
  sizes: (number | null)[];
  line: boolean;
  markers: boolean;
  smooth: boolean;
  width: number;
  showValues: boolean;
  trend: string;
}

export interface ChartPoint {
  index: number;
  color: string;
}

export declare function openWorkbook(
  arg0: Uint8Array | number[],
  arg1?: string
): Workbook;

export declare function createWorkbook(): Workbook | null;
