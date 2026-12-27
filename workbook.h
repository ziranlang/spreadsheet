#ifndef ZIRAN_SPREADSHEET_WORKBOOK_H
#define ZIRAN_SPREADSHEET_WORKBOOK_H

/* Spreadsheet documents in C99: sheets of cells with formulas and looks,
 * calculation, structural edits, copying, undo steps and files. Rows, columns and
 * sheets count from zero. Text is UTF-8. Nothing here depends on the ZX runtime. */

#include "../formula/engine.h"

#define WORKBOOK_ROWS FORMULA_ROWS
#define WORKBOOK_COLUMNS FORMULA_COLUMNS
#define WORKBOOK_SHEETS 256
/* What a damaged file may ask for at most. */
#define WORKBOOK_CELLS 16777216
/* The texts of all cells in a file together. */
#define WORKBOOK_BYTES 1073741824
/* The texts that all formulas of a document give together. A result beyond this is an
 * error in its cell, and the formula stays. */
#define WORKBOOK_RESULTS 268435456
#define WORKBOOK_LOOKS 65536
#define WORKBOOK_NAME_LENGTH 31

typedef struct Workbook Workbook;

/* Local time as a serial day, minutes ahead of UTC and numbers in [0, 1). Every
 * function gets STATE first and may be missing. */
typedef struct {
  void *state;
  double (*now)(void *state);
  double (*zone)(void *state, double serial);
  double (*random)(void *state);
  /* Optional ATL_LAST source. Call workbook_refresh when its tags change. */
  FormulaLastValue last_value;
} WorkbookHost;

/* Inclusive on all sides. */
typedef struct {
  int32_t top, left, bottom, right;
} WorkbookArea;

/* Line styles as in .gnumeric and .xls: 0 none, 1 thin, 2 medium, 3 dashed,
 * 4 dotted, 5 thick, 6 double, 7 hair, 8 to 13 dashes and dots. */
typedef struct {
  uint8_t style;
  uint32_t color;
} WorkbookBorder;

enum {
  WORKBOOK_TOP,
  WORKBOOK_BOTTOM,
  WORKBOOK_LEFT,
  WORKBOOK_RIGHT,
  WORKBOOK_DIAGONAL,
  WORKBOOK_REVERSE_DIAGONAL,
  WORKBOOK_BORDERS
};

enum {
  WORKBOOK_ALIGN_GENERAL = 1,
  WORKBOOK_ALIGN_LEFT = 2,
  WORKBOOK_ALIGN_RIGHT = 4,
  WORKBOOK_ALIGN_CENTER = 8,
  WORKBOOK_ALIGN_FILL = 16,
  WORKBOOK_ALIGN_JUSTIFY = 32,
  WORKBOOK_ALIGN_ACROSS = 64,
  WORKBOOK_ALIGN_DISTRIBUTED = 128
};

enum {
  WORKBOOK_VERTICAL_TOP = 1,
  WORKBOOK_VERTICAL_BOTTOM = 2,
  WORKBOOK_VERTICAL_MIDDLE = 4,
  WORKBOOK_VERTICAL_JUSTIFY = 8,
  WORKBOOK_VERTICAL_DISTRIBUTED = 16
};

/* How a cell looks. Colors are 0xRRGGBBAA. Texts belong to the document. */
typedef struct {
  /* A number format code such as General or 0.00%. */
  const char *format;
  const char *font;
  double size;
  uint32_t ink, fill, pattern_color;
  bool has_ink, has_fill;
  bool bold, italic, strike, wrap, shrink;
  /* HIDDEN keeps the formula from view in a protected sheet. */
  bool unlocked, hidden;
  uint8_t underline, pattern;
  /* 1 above the line, -1 below it. */
  int8_t script;
  uint8_t align, vertical;
  int16_t indent, rotation;
  WorkbookBorder borders[WORKBOOK_BORDERS];
  /* Conditions, checks of typed values and links as elements of a .gnumeric file, or
   * NULL. */
  const char *rules;
} WorkbookLook;

/* What lies over the cells. Kinds below WORKBOOK_NOTE are the drawings and controls of
 * the editor: rectangle, ellipse, frame, line, arrow, checkbox, radio button, button,
 * scrollbar, spin button, slider, list and combo box. */
