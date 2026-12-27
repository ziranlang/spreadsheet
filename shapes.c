#include "charts.h"

#include <stdio.h>

/* What lies over the cells, for the readers of file formats. */

bool drawings_add(Workbook *book, Drawings *objects, const WorkbookObject *object) {
  void *items = objects->items;
  bool good = objects->count < 1 << 20 && workbook_grow(book, &items, &objects->room,
                                                        objects->count, sizeof *object);
  objects->items = items;
  if (good) {
    objects->items[objects->count++] = *object;
  }
  return good;
}

/* The document and sheet that places are looked up in. */
typedef struct {
  const Workbook *book;
  int32_t sheet;
} Ground;

/* Goes LENGTH points on from a place in FIRST. PART gets how much of the last row or
 * column is covered. */
static int32_t go_on(const Ground *in, bool rows, int32_t first, double length,
                     double *part) {
  int32_t limit = rows ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
  int32_t low = first, high = limit - 1;
  /* The last one whose start is not behind the end. */
  while (low < high) {
    int32_t middle = low + (high - low + 1) / 2;
    if (workbook_distance(in->book, in->sheet, rows, first, middle) <= length) {
      low = middle;
    } else {
      high = middle - 1;
    }
  }
  double size = workbook_distance(in->book, in->sheet, rows, low, low + 1);
  double rest = length - workbook_distance(in->book, in->sheet, rows, first, low);
  *part = size > 0 ? fmin(rest / size, 1) : 0;
  return low;
}

int32_t place_at(const Workbook *book, int32_t sheet, bool rows, double points,
                 double *part) {
  const Ground ground = {book, sheet};
  return go_on(&ground, rows, 0, points, part);
}

static double part_of(const Ground *in, bool rows, int32_t at, double points) {
  double size = workbook_distance(in->book, in->sheet, rows, at, at + 1);
  return size > 0 ? fmax(0, fmin(points / size, 1)) : 0;
}

/* Finds the cells that an anchor touches and how far into them it reaches. */
static bool place_of(const Ground *in, const Anchor *anchor, WorkbookArea *area,
                     double parts[4]) {
  if (!anchor->from && !anchor->size) {
    return false;
  }
  if (anchor->from && anchor->to && anchor->size) {
    /* Gnumeric counts the ends of a line from the start of the sheet and not of the
     * cell. The other end is right. */
    double wide = workbook_distance(in->book, in->sheet, false, anchor->column,
                                    anchor->column + 1);
    double high =
        workbook_distance(in->book, in->sheet, true, anchor->row, anchor->row + 1);
    if (anchor->left > wide + 1 || anchor->top > high + 1) {
      Anchor own = *anchor;
      own.left = workbook_distance(in->book, in->sheet, false, anchor->column,
                                   anchor->last_column) +
                 anchor->right - anchor->width;
      own.top =
          workbook_distance(in->book, in->sheet, true, anchor->row, anchor->last_row) +
          anchor->bottom - anchor->height;
      own.size = false;
      return place_of(in, &own, area, parts);
    }
  }
  if (anchor->from) {
    area->top = anchor->row;
    area->left = anchor->column;
    parts[0] = part_of(in, false, area->left, anchor->left);
    parts[1] = part_of(in, true, area->top, anchor->top);
  } else {
    area->left = go_on(in, false, 0, anchor->left, &parts[0]);
    area->top = go_on(in, true, 0, anchor->top, &parts[1]);
  }
  if (anchor->to) {
    area->bottom = anchor->last_row;
    area->right = anchor->last_column;
    parts[2] = part_of(in, false, area->right, anchor->right);
    parts[3] = part_of(in, true, area->bottom, anchor->bottom);
  } else {
    double left = parts[0] * workbook_distance(in->book, in->sheet, false, area->left,
                                               area->left + 1);
    double top = parts[1] *
                 workbook_distance(in->book, in->sheet, true, area->top, area->top + 1);
    area->right = go_on(in, false, area->left, left + anchor->width, &parts[2]);
    area->bottom = go_on(in, true, area->top, top + anchor->height, &parts[3]);
  }
  return workbook_area_valid(area);
}

static void put_ink(XmlText *out, const char *name, uint32_t color) {
  char text[24];
  snprintf(text, sizeof text, "%X:%X:%X:%X", (unsigned)(color >> 24),
           (unsigned)(color >> 16 & 255), (unsigned)(color >> 8 & 255),
           (unsigned)(color & 255));
  xml_put_attribute(out, name, text);
}

