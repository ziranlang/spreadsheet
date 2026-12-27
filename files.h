#ifndef ZIRAN_SPREADSHEET_FILES_H
#define ZIRAN_SPREADSHEET_FILES_H

/* Shared by the readers and writers of file formats. */

#include "store.h"
#include "xml.h"

/* A reader fills a document that starts without sheets. */
typedef struct {
  Workbook *book;
  /* Why reading failed. */
  const char *problem;
  int32_t cells;
  /* What WORKBOOK_BYTES limits. */
  uint64_t bytes;
  struct TableBinding *bindings;
} Loader;

/* Names of .gnumeric files, also used for WorkbookLook.rules and object elements. */
enum { GNUMERIC = 1, PIVOT_XML = 100, VISUAL_XML = 101, FILTER_XML = 102, TABLE_XML = 103 };
#define TABLE_NAMESPACE "https://ziran-lang.org/spreadsheet/tables/1"
void put_tables(XmlText *out, const Workbook *book, const Sheet *sheet);
void read_tables(Loader *loader, Sheet *sheet, XmlReader *xml);
void restore_table_bindings(Loader *loader);
#define FILTER_NAMESPACE "https://ziran-lang.org/spreadsheet/filters/1"
#define VISUAL_NAMESPACE "https://ziran-lang.org/spreadsheet/visuals/1"
void put_visuals(XmlText *out, const Sheet *sheet);
void read_visuals(Loader *loader, Sheet *sheet, XmlReader *xml);

#define PIVOT_NAMESPACE "https://ziran-lang.org/spreadsheet/pivots/1"

void put_pivots(XmlText *out, const Sheet *sheet);
void read_pivots(Loader *loader, Sheet *sheet, XmlReader *xml);

extern const XmlSpace gnumeric_spaces[];

bool workbook_read_gnumeric(Loader *loader, const char *text, size_t length);
bool workbook_write_gnumeric(Workbook *book, XmlText *out);
/* The namespaces that .gnumeric files declare. */
extern const XmlSpace gnumeric_spaces[];
/* Whether elements from another file can stand in a .gnumeric file as they are. */
bool gnumeric_readable(Workbook *book, const char *elements);
/* Reads elements that were kept as text. The reader starts inside of them. */
void gnumeric_open(XmlReader *reader, XmlText *store, const char *elements);

/* Whether the document may take so many bytes more. */
bool loader_room(Loader *loader, uint64_t bytes);
/* Puts a cell into a sheet that is being read. Takes FORMULA over. */
bool loader_cell(Loader *loader, Sheet *sheet, int32_t row, int32_t column,
                 const Value *value, Formula *formula, const ArrayPart *part);
bool loader_array(Loader *loader, Sheet *sheet, const WorkbookArea *area,
                  Formula *formula);
bool loader_name(Loader *loader, const char *name, int32_t home, Formula *formula);
/* A name that no sheet has yet, made from the wanted one. */
const char *loader_sheet_name(Loader *loader, const char *name);

typedef struct {
  Paint *items;
  int32_t count, room;
} Paints;

bool loader_paint(Loader *loader, Paints *paints, const WorkbookArea *area,
                  const WorkbookLook *look);

/* How a sheet is printed. */
typedef struct {
  /* Top, bottom, left, right, header and footer, in points. */
  double margins[6];
  bool fits, landscape, across, centered, middle, lines, titles, gray, draft, no_notes;
  /* In parts of a hundred, or onto this many pages. */
  int64_t scale, wide, high;
  /* As in iso_a4. */
  const char *paper;
  /* Left, middle and right of the header and the footer with fields such as &[PAGE]. */
  const char *headings[6];
  /* <gnm:vPageBreaks> and <gnm:hPageBreaks>. */
  XmlText breaks;
} Printing;

/* The usual margins. */
void printing_start(Printing *printing);
void gnumeric_put_printing(XmlText *out, const Printing *printing);
void gnumeric_read_printing(Workbook *book, XmlReader *xml, Printing *printing);

