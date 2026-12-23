#include "ods.h"

#include <stdio.h>

/* Writes what lies over the cells of a sheet, sections 9.3 and 10, and the controls of
 * forms, section 13. */

/* What the element of an object says beside its place. */
typedef struct {
  Shape shape;
  /* Bits 1 and 16 for a line that goes to the right and down. */
  int64_t direction;
  const char *author, *input, *picture, *value;
  /* A picture that stands in the element itself. */
  unsigned char *bytes;
  size_t length;
  double minimum, maximum, step, page;
  /* Of a picture on paper, in points. */
  double size[2];
  bool across, index;
} Detail;

static const XmlText nothing = {NULL, 0, 0, false};

static const char *kept(OdsOutput *out, const char *name) {
  const char *text = xml_get(out->xml, XML_NONE, name);
  return text ? workbook_text(out->book, text, strlen(text)) : NULL;
}

static void read_picture(OdsOutput *out, Detail *detail) {
  size_t length;
  detail->picture = kept(out, "name");
  const char *text = xml_content(out->xml, &length);
  if (text && length > 16) {
    free(detail->bytes);
    detail->bytes = picture_decode(text, length, &detail->length);
  }
}

static void read_detail(OdsOutput *out, const WorkbookObject *object, Detail *detail) {
  static const char *const cuts[4] = {"crop-top", "crop-bottom", "crop-left",
                                      "crop-right"};
  XmlReader *xml = out->xml;
  memset(detail, 0, sizeof *detail);
  gnumeric_open(xml, &out->store,
                object->element ? object->element
                                : gnumeric_object_element(object->kind));
  if (xml_child(xml, 1)) {
    detail->shape.name = kept(out, "Name");
    detail->shape.arrow_start = xml_get(xml, XML_NONE, "StartArrowType") != NULL;
    detail->shape.arrow_end =
        xml_get(xml, XML_NONE, "EndArrowType") != NULL || object->kind == 4;
    detail->direction = xml_integer(xml_get(xml, XML_NONE, "Direction"), 17);
    detail->author = kept(out, "Author");
    detail->input = kept(out, "Input");
    detail->value = kept(out, "Value");
    detail->shape.no_print = !xml_true(xml_get(xml, XML_NONE, "Print"), true);
    detail->minimum = xml_number(xml_get(xml, XML_NONE, "Min"), 0);
    detail->maximum = xml_number(xml_get(xml, XML_NONE, "Max"), 100);
    detail->step = xml_number(xml_get(xml, XML_NONE, "Inc"), 1);
    detail->page = xml_number(xml_get(xml, XML_NONE, "Page"), 10);
    detail->across = xml_true(xml_get(xml, XML_NONE, "Horizontal"), false);
    detail->index = xml_true(xml_get(xml, XML_NONE, "OutputAsIndex"), false);
    for (int at = 0; at < 4; at++) {
      detail->shape.cut[at] = xml_number(xml_get(xml, XML_NONE, cuts[at]), 0);
    }
    while (xml_child(xml, 2)) {
      if (!strcmp(xml->name, "Style")) {
        gnumeric_read_drawn(xml, &detail->shape);
      } else if (!strcmp(xml->name, "Content")) {
        read_picture(out, detail);
      }
    }
  }
  xml_finish(xml);
}

/* ------------------------------------------------------------------------- pictures */