static void put_looks(XmlText *out, const Shape *shape, bool line) {
  xml_put(out,
          line ? "<Style type=\"GOStyle\"><line" : "<Style type=\"GOStyle\"><outline");
  xml_put(out, shape->no_line ? " dash=\"none\" auto-dash=\"0\"" : " auto-dash=\"1\"");
  if (shape->width > 0) {
    xml_put(out, " auto-width=\"0\"");
    xml_put_number(out, "width", shape->width);
  }
  if (shape->line) {
    xml_put(out, " auto-color=\"0\"");
    put_ink(out, "color", shape->line);
  }
  xml_put(out, "/>");
  if (!line && !shape->no_fill) {
    xml_put(out, "<fill type=\"pattern\" auto-type=\"0\" is-auto=\"0\" "
                 "auto-fore=\"0\"><pattern type=\"solid\" auto-pattern=\"0\"");
    put_ink(out, "back", shape->fill ? shape->fill : 0xffffffff);
    put_ink(out, "fore", shape->fill ? shape->fill : 0xffffffff);
    xml_put(out, "/></fill>");
  } else if (!line) {
    xml_put(out, "<fill type=\"none\" auto-type=\"0\" is-auto=\"0\"/>");
  }
  xml_put(out, "</Style>");
}

static bool put_picture(Package *package, Pictures *pictures, XmlText *out,
                        const Shape *shape, const char *place) {
  size_t length;
  if (shape->rendered) {
    picture_put(out, shape->rendered, place, (double[4]){0});
    return true;
  }
  const char *word = strrchr(shape->picture, '/');
  unsigned char *bytes = package_read(package, shape->picture, &length);
  double cut[4], size[2];
  bool sized = picture_size(bytes, length, size);
  for (int at = 0; at < 4; at++) {
    cut[at] =
        sized && shape->clip[at] != 0 ? shape->clip[at] / size[at < 2] : shape->cut[at];
  }
  const Picture *picture = picture_add(package->book, pictures,
                                       word ? word + 1 : shape->picture, bytes, length);
  free(bytes);
  if (picture) {
    picture_put(out, picture, place, cut);
  }
  return picture != NULL;
}

/* A shape as an object. False for kinds without a place in the document model. */
static bool put_object(Package *package, Pictures *pictures, XmlText *out,
                       const Shape *shape, const char *place, WorkbookObject *object) {
  const char *form = shape->form ? shape->form : "";
  if (shape->picture) {
    object->kind = WORKBOOK_PICTURE;
    return put_picture(package, pictures, out, shape, place);
  }
  if (shape->element) {
    const char *element = shape->element;
    size_t name = strcspn(element, " />");
    object->kind = strncmp(element, "<gnm:SheetObjectGraph", name) ? WORKBOOK_OTHER
                                                                   : WORKBOOK_CHART;
    xml_put_bytes(out, element, name);
    xml_put(out, place);
    xml_put(out, element + name);
    return true;
  }
  if (shape->control) {
    const char *element = gnumeric_object_element(shape->control->kind);
    *object = *shape->control;
    object->element = NULL;
    xml_put_bytes(out, element, strcspn(element, " "));
    xml_put(out, place);
    xml_put(out, shape->control->element ? shape->control->element : "");
    xml_put(out, "/>");
    return true;
  }
  if (!strcmp(form, "line") || strstr(form, "Connector")) {
    object->kind = shape->arrow_end ? 4 : 3;
    xml_put(out, "<gnm:SheetObjectGraphic");
    xml_put(out, place);
    xml_put(out, " Type=\"1\"");
    if (shape->arrow_start) {
      xml_put(out, " StartArrowType=\"kite\" StartArrowShapeA=\"8\" "
                   "StartArrowShapeB=\"10\" StartArrowShapeC=\"3\"");
    }
    if (shape->arrow_end) {
      xml_put(out, " EndArrowType=\"kite\" EndArrowShapeA=\"8\" EndArrowShapeB=\"10\" "
                   "EndArrowShapeC=\"3\"");
    }
    xml_put(out, ">");
    put_looks(out, shape, true);
    xml_put(out, "</gnm:SheetObjectGraphic>");
    return true;
  }
  /* Other shapes with a text become a box, so that no text gets lost. */
  bool round = !strcmp(form, "ellipse"), box = !strcmp(form, "rect");
  if (!round && !box && !shape->text.length && strcmp(form, "roundRect") != 0) {
    return false;
  }
  object->kind = round ? 1 : 0;
  if (shape->text.length) {
    object->label = workbook_text(package->book, shape->text.text, shape->text.length);
  }
  xml_put(out, "<gnm:SheetObjectFilled");
  xml_put(out, place);
  xml_put(out, round ? " Type=\"102\"" : " Type=\"101\"");
  xml_put_attribute(out, "Label", shape->text.length ? shape->text.text : "");
  xml_put(out, ">");
  put_looks(out, shape, false);
  xml_put(out, "</gnm:SheetObjectFilled>");
  return true;
}