/* Formulas that several cells of a sheet share, by the number the file gives them. */
typedef struct {
  int64_t id;
  Formula *formula;
} SharedFormula;

typedef struct {
  SharedFormula *items;
  int32_t count, room;
} SharedFormulas;

Formula *shared_find(const SharedFormulas *shared, int64_t id);
bool shared_add(Loader *loader, SharedFormulas *shared, int64_t id, Formula *formula);
void shared_drop(SharedFormulas *shared);

/* The formula, or one that keeps its text when nobody can read it. */
Formula *loader_formula(Loader *loader, const char *text, size_t length, int32_t row,
                        int32_t column, bool array);

/* A change for the looks of some areas once the cells have theirs. */
typedef struct {
  /* Lower numbers come first. */
  int64_t order;
  const char *areas, *rules;
} Rule;

typedef struct {
  Rule *items;
  int32_t count, room;
} Rules;

/* AREAS is a list such as "A1:B2 D4" that belongs to the document. */
void rules_add(Loader *loader, Rules *rules, int64_t order, const char *areas,
               const XmlText *text);
/* Reads the next area of such a list. NULL at its end. */
const char *next_area(const char *text, WorkbookArea *area);
void loader_paint_cell(Loader *loader, Paints *paints, int32_t row, int32_t column,
                       const WorkbookLook *look);
/* Gives a sheet its looks: first the painted areas, then the rules. */
void loader_looks(Loader *loader, Sheet *sheet, const Paints *paints,
                  const Rules *rules);

/* How many rows a sheet has in a file, at least 1,048,576. */
int32_t file_rows(Workbook *book, int32_t sheet);
/* Calls VISIT for areas that together cover the first ROWS rows of what has a look.
 * Runs that look the same in several bands come as one. */
typedef void (*RegionVisit)(void *state, const WorkbookArea *area,
                            const WorkbookLook *look);
bool look_regions(Workbook *book, const Looks *looks, int32_t rows, RegionVisit visit,
                  void *state);

/* Reads A1 or A1:B2, with dollar signs or without. */
bool read_area(const char *text, WorkbookArea *area);
/* A change for workbook_change_looks: the same look with STATE as its rules. */
const WorkbookLook *look_with_rules(Workbook *book, const void *state,
                                    const WorkbookLook *look);
void put_area(XmlText *out, const WorkbookArea *area);

/* .gnumeric files write a color as FFFF:8080:0 and put a backslash before special
 * characters in the texts of formulas. */
void gnumeric_color(XmlText *out, const char *name, uint32_t color);
void gnumeric_formula(XmlText *out, const char *text, size_t length);
/* The opposite. Replaces what is in OUT. */
void gnumeric_plain_formula(const char *text, size_t length, XmlText *out);
/* The element of a new object of the editor. */
const char *gnumeric_object_element(int kind);
/* <gnm:StyleBorder> with the lines a look has. */
void gnumeric_borders(XmlText *out, const WorkbookLook *look);
void gnumeric_flag(XmlText *out, const char *name, bool value);

/* What a condition changes, as <gnm:Style>. */
enum {
  CHANGE_FONT = 1,
  CHANGE_SIZE = 2,
  CHANGE_BOLD = 4,
  CHANGE_ITALIC = 8,
  CHANGE_UNDERLINE = 16,
  CHANGE_STRIKE = 32,
  CHANGE_SCRIPT = 64,
  CHANGE_INK = 128,
  CHANGE_FILL = 256,
  CHANGE_BORDERS = 512,
  CHANGE_FORMAT = 1024
};

void gnumeric_put_changes(XmlText *out, const WorkbookLook *look, unsigned changes);
/* Reads <gnm:Style>, whose first tag was just read, over LOOK. Returns what it changes.
 */
unsigned gnumeric_read_changes(Workbook *book, XmlReader *xml, WorkbookLook *look);
/* Where a sheet is scrolled to. FROZEN is the corner of the rows and columns that stay
 * in view and REST the first cell behind them, or both are NULL. */
void gnumeric_put_view(XmlText *out, const WorkbookArea *corner,
                       const WorkbookArea *frozen, const WorkbookArea *rest);