static const OdsPicture *add_picture(OdsOutput *out, const char *name,
                                     const unsigned char *bytes, size_t length) {
  static const struct {
    const char *kind, *type;
  } types[] = {{"png", "image/png"},  {"gif", "image/gif"},     {"jpeg", "image/jpeg"},
               {"bmp", "image/bmp"},  {"svg", "image/svg+xml"}, {"emf", "image/x-emf"},
               {"wmf", "image/x-wmf"}};

  const char *kind = picture_kind_of(bytes, length);
  char part[48];
  void *items = out->pictures;
  size_t type = 0;
  if (!kind || !workbook_grow(out->book, &items, &out->picture_room, out->picture_count,
                              sizeof(OdsPicture))) {
    return NULL;
  }
  while (type < sizeof types / sizeof *types - 1 &&
         strcmp(types[type].kind, kind) != 0) {
    type++;
  }
  snprintf(part, sizeof part, "Pictures/%d.%s", (int)++out->images, kind);
  out->pictures = items;
  OdsPicture *picture = &out->pictures[out->picture_count];
  memset(picture, 0, sizeof *picture);
  picture->name = name;
  picture_size(bytes, length, picture->size);
  picture->part = workbook_text(out->book, part, strlen(part));
  if (!picture->part) {
    return NULL;
  }
  out->picture_count++;
  ods_add_part(out, part, types[type].type, bytes, length,
               !strcmp(kind, "svg") || !strcmp(kind, "bmp") || kind[1] == 'm');
  return picture;
}

void ods_find_pictures(OdsOutput *out) {
  XmlReader *xml = out->xml;
  gnumeric_open(xml, &out->store, out->book->after ? out->book->after : "");
  while (xml_child(xml, 1)) {
    int depth = xml->depth;
    if (strcmp(xml->name, "GODoc") != 0) {
      continue;
    }
    while (xml_child(xml, depth)) {
      Detail detail;
      memset(&detail, 0, sizeof detail);
      if (!strcmp(xml->name, "GOImage")) {
        read_picture(out, &detail);
        add_picture(out, detail.picture, detail.bytes, detail.length);
        free(detail.bytes);
      }
    }
  }
  xml_finish(xml);
}

static const OdsPicture *find_picture(OdsOutput *out, const Detail *detail) {
  if (detail->bytes) {
    return add_picture(out, NULL, detail->bytes, detail->length);
  }
  for (int32_t at = 0; detail->picture && at < out->picture_count; at++) {
    if (same_text(out->pictures[at].name, detail->picture)) {
      return &out->pictures[at];
    }
  }
  return NULL;
}

/* -------------------------------------------------------------------------- controls
 */

/* Adds the cells TEXT with the name of their sheet. */
static bool cell_address(XmlText *out, const char *sheet, const char *text) {
  XmlText formula = nothing, areas = nothing, name = nothing;
  xml_put(&formula, *text == '=' ? "" : "=");
  xml_put(&formula, text);
  bool good = !formula.failed && ods_put_areas(&areas, formula.text, formula.length);
  if (good) {
    const char *start = areas.text + (areas.text[0] == '$');
    if (areas.text[0] == '.') {
      ods_write_sheet(&name, sheet, strlen(sheet));
      xml_put(out, name.text ? name.text + 1 : "");
      start = areas.text;
    }
    xml_put(out, start);
  }
  out->failed = out->failed || formula.failed || areas.failed || name.failed;
  xml_free(&formula);
  xml_free(&areas);
  xml_free(&name);
  return good;
}

static void put_cell(XmlText *to, const char *sheet, const char *name,
                     const char *text) {
  XmlText cell = nothing;
  if (text && *text && cell_address(&cell, sheet, text)) {
    xml_put_attribute(to, name, cell.text);
  }
  to->failed = to->failed || cell.failed;
  xml_free(&cell);
}

static void put_event(XmlText *to, const char *event, const char *value,
                      const char *sheet, const char *cell) {
  XmlText macro = nothing;
  xml_put(&macro, "set-to-");
  xml_put(&macro, value);
  xml_put(&macro, ":");
  if (cell_address(&macro, sheet, cell)) {
    xml_put(to, "<script:event-listener");
    xml_put_attribute(to, "script:event-name", event);
    xml_put(to, " script:language=\"gnm:short-macro\"");
    xml_put_attribute(to, "script:macro-name", macro.text);
    xml_put(to, "/>");
  }
  to->failed = to->failed || macro.failed;
  xml_free(&macro);
}

