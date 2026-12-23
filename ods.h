#ifndef ZIRAN_SPREADSHEET_ODS_H
#define ZIRAN_SPREADSHEET_ODS_H

/* Shared by the parts that read and write .ods files. Section numbers are those of
 * OpenDocument 1.3, part 3 for the elements and part 4 for formulas. */

#include "charts.h"

#include "../zip/build.h"

enum {
  OFFICE = 1,
  STYLE,
  TEXT,
  TABLE,
  DRAW,
  FO,
  SVG,
  NUMBER,
  CHART,
  XLINK,
  DC,
  META,
  CONFIG,
  FORM,
  SCRIPT,
  CSS_TEXT,
  /* What LibreOffice and Gnumeric add. */
  CALCEXT,
  LOEXT,
  ODS_GNUMERIC,
  /* Objects of .gnumeric files that these files have no word for. */
  ODS_OBJECT
};

extern const XmlSpace ods_spaces[];

/* -------------------------------------------------------------------- ods_looks.c */

typedef enum {
  ODS_CELLS,
  ODS_COLUMNS,
  ODS_ROWS,
  ODS_SHEETS,
  ODS_TEXTS,
  ODS_SHAPES,
  ODS_CHARTS,
  ODS_FAMILIES
} OdsFamily;

/* What a style says about a part of a chart. Words are 1 for yes, -1 for no and 0 when
 * the style is silent, numbers are NAN then. */
typedef struct {
  int8_t lines, markers, smooth, vertical, stacked, percent, logarithmic, reversed,
      shown, values, linked, linear;
  double minimum, maximum, step, gap, overlap, hole, angle;
} OdsChart;

/* What a style says beside the CHANGE_ words. */
enum {
  ODS_FILL_NONE = 1 << 11,
  ODS_WRAP = 1 << 12,
  ODS_SHRINK = 1 << 13,
  ODS_PROTECT = 1 << 14,
  ODS_ALIGN = 1 << 15,
  /* Numbers stand on the right and texts on the left, whatever the alignment is. */
  ODS_BY_VALUE = 1 << 16,
  ODS_REPEAT = 1 << 17,
  ODS_VERTICAL = 1 << 18,
  ODS_INDENT = 1 << 19,
  ODS_ROTATION = 1 << 20,
  ODS_BORDER = 1 << 21
};

typedef struct {
  const char *name, *parent, *data;
  /* The page of a sheet. */
  const char *page;
  uint8_t family;
  unsigned changes;
  WorkbookLook look;
  /* With everything from the styles it stands on, once somebody asked. */
  const WorkbookLook *whole;
  /* The width of a column or height of a row in points. */
  double size;
  bool chosen, hidden;
  /* Has words that only Gnumeric writes. */
  bool gnumeric;
  /* A page starts here. */
  bool breaks;
  /* A sheet, whose first column may be at the right. */
  uint32_t tab;
  bool leftward;
  /* Of a shape. Zero colors stand for the usual ones. */
  uint32_t line, fill;
  double width;
  bool no_line, no_fill, start_arrow, end_arrow, no_print;
  /* What is cut off a picture, in points. */
  double clip[4];
  OdsChart chart;
} OdsStyle;

/* A condition in a cell style, 16.3. */
typedef struct {
  const char *style, *condition, *apply, *base;
} OdsMap;

typedef struct {
  const char *name, *value;
} OdsWord;

typedef struct {
  OdsWord *items;
  int32_t count, room;
} OdsWords;

typedef struct {
  const char *name;
  Printing printing;
  /* Gnumeric says that a header is hidden when it means that it takes no space. */
  bool gnumeric;
} OdsPage;

typedef struct {
  Workbook *book;
  OdsStyle *styles;
  int32_t style_count, style_room;
  /* The latest style of each name, a power of two of places. */
  int32_t *places;
  int32_t place_room;
  int32_t usual[ODS_FAMILIES];
  /* Number formats and fonts by their names in the file. */
  OdsWords formats, fonts;
  OdsMap *maps;
  int32_t map_count, map_room;
  /* First the layouts of pages, then the pages that use them. */
  OdsPage *layouts, *pages;
  int32_t layout_count, layout_room, page_count, page_room;
} OdsLooks;