typedef struct DateGroup {
  struct DateGroup *next;
  double start, end;
} DateGroup;
typedef struct FilterChoice {
  struct FilterChoice *next;
  const char *value;
  bool numeric;
} FilterChoice;
typedef struct {
  FilterChoice *first, *last;
  DateGroup *dates;
  const char *kind, *set;
  int64_t target;
  int64_t index;
  const char *op[2], *value[2];
  bool numeric[2], both, blanks, bucket, top, items, literal;
  double count;
} FilterField;

bool filter_period(const char *kind, bool clock);
bool filter_extension(XmlText *out, XmlReader *xml, int width);
bool filter_choice(Workbook *book, FilterField *field, const char *value, bool numeric);
extern const char *const filter_ops[6][3];
void gnumeric_put_field(XmlText *out, const FilterField *field);
void gnumeric_put_filter(XmlText *out, const WorkbookArea *area, const XmlText *fields, bool partial);
/* A link to an ADDRESS, a PLACE in it or, without an address, in this document. Writes
 * nothing when both are missing. */
void gnumeric_put_link(XmlText *out, const char *address, const char *place,
                       const char *tip);

/* A condition as .xlsx files describe it, for those that have no formula. TYPE is a
 * word of ECMA-376 part 1, 18.18.12. */
typedef struct {
  const char *type;
  int64_t rank;
  bool percent, bottom, above, equal, spread;
} Condition;

/* .gnumeric files number the comparisons: between, not between, =, <>, >, <, >= and <=.
 * 8 takes any formula. */
enum { CONDITION_FORMULA = 8 };

/* Writes <gnm:Condition> for the areas of a list, or nothing without the formulas it
 * needs. They start with "=" and count from the cell BASE. CHANGES is a <gnm:Style>. */
void gnumeric_put_condition(Loader *loader, XmlText *out, int code,
                            const char *const formulas[2], const Condition *condition,
                            const char *areas, const WorkbookArea *base,
                            const char *changes);

/* What may be typed into cells. TYPE, COMPARE and ALARM are the ends of the words of
 * .gnumeric files. */
typedef struct {
  const char *type, *compare, *alarm;
  /* Empty cells are right, and a list is offered. */
  bool blank, list;
  const char *title, *message, *hint_title, *hint;
  /* They start with "=" and count from the first cell. */
  const char *formulas[2];
} Check;

void gnumeric_put_check(Loader *loader, XmlText *out, const Check *check,
                        const WorkbookArea *first);

/* The rows and columns of the sheet that references in rules wrap around. */
const char *workbook_rule_grid(Workbook *book, const char *rules, int32_t top,
                               int32_t left, int32_t rows, int32_t columns);

enum { RULE_ROWS = 1048576, RULE_COLUMNS = WORKBOOK_COLUMNS };

/* <gnm:NAME> with a formula that starts with "=", counted from A1 in place of ROW and
 * COLUMN. False when it is not a formula. */
bool gnumeric_expression(Loader *loader, XmlText *out, const char *name,
                         const char *text, size_t length, int32_t row, int32_t column);

/* Adds a formula of a .xlsx file in the way that formula_parse reads it, without a
 * leading "=". */
void xlsx_plain_formula(XmlText *out, const char *text, size_t length);

/* A ZIP archive of XML files. One of them is open at a time. */
typedef struct {
  Loader *loader;
  Workbook *book;
  struct ZiranZip *zip;
  unsigned char *bytes;
  size_t length;
  XmlReader *xml;
} Package;

bool package_start(Package *package, Loader *loader, const unsigned char *bytes,
                   size_t length);
void package_finish(Package *package);
/* Starts to read a file and stands inside its first element. False when it is missing
 * or not sound. */
bool package_open(Package *package, const char *name, const XmlSpace *spaces);
/* The bytes of a file, which the caller frees, or NULL. The open one stays open. */
unsigned char *package_read(Package *package, const char *name, size_t *length);
bool package_has(const Package *package, const char *name);