enum {
  WORKBOOK_DRAWINGS = 13,
  WORKBOOK_NOTE = 100,
  WORKBOOK_CHART,
  WORKBOOK_PICTURE,
  WORKBOOK_OTHER
};

typedef struct {
  int kind;
  WorkbookArea area;
  double value;
  /* The text of a control or note and the area that a list shows. */
  const char *label, *source;
  /* The whole element of a .gnumeric file, or NULL. */
  const char *element;
} WorkbookObject;

/* An empty document with one sheet, or NULL without memory. HOST may be NULL. */
Workbook *workbook_create(const WorkbookHost *host);
void workbook_free(Workbook *book);
/* Grows with every change. */
uint32_t workbook_revision(const Workbook *book);

/* ------------------------------------------------------------------- sheets */

/* Lists each unsupported parsed function once, in document order. */
typedef void (*WorkbookFunctionVisit)(void *state, const char *name, size_t length);
bool workbook_unsupported_functions(Workbook *book, WorkbookFunctionVisit visit,
                                    void *state);
/* Stable feature identifiers omitted while opening the original .xlsx.
 * The list describes import, so edits and undo leave it unchanged. */
void workbook_import_omissions(const Workbook *book, WorkbookFunctionVisit visit,
                               void *state);
int32_t workbook_sheet_count(const Workbook *book);
const char *workbook_sheet_name(const Workbook *book, int32_t sheet);
bool workbook_sheet_visible(const Workbook *book, int32_t sheet);
bool workbook_show_sheet(Workbook *book, int32_t sheet, bool visible);
bool workbook_add_sheet(Workbook *book, const char *name);
bool workbook_rename_sheet(Workbook *book, int32_t sheet, const char *name);
/* The copy stands visible after its source. */
bool workbook_duplicate_sheet(Workbook *book, int32_t sheet, const char *name);
bool workbook_move_sheet(Workbook *book, int32_t sheet, int32_t destination);
bool workbook_delete_sheet(Workbook *book, int32_t sheet);
/* Zero stands for automatic colors. */
void workbook_tab_color(const Workbook *book, int32_t sheet, uint32_t *color,
                        uint32_t *text);
bool workbook_set_tab_color(Workbook *book, int32_t sheet, uint32_t color);

/* -------------------------------------------------------------------- cells */

/* Rows and columns in use, at least one. */
void workbook_extent(Workbook *book, int32_t sheet, int32_t *rows, int32_t *columns);
int32_t workbook_cell_count(const Workbook *book);
/* The calculated value. Its text lives until the document changes. */
FormulaValue workbook_value(Workbook *book, int32_t sheet, int32_t row, int32_t column);
/* These two texts live until the next call. The first is what an editor shows for
 * typing: formulas, full numbers, dates and percentages. The second is what the
 * grid shows. */
const char *workbook_cell_text(Workbook *book, int32_t sheet, int32_t row,
                               int32_t column, size_t *length);
const char *workbook_cell_display(Workbook *book, int32_t sheet, int32_t row,
                                  int32_t column, size_t *length);
/* A value for a file of plain text: reading it again gives the same value. */
const char *workbook_export_text(Workbook *book, int32_t sheet, int32_t row,
                                 int32_t column, size_t *length);
/* Stores typed text: a formula, number, date, logical value or text. Empty text
 * clears the cell. */
bool workbook_set_cell(Workbook *book, int32_t sheet, int32_t row, int32_t column,
                       const char *text, size_t length);
/* Fills an area with one array formula. */
bool workbook_set_array(Workbook *book, int32_t sheet, const WorkbookArea *area,
                        const char *text, size_t length);
/* The area of the array formula around a cell. False for any other cell. */
bool workbook_array_area(const Workbook *book, int32_t sheet, int32_t row,
                         int32_t column, WorkbookArea *area);
/* A name for a formula, such as Rate for =Data!$B$2. SHEET is -1 for the whole
 * document. NULL text removes the name. */
bool workbook_set_name(Workbook *book, const char *name, int32_t sheet,
                       const char *text, size_t length);
/* Calculates everything again at the next reading. */
void workbook_calculate(Workbook *book);
/* Calculates only formulas such as TODAY and RAND again. */
void workbook_refresh(Workbook *book);

/* --------------------------------------------------------- rows and columns */

/* Inserts COUNT rows or columns before AT, or deletes them from it. */
bool workbook_insert(Workbook *book, int32_t sheet, bool rows, int32_t at,
                     int32_t count);