/* Adds the control to the form of the sheet and returns its number. */
static int32_t put_control(OdsOutput *out, XmlText *forms, const char *sheet,
                           const WorkbookObject *object, const Detail *detail) {
#define PART "ooo:com.sun.star.form.component."

  static const struct {
    int kind;
    const char *element, *part;
  } controls[] = {{2, "form:frame", PART "GroupBox"},
                  {5, "form:checkbox", PART "CheckBox"},
                  {6, "form:radio", PART "RadioButton"},
                  {7, "form:button", PART "CommandButton"},
                  {8, "form:value-range", PART "ScrollBar"},
                  {9, "form:value-range", PART "SpinButton"},
                  /* Only this name tells it from a scrollbar. */
                  {10, "form:value-range", "gnm:slider"},
                  {11, "form:listbox", PART "ListBox"},
                  {12, "form:listbox", PART "ListBox"}};

  size_t at = 0;
  int kind = object->kind;
  while (at < sizeof controls / sizeof *controls - 1 && controls[at].kind != kind) {
    at++;
  }
  const char *element = controls[at].element;
  char name[24];
  int32_t number = ++out->controls;
  snprintf(name, sizeof name, "control%d", (int)number);
  xml_put(forms, "<");
  xml_put(forms, element);
  xml_put_attribute(forms, "xml:id", name);
  xml_put_attribute(forms, "form:id", name);
  xml_put_attribute(forms, "form:control-implementation", controls[at].part);
  if (kind <= 7) {
    xml_put_attribute(forms, "form:label", object->label);
  }
  if (kind == 5) {
    xml_put_attribute(forms, "form:current-state",
                      object->value != 0 ? "checked" : "unchecked");
  } else if (kind == 6) {
    xml_put_attribute(forms, "form:current-selected",
                      object->value != 0 ? "true" : "false");
    if (detail->value && *detail->value) {
      xml_put_attribute(forms, "form:value", detail->value);
    }
  } else if (kind >= 8 && kind <= 10) {
    xml_put_attribute(forms, "form:orientation",
                      detail->across ? "horizontal" : "vertical");
    xml_put_number(forms, "form:value", object->value);
    xml_put_number(forms, "form:min-value", detail->minimum);
    xml_put_number(forms, "form:max-value", detail->maximum);
    xml_put_number(forms, "form:step-size", detail->step);
    xml_put_number(forms, "form:page-step-size", detail->page);
  } else if (kind >= 11) {
    xml_put_attribute(forms, "form:dropdown", kind == 12 ? "true" : "false");
    xml_put(forms, " form:bound-column=\"1\"");
    xml_put_attribute(forms, "form:list-linkage-type",
                      detail->index ? "selection-indices" : "selection");
    put_cell(forms, sheet, "form:source-cell-range", object->source);
  }
  if (kind == 7) {
    xml_put(forms, " form:button-type=\"push\">");
    if (detail->input && *detail->input) {
      /* The cell is TRUE for as long as the button is down. */
      xml_put(forms, "<office:event-listeners>");
      put_event(forms, "dom:mousedown", "TRUE", sheet, detail->input);
      put_event(forms, "dom:mouseup", "FALSE", sheet, detail->input);
      xml_put(forms, "</office:event-listeners>");
    }
  } else {
    put_cell(forms, sheet, "form:linked-cell", detail->input);
    xml_put(forms, ">");
  }
  xml_put(forms, "</");
  xml_put(forms, element);
  xml_put(forms, ">\n");
  return number;
#undef PART
}

/* ---------------------------------------------------------------------------- shapes
 */