void shape_add(Package *package, int32_t sheet, Drawings *drawings, Pictures *pictures,
               const Shape *shape, const Anchor *anchor) {
  Workbook *book = package->book;
  Ground ground = {book, sheet};
  WorkbookObject object;
  double parts[4];
  XmlText place = {NULL, 0, 0, false}, element = {NULL, 0, 0, false};
  memset(&object, 0, sizeof object);
  object.label = "";
  if (!place_of(&ground, anchor, &object.area, parts)) {
    return;
  }
  const WorkbookArea area = object.area;
  gnumeric_put_place(&place, shape->name, parts);
  /* 1 stands for a line to the right and 16 for one that goes down. */
  char *way = place.text ? strstr(place.text, " Direction=\"17\"") : NULL;
  if (way && !shape->picture && (shape->flip_across || shape->flip_down)) {
    int direction = (shape->flip_across ? 0 : 1) + (shape->flip_down ? 0 : 16);
    way += sizeof " Direction=\"" - 1;
    way[0] = direction > 9 ? '1' : '0';
    way[1] = (char)('0' + direction % 10);
  }
  char *print = place.text ? strstr(place.text, " Print=\"1\"") : NULL;
  if (print && shape->no_print) {
    print[sizeof " Print=\"" - 1] = '0';
  }
  void *frames = drawings->frames;
  if (shape->chart && !place.failed &&
      workbook_grow(book, &frames, &drawings->frame_room, drawings->frame_count,
                    sizeof(Frame))) {
    Frame frame = {shape->chart, workbook_text(book, place.text, place.length),
                   drawings->count};
    drawings->frames = frames;
    object.kind = WORKBOOK_CHART;
    if (drawings_add(book, drawings, &object)) {
      drawings->frames[drawings->frame_count++] = frame;
    }
  } else if (!shape->chart &&
             put_object(package, pictures, &element, shape, place.text, &object) &&
             !element.failed) {
    object.area = area;
    object.element = workbook_text(book, element.text, element.length);
    if (object.element) {
      drawings_add(book, drawings, &object);
    }
  }
  xml_free(&place);
  xml_free(&element);
}

void note_add(Workbook *book, Drawings *drawings, const WorkbookArea *area,
              const char *author, const char *text, size_t length) {
  WorkbookObject note;
  XmlText element = {NULL, 0, 0, false};
  memset(&note, 0, sizeof note);
  note.kind = WORKBOOK_NOTE;
  note.area = *area;
  note.label = workbook_text(book, text, length);
  xml_put(&element, "<gnm:CellComment ObjectOffset=\"1 0 1 0\" Direction=\"17\" "
                    "Print=\"1\"");
  if (author && *author) {
    xml_put_attribute(&element, "Author", author);
  }
  xml_put(&element, "/>");
  if (!element.failed) {
    note.element = workbook_text(book, element.text, element.length);
  }
  if (note.label && note.element) {
    drawings_add(book, drawings, &note);
  }
  xml_free(&element);
}

void drawings_finish(Workbook *book, Sheet *sheet, Drawings *drawings) {
  int32_t kept = 0;
  for (int32_t at = 0; at < drawings->count; at++) {
    if (drawings->items[at].element) {
      drawings->items[kept++] = drawings->items[at];
    }
  }
  if (kept && !sheet->objects &&
      (sheet->objects = workbook_obtain(book, sizeof *sheet->objects))) {
    sheet->objects->references = 1;
    sheet->objects->count = kept;
    sheet->objects->items = drawings->items;
  } else {
    free(drawings->items);
  }
  free(drawings->frames);
  memset(drawings, 0, sizeof *drawings);
}
