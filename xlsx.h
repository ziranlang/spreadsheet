#ifndef ZIRAN_SPREADSHEET_XLSX_H
#define ZIRAN_SPREADSHEET_XLSX_H

/* Shared by the parts of the .xlsx reader. Section numbers are those of ECMA-376
 * part 1. Files in the strict form use other namespaces for the same elements. */

#include "files.h"

enum {
  MAIN = 1,
  OFFICE_RELATIONS,
  PACKAGE_RELATIONS,
  DRAWING,
  PLACES,
  CHART,
  CORE,
  CHART_EX,
  COMPAT,
  X14,
  EXCEL_MAIN
};

extern const XmlSpace xlsx_spaces[];
const char *xlsx_geography(Workbook *book, XmlReader *source);
typedef struct XlsxTable XlsxTable;

typedef struct {
  WorkbookLook look;
  unsigned changes, cleared_edges;
  WorkbookBorder horizontal, vertical;
} TableFormat;

uint32_t xlsx_tinted(uint32_t color, double tint);

enum {
  OMIT_COLOR_SCALE = 1,
  OMIT_DATA_BAR = 2,
  OMIT_ICON_SET = 4,
  OMIT_FILTER = 8,
  OMIT_TABLE = 16,
  OMIT_PIVOT = 32,
  OMIT_GROUP = 64,
  OMIT_LINKED_IMAGE = 128,
  OMIT_CHART = 256,
  OMIT_EXTERNAL = 512,
  OMIT_MACRO = 1024,
  OMIT_PICTURE_TRANSFORM = 2048,
  OMIT_CONDITIONAL = 4096
};

/* Part 2, 9.3: what a part of the package points to. */
typedef struct {
  /* TYPE is the last word of the address that names the kind. */
  const char *id, *type, *target;
  bool external;
} Relation;

typedef struct {
  Relation *items;
  int32_t count, room;
} Relations;

typedef struct {
  const char *text;
  size_t length;
  const char *marks;
} SharedText;

/* What styles.xml and the theme say. LOOKS are the cell formats, COLORS the palette
 * and OVERLAYS the changes that conditions make, as elements of a .gnumeric file. */
typedef struct {
  const WorkbookLook **looks;
  int32_t look_count, look_room;
  const char **overlays;

  struct FilterColors {
    uint32_t fill, ink;
  } *filters;

  int32_t filter_room;
  int32_t overlay_count, overlay_room;
  struct TableStyle *table_styles;
  TableFormat *formats;
  int32_t format_room;
  uint32_t theme[12];
  uint32_t palette[64];
} XlsxLooks;

void xlsx_read_table(Package *package, Sheet *sheet, const XlsxLooks *looks);
void xlsx_read_table_styles(Package *package, XlsxLooks *looks);
const char *xlsx_icon_set(const char *set);
void xlsx_extended_visuals(Package *package, XlsxLooks *looks, Sheet *sheet);
bool xlsx_visual(Package *package, XlsxLooks *looks, Sheet *sheet, const char *areas,
                 const char *type, int64_t order);
bool xlsx_read_looks(Package *package, const char *theme, const char *styles,
                     XlsxLooks *looks);
void xlsx_free_looks(XlsxLooks *looks);
void xlsx_check_pivot_links(Package *package, const char *main, const Relations *links);
void xlsx_read_pivots(Package *package, Sheet *sheet, const Relations *relations);
void xlsx_relations(Package *package, const char *part, Relations *relations);
const Relation *xlsx_relation(const Relations *relations, const char *id);
/* The first part of a kind inside the package, or NULL. */
const char *xlsx_target(const Relations *relations, const char *type);

/* The objects of a sheet, 20.5, added to a list. PICTURES gets the pictures. */
bool xlsx_read_drawing(Package *package, const XlsxLooks *looks, const char *part,
                       int32_t sheet, Drawings *objects, Pictures *pictures);
/* Writes the chart of a part as an object. False when it holds none we know. */
bool xlsx_read_chart(Package *package, const XlsxLooks *looks, const char *part,
                     const char *place, XmlText *out);
/* The lines of a text in a drawing, 21.1.2. */
void read_paragraphs(XmlReader *xml, XmlText *text);
/* The color in a:solidFill and its like, 20.1.2.3, as 0xRRGGBBAA. */
uint32_t xlsx_drawing_color(XmlReader *xml, const XlsxLooks *looks);

/* The color that the current element describes, or OTHERWISE. */
uint32_t xlsx_color(const Package *package, const XlsxLooks *looks, uint32_t otherwise);

#endif