static int32_t shape_style(OdsOutput *out, const WorkbookObject *object,
                           const Detail *detail) {
  const Shape *shape = &detail->shape;
  XmlText text = nothing;
  int32_t number = 0;
  bool line = object->kind == 3 || object->kind == 4, area = object->kind <= 1;
  xml_put(&text, "<style:graphic-properties");
  if (line || area) {
    xml_put_attribute(&text, "draw:stroke", shape->no_line ? "none" : "solid");
    ods_put_color(&text, "svg:stroke-color", shape->line ? shape->line : 0xff);
    if (shape->width > 0) {
      ods_put_length(&text, "svg:stroke-width", shape->width);
    }
  } else {
    xml_put(&text, " draw:stroke=\"none\"");
  }
  if (area && !shape->no_fill) {
    xml_put(&text, " draw:fill=\"solid\"");
    ods_put_color(&text, "draw:fill-color", shape->fill ? shape->fill : 0xffffffff);
  } else {
    xml_put(&text, " draw:fill=\"none\"");
  }
  if (line && shape->arrow_start) {
    xml_put(&text, " draw:marker-start=\"Arrow\" draw:marker-start-width=\"6pt\"");
  }
  if (line && shape->arrow_end) {
    xml_put(&text, " draw:marker-end=\"Arrow\" draw:marker-end-width=\"6pt\"");
  }
  if (object->kind == WORKBOOK_PICTURE && detail->size[0] > 0 &&
      shape->cut[0] + shape->cut[1] + shape->cut[2] + shape->cut[3] > 0) {
    /* 20.180: top, right, bottom and left in the picture's own size. */
    static const int order[4] = {0, 3, 1, 2};
    XmlText clip = nothing;
    for (int at = 0; at < 4; at++) {
      char number[FORMULA_NUMBER_TEXT];
      double points = shape->cut[order[at]] * detail->size[order[at] < 2];
      formula_number_text(floor(points * 1000 + 0.5) / 1000, number);
      xml_put(&clip, at ? ", " : "rect(");
      xml_put(&clip, number);
      xml_put(&clip, "pt");
    }
    xml_put(&clip, ")");
    xml_put_attribute(&text, "fo:clip", clip.text ? clip.text : "");
    text.failed = text.failed || clip.failed;
    xml_free(&clip);
  }
  xml_put(&text, shape->no_print ? " style:print-content=\"false\"/>" : "/>");
  if (area) {
    xml_put(&text, "<style:paragraph-properties fo:text-align=\"center\"/>");
  }
  if (!text.failed) {
    number = ods_new_style(&out->own, ODS_SHAPES, "", text.text);
  }
  xml_free(&text);
  return number;
}

/* Where an object stands in its first cell, or on the sheet, and where it ends. */
static void put_place(OdsOutput *out, XmlText *to, int32_t sheet,
                      const WorkbookObject *object, const Detail *detail,
                      bool absolute) {
  const Workbook *book = out->book;
  const WorkbookArea *area = &object->area;
  double box[4], left = 0, top = 0;
  workbook_object_box(book, sheet, object, box);
  if (!absolute) {
    left = workbook_distance(book, sheet, false, 0, area->left);
    top = workbook_distance(book, sheet, true, 0, area->top);
  }
  if (!absolute && (!object->element || !strstr(object->element, " AnchorMode="))) {
    XmlText end = nothing;
    /* An object may end further away than its last cell. */
    double part, over = 0.01;
    int32_t bottom = area->bottom, right = area->right;
    if (box[2] > workbook_distance(book, sheet, false, 0, right + 1) + over) {
      right = place_at(book, sheet, false, box[2], &part);
    }
    if (box[3] > workbook_distance(book, sheet, true, 0, bottom + 1) + over) {
      bottom = place_at(book, sheet, true, box[3], &part);
    }
    const WorkbookArea last = {bottom, right, bottom, right};
    const char *name = book->sheets[sheet]->name;
    ods_write_sheet(&end, name, strlen(name));
    xml_put(&end, ".");
    put_area(&end, &last);
    xml_put_attribute(to, "table:end-cell-address", end.text ? end.text + 1 : "");
    ods_put_length(to, "table:end-x",
                   box[2] - workbook_distance(book, sheet, false, 0, right));
    ods_put_length(to, "table:end-y",
                   box[3] - workbook_distance(book, sheet, true, 0, bottom));
    to->failed = to->failed || end.failed;
    xml_free(&end);
  }
  if (object->kind == 3 || object->kind == 4) {
    bool right = detail->direction & 1, down = detail->direction & 16;
    ods_put_length(to, "svg:x1", box[right ? 0 : 2] - left);
    ods_put_length(to, "svg:y1", box[down ? 1 : 3] - top);
    ods_put_length(to, "svg:x2", box[right ? 2 : 0] - left);
    ods_put_length(to, "svg:y2", box[down ? 3 : 1] - top);
  } else {
    ods_put_length(to, "svg:x", box[0] - left);
    ods_put_length(to, "svg:y", box[1] - top);
    ods_put_length(to, "svg:width", box[2] - box[0]);
    ods_put_length(to, "svg:height", box[3] - box[1]);
  }
}