bool workbook_delete(Workbook *book, int32_t sheet, bool rows, int32_t at,
                     int32_t count);
bool workbook_hidden(const Workbook *book, int32_t sheet, bool rows, int32_t at);
bool workbook_hide(Workbook *book, int32_t sheet, bool rows, int32_t first,
                   int32_t last, bool hidden);
/* In points. Zero stands for the default size. */
double workbook_size(const Workbook *book, int32_t sheet, bool rows, int32_t at);
bool workbook_set_size(Workbook *book, int32_t sheet, bool rows, int32_t first,
                       int32_t last, double points);
/* From the start of one row or column to the start of another, in points. */
double workbook_distance(const Workbook *book, int32_t sheet, bool rows, int32_t from,
                         int32_t to);

/* -------------------------------------------------------------------- looks */

/* Never NULL. */
const WorkbookLook *workbook_look(const Workbook *book, int32_t sheet, int32_t row,
                                  int32_t column);
/* Conditional overlays. Bar coordinates are fractions of the cell width.
 * Icons are zero-based, in the order defined by the named OOXML set. */
typedef struct {
  uint32_t fill, bar_color;
  double bar_start, bar_end;
  const char *icon_set;
  int32_t icon;
  bool hide_value;
} WorkbookVisual;
WorkbookVisual workbook_visual(Workbook *book, int32_t sheet, int32_t row, int32_t column);
/* The text color with what a number format such as [Red] adds. Zero for none. */
uint32_t workbook_ink(Workbook *book, int32_t sheet, int32_t row, int32_t column);
bool workbook_set_look(Workbook *book, int32_t sheet, const WorkbookArea *area,
                       const WorkbookLook *look);
/* Zero colors leave the look alone. */
bool workbook_style(Workbook *book, int32_t sheet, const WorkbookArea *area,
                    uint32_t fill, uint32_t ink, bool bold);
/* The formatting commands of an editor's toolbar, listed in commands.c. */
bool workbook_format(Workbook *book, int32_t sheet, const WorkbookArea *area,
                     int command);
/* The joined area around a cell. */
bool workbook_merged(const Workbook *book, int32_t sheet, int32_t row, int32_t column,
                     WorkbookArea *area);
bool workbook_merge(Workbook *book, int32_t sheet, const WorkbookArea *area);
bool workbook_unmerge(Workbook *book, int32_t sheet, const WorkbookArea *area);

int32_t workbook_object_count(const Workbook *book, int32_t sheet);
const WorkbookObject *workbook_object(const Workbook *book, int32_t sheet, int32_t at);
bool workbook_set_objects(Workbook *book, int32_t sheet, const WorkbookObject *objects,
                          int32_t count);
/* Where an object stands: left, top, right and bottom in points from the start of the
 * sheet. */
void workbook_object_box(const Workbook *book, int32_t sheet,
                         const WorkbookObject *object, double box[4]);

/* ------------------------------------------------------------------------- charts */

typedef enum {
  CHART_COLUMNS,
  CHART_BARS,
  CHART_LINES,
  CHART_AREAS,
  CHART_PIE,
  CHART_RING,
  CHART_SCATTER,
  CHART_BUBBLES,
  CHART_RADAR,
  CHART_STOCK,
  CHART_SURFACE,
  CHART_SURFACE_3D,
  CHART_WATERFALL,
  CHART_FUNNEL,
  CHART_HISTOGRAM,
  CHART_PARETO,
  CHART_BOX,
  CHART_TREEMAP,
  CHART_SUNBURST,
  CHART_REGION_MAP,
  CHART_KINDS
} WorkbookChartKind;

enum { CHART_PLAIN, CHART_STACKED, CHART_PERCENT };

enum { CHART_NO_LEGEND, CHART_TOP, CHART_BOTTOM, CHART_LEFT, CHART_RIGHT };

enum { CHART_PLOTS = 16, CHART_SERIES = 1024, CHART_VALUES = 65536 };

/* Colors are 0xRRGGBBAA, 0 takes the next one of the palette. */
typedef struct {
  /* Which value of its series, from 0. */
  int32_t index;
  uint32_t color;
} WorkbookPoint;

/* Formulas start with "=" and may hold constants, such as ="Costs" or ={1,2}. NULL
 * where the chart has none. */