/* Pictures of a document, each stored once under the name that objects use. They stand
 * at the end of a .gnumeric file. */
typedef struct {
  /* What it holds, as in image/png. */
  const char *name, *kind;
} Picture;

typedef struct {
  Picture *items;
  int32_t count, room;
  XmlText text;
} Pictures;

/* Adds a picture. NULL for kinds that .gnumeric files do not know. */
const Picture *picture_add(Workbook *book, Pictures *pictures, const char *name,
                           const unsigned char *bytes, size_t length);
/* An object that shows a picture. PLACE has the attributes that say where it stands,
 * CUT the parts that are cut off at the top, bottom, left and right. */
void picture_put(XmlText *out, const Picture *picture, const char *place,
                 const double cut[4]);
void pictures_finish(Workbook *book, Pictures *pictures);
/* The bytes that the text of a picture stands for, for the caller to free. */
unsigned char *picture_decode(const char *text, size_t length, size_t *size);
/* The usual ending of such a file, or NULL for others. */
const char *picture_kind_of(const unsigned char *bytes, size_t length);
/* The size a picture has on paper, in points. False when it does not say. */
bool picture_size(const unsigned char *bytes, size_t length, double size[2]);

/* A chart whose file is read once the open one is finished. */
typedef struct {
  const char *part, *place;
  int32_t object;
} Frame;

/* The objects of a sheet while it is read. */
typedef struct {
  WorkbookObject *items;
  int32_t count, room;
  Frame *frames;
  int32_t frame_count, frame_room;
} Drawings;

/* Where something stands: from an offset in one cell to one in another, or with a size.
 * Without cells the offset counts from the start of the sheet. All in points. */
typedef struct {
  /* Whether the first cell, the last one and a size are there. */
  bool from, to, size;
  int32_t row, column, last_row, last_column;
  double left, top, right, bottom;
  double width, height;
} Anchor;

/* FORM is a word such as rect, ellipse or line. PICTURE and CHART name files of the
 * package. Zero colors stand for the usual ones. */
typedef struct {
  const char *name, *form, *picture, *chart;
  const Picture *rendered;
  /* An element of a .gnumeric file without its place. */
  const char *element;
  /* A control of a form: its kind, value, label, source and other attributes. */
  const WorkbookObject *control;
  /* Parts of a picture, or lengths that count in its own size. */
  double cut[4], clip[4];
  uint32_t fill, line;
  bool no_fill, no_line, arrow_start, arrow_end, flip_across, flip_down, no_print;
  double width;
  XmlText text;
} Shape;

const Picture *picture_transform(Package *package, Pictures *pictures,
                                 const Shape *shape, Anchor *box, double degrees);

/* The row or column that lies so many points from the start of a sheet, and how much of
 * it comes before that. */
int32_t place_at(const Workbook *book, int32_t sheet, bool rows, double points,
                 double *part);
bool drawings_add(Workbook *book, Drawings *drawings, const WorkbookObject *object);
void shape_add(Package *package, int32_t sheet, Drawings *drawings, Pictures *pictures,
               const Shape *shape, const Anchor *anchor);
void note_add(Workbook *book, Drawings *drawings, const WorkbookArea *area,
              const char *author, const char *text, size_t length);
/* Gives the sheet its objects. Charts of a kind that is not known leave their place. */
void drawings_finish(Workbook *book, Sheet *sheet, Drawings *drawings);
/* Adds what .gnumeric files say about the look of the bytes from START to END of a
 * text. CHANGES are those that count. */
void gnumeric_put_marks(XmlText *marks, const WorkbookLook *look, unsigned changes,
                        size_t start, size_t end);

unsigned char *workbook_write_xlsx(Workbook *book, size_t *length);
bool xlsx_reproducible(Workbook *book, const unsigned char *bytes, size_t length);
bool workbook_read_xlsx(Loader *loader, Package *package);
bool workbook_read_ods(Loader *loader, Package *package);
/* Text as a formula has it: in quotation marks, with those inside doubled. */
void put_quoted(XmlText *out, const char *text, size_t length);

#endif