/* An object that the files have no word for. Others see an empty frame, and this
 * library gets it back as it was. */
static void put_other(XmlText *to, const char *element) {
  size_t name = strcspn(element, " />");
  xml_put(to, "><draw:text-box><text:p/></draw:text-box>");
  xml_put_bytes(to, element, name);
  xml_put(to, " xmlns:gnm=\"http://www.gnumeric.org/v10.dtd\"");
  xml_put(to, element + name);
  xml_put(to, "</draw:frame>");
}

static void put_note(OdsOutput *out, XmlText *to, const WorkbookObject *object,
                     const Detail *detail) {
  const OdsText text = {object->label, strlen(object->label), NULL, NULL, NULL};
  xml_put(to, "<office:annotation office:display=\"false\">");
  if (detail->author && *detail->author) {
    xml_put(to, "<dc:creator>");
    xml_put_text(to, detail->author, strlen(detail->author));
    xml_put(to, "</dc:creator>");
  }
  ods_put_text(out->book, to, &text, NULL);
  xml_put(to, "</office:annotation>");
}

/* The words of a frame with something in it. */
static void put_frame(OdsOutput *out, XmlText *to, int32_t sheet,
                      const WorkbookObject *object, const Detail *detail, int32_t order,
                      bool absolute, const char *element) {
  xml_put(to, "<");
  xml_put(to, element);
  xml_put_integer(to, "draw:z-index", order);
  if (detail->shape.name) {
    xml_put_attribute(to, "draw:name", detail->shape.name);
  }
  ods_put_style(to, "draw:style-name", &out->own, ODS_SHAPES,
                shape_style(out, object, detail));
  put_place(out, to, sheet, object, detail, absolute);
}

static bool put_object(OdsOutput *out, XmlText *to, XmlText *forms, int32_t sheet,
                       const WorkbookObject *object, int32_t order, bool absolute) {
  Detail detail;
  int kind = object->kind;
  bool line = kind == 3 || kind == 4, control = kind == 2 || (kind >= 5 && kind <= 12);
  read_detail(out, object, &detail);
  if (kind == WORKBOOK_NOTE) {
    put_note(out, to, object, &detail);
  } else if (kind == WORKBOOK_CHART) {
    WorkbookChart *chart = workbook_chart(out->book, object);
    char name[24];
    double box[4];
    if (!chart && object->element) {
      put_frame(out, to, sheet, object, &detail, order, absolute, "draw:frame");
      put_other(to, object->element);
      return true;
    }
    if (!chart) {
      return false;
    }
    snprintf(name, sizeof name, "Object %d", (int)++out->charts);
    workbook_object_box(out->book, sheet, object, box);
    ods_write_chart(out, sheet, chart, name, box[2] - box[0], box[3] - box[1]);
    workbook_chart_free(chart);
    put_frame(out, to, sheet, object, &detail, order, absolute, "draw:frame");
    xml_put(to, "><draw:object xlink:type=\"simple\" xlink:show=\"embed\" "
                "xlink:actuate=\"onLoad\" xlink:href=\"./");
    xml_put(to, name);
    xml_put(to, "\"/></draw:frame>");
  } else if (kind == WORKBOOK_PICTURE) {
    const OdsPicture *picture = find_picture(out, &detail);
    free(detail.bytes);
    if (!picture) {
      put_frame(out, to, sheet, object, &detail, order, absolute, "draw:frame");
      put_other(to, object->element);
      return true;
    }
    const char *part = picture->part;
    memcpy(detail.size, picture->size, sizeof detail.size);
    put_frame(out, to, sheet, object, &detail, order, absolute, "draw:frame");
    xml_put(to, "><draw:image xlink:type=\"simple\" xlink:show=\"embed\" "
                "xlink:actuate=\"onLoad\"");
    xml_put_attribute(to, "xlink:href", part);
    xml_put(to, "/></draw:frame>");
  } else if (control) {
    int32_t number =
        put_control(out, forms, out->book->sheets[sheet]->name, object, &detail);
    char name[24];
    snprintf(name, sizeof name, "control%d", (int)number);
    put_frame(out, to, sheet, object, &detail, order, absolute, "draw:control");
    xml_put_attribute(to, "draw:control", name);
    xml_put(to, "/>");
  } else if (line || kind == 0 || kind == 1) {
    const char *element = line ? "draw:line" : kind == 1 ? "draw:ellipse" : "draw:rect";
    put_frame(out, to, sheet, object, &detail, order, absolute, element);
    xml_put(to, ">");
    if (!line && *object->label) {
      const OdsText text = {object->label, strlen(object->label), NULL, NULL, NULL};
      ods_put_text(out->book, to, &text, NULL);
    }
    xml_put(to, "</");
    xml_put(to, element);
    xml_put(to, ">");
  } else if (object->element) {
    put_frame(out, to, sheet, object, &detail, order, absolute, "draw:frame");
    put_other(to, object->element);
  } else {
    return false;
  }
  return true;
}