/* Reads styles.xml. */
void ods_read_looks(Package *package, OdsLooks *looks);
/* Reads font-face-decls, styles or automatic-styles, whose first tag was just read. */
void ods_read_styles(OdsLooks *looks, XmlReader *xml);
void ods_free_looks(OdsLooks *looks);
/* NULL when there is none. NAME may also be the one that people see. */
OdsStyle *ods_style(const OdsLooks *looks, OdsFamily family, const char *name);
/* The look with everything the style stands on. Never NULL. */
const WorkbookLook *ods_look(OdsLooks *looks, const char *name);
/* Whether the style NAME or one it stands on says which color the text has. */
bool ods_has_ink(const OdsLooks *looks, const char *name);
/* Fills in the line and area of a shape. */
void ods_shape_look(const OdsLooks *looks, const char *name, Shape *shape);
/* What the style NAME changes, as <gnm:Style>. */
void ods_put_changes(OdsLooks *looks, XmlText *out, const char *name);
const Printing *ods_page(const OdsLooks *looks, const char *name);
/* A length such as 1.5cm in points. */
double ods_points(const char *text, double otherwise);
/* #rrggbb as 0xRRGGBBAA. */
uint32_t ods_color(const char *text, uint32_t otherwise);

/* ------------------------------------------------------------------ ods_formats.c */

/* Reads the number format whose first tag was just read as a code such as 0.00. */
void ods_read_format(const OdsLooks *looks, XmlReader *xml, XmlText *code);
const char *ods_format(const OdsLooks *looks, const char *name);
/* Writes the style NAME for a code. */
void ods_write_format(XmlText *out, const char *name, const char *code);

/* ------------------------------------------------------------------ ods_formula.c */

/* Adds a formula in the way that formula_parse reads it, with a leading "=". False for
 * one that cannot be said that way, such as a reference to another file. */
bool ods_read_formula(Workbook *book, XmlText *out, const char *text, size_t length);
/* The same for an area such as $Data.$A$1:$Data.$B$5, without the brackets. */
bool ods_read_reference(Workbook *book, XmlText *out, const char *text, size_t length);
/* The next area of a list such as "Data.A1:Data.B2 'My sheet'.C3". SHEET gets the name
 * of the sheet and may be NULL. Moves TEXT on, false at the end. */
bool ods_next_area(const char **text, WorkbookArea *area, XmlText *sheet);
/* Adds the areas of such a list as fixed references, in parentheses when there are more
 * than one. False when there is none. */
bool ods_read_areas(Workbook *book, XmlText *out, const char *text);
/* Adds what the formula TEXT is in a .ods file, after its "of:=". */
void ods_write_formula(XmlText *out, const char *text, size_t length);
void ods_write_sheet(XmlText *out, const char *name, size_t length);

/* ----------------------------------------------------------------------- the parts */

/* Adds the text of the current paragraph, 6.1. Runs of white space count as one space
 * and are dropped at both ends. MARKS gets the looks of its spans and LINK the first
 * address in it with its hint, both may be NULL. */
void ods_read_paragraph(const OdsLooks *looks, XmlReader *xml, XmlText *out,
                        XmlText *marks, const char *link[2]);
/* The paragraphs inside of the current element as lines. */
void ods_read_lines(const OdsLooks *looks, XmlReader *xml, XmlText *out);

/* Writes the chart in a file of the package as an object. False when it holds none we
 * know. */
bool ods_read_chart(Package *package, const char *part, const char *place,
                    XmlText *out);

/* 18.2 */
bool ods_read_date(const char *text, bool from_1904, double *serial);
/* A duration such as PT12H30M in days. */
double ods_read_duration(const char *text);

/* -------------------------------------------------------------------- ods_styles.c */

/* Numbers for things that are told apart by their address, from 1. */
typedef struct {
  const void *key;
  int32_t number;
} OdsPlace;

typedef struct {
  OdsPlace *places;
  int32_t count, room;
} OdsNumbers;

/* The number of KEY, which is 0 at first. NULL without memory. */
int32_t *ods_number(Workbook *book, OdsNumbers *numbers, const void *key);