typedef struct {
  const char *name, *labels, *x, *values, *sizes;
  uint32_t color;
  /* The line of a chart with areas or columns is their border. */
  bool line, markers, smooth, show_values, trend;
  double width;
  /* For waterfalls only, these are the explicitly marked total bars. */
  WorkbookPoint *points;
  int32_t point_count, point_room;
} WorkbookSeries;

typedef struct {
  WorkbookChartKind kind;
  uint8_t grouping;
  /* Uses the second pair of axes. */
  bool second;
  /* Each value has its own color. */
  bool varied;
  bool filled;
  /* Parts of a hundred of the width of a column. */
  double gap, overlap;
  /* The hole of a ring from 0 to 1 and where a pie starts, in degrees from the top. */
  double hole, angle;
  /* ChartEx histogram boundaries, zero selects automatic binning. */
  double bin_width, underflow, overflow;
  bool has_underflow, has_overflow, aggregate;
  const char *geography;
  int32_t bin_count;
  bool left_closed, inclusive_quartiles;
  WorkbookSeries *series;
  int32_t count, room;
} WorkbookPlot;

typedef struct {
  bool present;
  const char *title;
  /* A number format or "". */
  const char *format;
  /* NAN where the axis follows the values. */
  double minimum, maximum, step;
  bool logarithmic, reversed, hidden, grid;
} WorkbookAxis;

typedef struct {
  const char *title;
  uint8_t legend;
  /* X, Y, then the second X and Y. */
  WorkbookAxis axes[4];
  WorkbookPlot plots[CHART_PLOTS];
  int32_t count;
} WorkbookChart;

/* What the chart OBJECT shows, or NULL for a kind that is not known. */
WorkbookChart *workbook_chart(Workbook *book, const WorkbookObject *object);
void workbook_chart_free(WorkbookChart *chart);
/* The value of a formula in a chart, in memory that lasts until the next call of
 * workbook_chart_value. */
FormulaValue workbook_chart_value(Workbook *book, int32_t sheet, const char *formula);
/* Calls VISIT for each value of such a formula with what its cell shows, without those
 * of hidden rows and columns and at most CHART_VALUES times. */
typedef void (*WorkbookChartVisit)(void *state, const FormulaValue *value,
                                   const char *text, size_t length);
void workbook_chart_values(Workbook *book, int32_t sheet, const char *formula,
                           WorkbookChartVisit visit, void *state);

/* ------------------------------------------------------------------------ files */

typedef enum { WORKBOOK_GNUMERIC, WORKBOOK_ODS, WORKBOOK_XLSX } WorkbookFormat;

/* Reads a .gnumeric, .ods or .xlsx file, told apart by its content. NULL when it is
 * damaged or none of them, with the reason in PROBLEM. */
Workbook *workbook_open(const WorkbookHost *host, const unsigned char *bytes,
                        size_t length, const char **problem);
/* A new document that a program has filled counts as unchanged from here on. */
void workbook_start(Workbook *book);
/* A text in UTF-8, UTF-16 with a mark or Windows-1252 as UTF-8, for the caller to free.
 */
char *workbook_decode_text(const unsigned char *bytes, size_t length, size_t *size);
/* What stands between the columns of a text: a comma, a semicolon or a tab. */
char workbook_find_separator(const char *text, size_t length);
/* The bytes of a file for the caller to free, or NULL on failure or unsafe conversion. */
unsigned char *workbook_save(Workbook *book, WorkbookFormat format, size_t *length);

/* ------------------------------------------------------- copies and undo steps */

typedef struct WorkbookClip WorkbookClip;

WorkbookClip *workbook_copy(Workbook *book, int32_t sheet, const WorkbookArea *area);
void workbook_clip_size(const WorkbookClip *clip, int32_t *rows, int32_t *columns);
bool workbook_paste(Workbook *book, int32_t sheet, int32_t row, int32_t column,
                    const WorkbookClip *clip);
void workbook_clip_free(WorkbookClip *clip);

/* The document as it is now. Taking one costs little, whatever its size. */
typedef struct WorkbookStep WorkbookStep;

WorkbookStep *workbook_snapshot(Workbook *book);
bool workbook_restore(Workbook *book, const WorkbookStep *step);
int32_t workbook_step_cells(const WorkbookStep *step);
void workbook_step_free(Workbook *book, WorkbookStep *step);

#endif