static int compare_pieces(const void *left, const void *right) {
  const OdsPiece *a = left, *b = right;
  int32_t difference = a->row != b->row         ? a->row - b->row
                       : a->column != b->column ? a->column - b->column
                                                : a->order - b->order;
  return (difference > 0) - (difference < 0);
}

void ods_write_objects(OdsOutput *out, int32_t sheet, OdsPieces *pieces) {
  const Objects *objects = out->book->sheets[sheet]->objects;
  XmlText controls = nothing, shapes = nothing;
  for (int32_t at = 0; objects && at < objects->count; at++) {
    const WorkbookObject *object = &objects->items[at];
    bool absolute = object->kind != WORKBOOK_NOTE && object->element &&
                    strstr(object->element, " AnchorMode=\"GNM_SO_ANCHOR_ABSOLUTE");
    /* A note stands before everything else in its cell. */
    OdsPiece piece = {object->area.top, object->area.left,
                      object->kind == WORKBOOK_NOTE ? 0 : at + 1, pieces->text.length,
                      0};
    void *items = pieces->items;
    if (!put_object(out, absolute ? &shapes : &pieces->text, &controls, sheet, object,
                    at, absolute) ||
        absolute ||
        !workbook_grow(out->book, &items, &pieces->room, pieces->count, sizeof piece)) {
      continue;
    }
    pieces->items = items;
    piece.end = pieces->text.length;
    pieces->items[pieces->count++] = piece;
  }
  if (pieces->count) {
    qsort(pieces->items, (size_t)pieces->count, sizeof *pieces->items, compare_pieces);
  }
  if (controls.length) {
    xml_put(&pieces->forms, "<office:forms form:automatic-focus=\"false\" "
                            "form:apply-design-mode=\"false\"><form:form>\n");
    xml_put(&pieces->forms, controls.text);
    xml_put(&pieces->forms, "</form:form></office:forms>\n");
  }
  if (shapes.length) {
    xml_put(&pieces->shapes, "<table:shapes>");
    xml_put(&pieces->shapes, shapes.text);
    xml_put(&pieces->shapes, "</table:shapes>\n");
  }
  if (controls.failed || shapes.failed || pieces->text.failed) {
    out->book->failed = true;
  }
  xml_free(&controls);
  xml_free(&shapes);
}

void ods_free_pieces(OdsPieces *pieces) {
  xml_free(&pieces->text);
  xml_free(&pieces->forms);
  xml_free(&pieces->shapes);
  free(pieces->items);
}