/* The styles of a file that is being written. Equal ones become one. */
typedef struct {
  Workbook *book;
  /* Styles that others refer to, in styles.xml, get names of their own. */
  bool common;
  XmlText formats, styles;
  OdsNumbers known;
  int32_t counts[ODS_FAMILIES + 1];
} OdsNewStyles;

/* The number of the style with these attributes and elements. */
int32_t ods_new_style(OdsNewStyles *styles, OdsFamily family, const char *attributes,
                      const char *elements);
int32_t ods_new_format(OdsNewStyles *styles, const char *code);
void ods_free_styles(OdsNewStyles *styles);
/* Adds the attribute NAME with the name of a style. */
void ods_put_style(XmlText *out, const char *name, const OdsNewStyles *styles,
                   OdsFamily family, int32_t number);
void ods_put_format(XmlText *out, const OdsNewStyles *styles, int32_t number);

void ods_put_color(XmlText *out, const char *name, uint32_t color);
void ods_put_length(XmlText *out, const char *name, double points);
/* What makes LOOK different from PLAIN, as CHANGE_ and ODS_ words. */
unsigned ods_changes(const WorkbookLook *look, const WorkbookLook *plain);
/* The elements of a cell style for the parts in CHANGES. */
void ods_put_look(XmlText *out, const WorkbookLook *look, unsigned changes);

typedef struct {
  const char *text;
  size_t length;
  /* As in Cell.marks, an address and its hint, or NULL. */
  const char *marks, *link, *tip;
} OdsText;

/* Writes a text as paragraphs. STYLES gets the looks of its marks and may be NULL. */
void ods_put_text(Workbook *book, XmlText *out, const OdsText *text,
                  OdsNewStyles *styles);
/* The name of a size of paper in points, or NULL. */
const char *ods_paper_name(double width, double height);
/* Writes the page called PageN of a sheet to the layouts and pages of styles.xml. */
void ods_put_page(XmlText *layouts, XmlText *pages, int32_t number, const char *title,
                  const Printing *printing);

/* --------------------------------------------------------------------- ods_write.c */

typedef struct {
  const char *name;
  /* Where it is in the package. */
  const char *part;
  double size[2];
} OdsPicture;

/* A file that is being written. */
typedef struct {
  Workbook *book;
  /* The look that most cells have. All others stand on it. */
  WorkbookLook plain;
  ZiranZipBuild zip;
  XmlText manifest;
  /* Those of content.xml and of styles.xml. */
  OdsNewStyles own, common;
  XmlReader *xml;
  XmlText store;
  /* <table:content-validations> of the document. */
  XmlText checks;
  OdsNumbers known_checks;
  int32_t check_count;
  OdsPicture *pictures;
  int32_t picture_count, picture_room;
  /* How many parts of each sort there are, for their names. */
  int32_t images, charts, controls;
} OdsOutput;

void ods_add_part(OdsOutput *out, const char *name, const char *type, const void *bytes,
                  size_t length, bool packed);
/* Adds the areas of a formula as a list such as "$Data.$A$1:.$B$5". False when it is
 * anything but areas. */
bool ods_put_areas(XmlText *out, const char *formula, size_t length);
/* The namespaces of a file as attributes. */
void ods_put_spaces(XmlText *out);

/* An object of a sheet, written for the cell it starts in. */
typedef struct {
  int32_t row, column, order;
  size_t start, end;
} OdsPiece;

typedef struct {
  OdsPiece *items;
  int32_t count, room;
  XmlText text, forms, shapes;
} OdsPieces;

/* Writes the objects of a sheet. */
void ods_write_objects(OdsOutput *out, int32_t sheet, OdsPieces *pieces);
void ods_free_pieces(OdsPieces *pieces);
/* Finds the pictures that the document keeps beside its sheets. */
void ods_find_pictures(OdsOutput *out);
/* Adds the chart as part NAME. */
void ods_write_chart(OdsOutput *out, int32_t sheet, const WorkbookChart *chart,
                     const char *name, double width, double height);

bool workbook_write_ods(Workbook *book, unsigned char **bytes, size_t *length);

#endif
