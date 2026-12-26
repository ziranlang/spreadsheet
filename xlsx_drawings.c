#include "charts.h"
#include "xlsx.h"

#include <math.h>
#include <stdio.h>

/* The parts of a package that belong to each other, and the drawings of a sheet. */

static const char *attribute(const XmlReader *xml, const char *name) {
  return xml_get(xml, XML_NONE, name);
}

static const char *keep(Workbook *book, const char *text) {
  return text ? workbook_text(book, text, strlen(text)) : NULL;
}

/* ---------------------------------------------------------------------- relations */

/* Joins the folder of PART and TARGET, which may start with "../" or "/". */
static const char *resolve(Workbook *book, const char *part, const char *target) {
  XmlText joined = {NULL, 0, 0, false}, *path = &joined;
  const char *end = strrchr(part, '/');
  if (*target != '/' && end) {
    xml_put_bytes(path, part, (size_t)(end - part));
  }
  while (*target) {
    size_t length = strcspn(target, "/");
    if (length == 2 && target[0] == '.' && target[1] == '.') {
      while (path->length && path->text[path->length - 1] != '/') {
        path->length--;
      }
      path->length -= path->length > 0;
    } else if (length && !(length == 1 && target[0] == '.')) {
      xml_put(path, path->length ? "/" : "");
      xml_put_bytes(path, target, length);
    }
    target += length + (target[length] == '/');
  }
  const char *name =
      path->failed ? NULL
                   : workbook_text(book, path->text ? path->text : "", path->length);
  xml_free(path);
  return name;
}

void xlsx_relations(Package *package, const char *part, Relations *relations) {
  XmlText name = {NULL, 0, 0, false};
  Workbook *book = package->book;
  XmlReader *xml = package->xml;
  const char *end = strrchr(part, '/');
  size_t folder = end ? (size_t)(end - part) + 1 : 0;
  relations->count = 0;
  xml_put_bytes(&name, part, folder);
  xml_put(&name, "_rels/");
  xml_put(&name, part + folder);
  xml_put(&name, ".rels");
  if (!name.failed && package_open(package, name.text, xlsx_spaces)) {
    while (xml_child(xml, 1)) {
      const char *type = attribute(xml, "Type"), *id = attribute(xml, "Id");
      const char *target = attribute(xml, "Target"),
                 *mode = attribute(xml, "TargetMode");
      void *items = relations->items;
      if (!type || !id || !target ||
          !workbook_grow(book, &items, &relations->room, relations->count,
                         sizeof(Relation))) {
        continue;
      }
      relations->items = items;
      const char *word = strrchr(type, '/');
      Relation *relation = &relations->items[relations->count];
      relation->external = mode && !strcmp(mode, "External");
      relation->type = keep(book, word ? word + 1 : type);
      relation->id = keep(book, id);
      relation->target =
          relation->external ? keep(book, target) : resolve(book, part, target);
      relations->count += relation->type && relation->id && relation->target;
    }
  }
  xml_free(&name);
}

const Relation *xlsx_relation(const Relations *relations, const char *id) {
  for (int32_t at = 0; id && at < relations->count; at++) {
    if (!strcmp(relations->items[at].id, id)) {
      return &relations->items[at];
    }
  }
  return NULL;
}

const char *xlsx_target(const Relations *relations, const char *type) {
  for (int32_t at = 0; at < relations->count; at++) {
    if (!strcmp(relations->items[at].type, type) && !relations->items[at].external) {
      return relations->items[at].target;
    }
  }
  return NULL;
}

/* ----------------------------------------------------------------------- drawings */

/* 20.1.10.16: twelve thousand seven hundred English metric units make a point. */
#define UNITS_PER_POINT 12700.0

typedef struct {
  Package *package;
  Workbook *book;
  XmlReader *xml;
  const XlsxLooks *looks;
  int32_t sheet;
  Relations relations;
  Drawings *objects;
  Pictures *pictures;
} Input;

static bool in_place(const Input *in, const char *name) {
  return xml_is(in->xml, PLACES, name);
}

static bool in_drawing(const Input *in, const char *name) {
  return xml_is(in->xml, DRAWING, name);
}

/* 20.5.2.5 and 20.5.2.32 */
static void read_corner(Input *in, int32_t *row, int32_t *column, double *left,
                        double *top) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    bool is_row = in_place(in, "row"), is_column = in_place(in, "col");
    bool down = in_place(in, "rowOff"), across = in_place(in, "colOff");
    size_t length;
    const char *text = xml_content(in->xml, &length);
    int64_t number = xml_integer(text, 0);
    int32_t limit = is_row ? WORKBOOK_ROWS : WORKBOOK_COLUMNS;
    if (is_row || is_column) {
      *(is_row ? row : column) = number < 0        ? 0
                                 : number >= limit ? limit - 1
                                                   : (int32_t)number;
    } else if (down || across) {
      *(down ? top : left) = (double)number / UNITS_PER_POINT;
    }
  }
}

void read_paragraphs(XmlReader *xml, XmlText *text) {
  int depth = xml->depth;
  bool first = true;
  while (xml_child(xml, depth)) {
    if (!xml_is(xml, DRAWING, "p")) {
      continue;
    }
    xml_put(text, first ? "" : "\n");
    first = false;
    int paragraph = xml->depth;
    while (xml_child(xml, paragraph)) {
      if (xml_is(xml, DRAWING, "br")) {
        xml_put(text, "\n");
        continue;
      }
      int run = xml->depth;
      while (xml_child(xml, run)) {
        size_t length;
        if (xml_is(xml, DRAWING, "t")) {
          const char *part = xml_content(xml, &length);
          xml_put_bytes(text, part ? part : "", part ? length : 0);
        }
      }
    }
  }
}

static void read_line(Input *in, Shape *shape) {
  int depth = in->xml->depth;
  int64_t width = xml_integer(attribute(in->xml, "w"), 9525);
  shape->width = (double)width / UNITS_PER_POINT;
  while (xml_child(in->xml, depth)) {
    const char *type = attribute(in->xml, "type");
    bool arrow = type && strcmp(type, "none") != 0;
    if (in_drawing(in, "noFill")) {
      shape->no_line = true;
    } else if (in_drawing(in, "solidFill")) {
      shape->line = xlsx_drawing_color(in->xml, in->looks);
    } else if (in_drawing(in, "headEnd")) {
      shape->arrow_start = arrow;
    } else if (in_drawing(in, "tailEnd")) {
      shape->arrow_end = arrow;
    }
  }
}

static void read_shape(Input *in, Shape *shape) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (in_drawing(in, "xfrm")) {
      shape->flip_across = xml_true(attribute(in->xml, "flipH"), false);
      shape->flip_down = xml_true(attribute(in->xml, "flipV"), false);
    } else if (in_drawing(in, "prstGeom")) {
      shape->form = keep(in->book, attribute(in->xml, "prst"));
    } else if (in_drawing(in, "solidFill")) {
      shape->fill = xlsx_drawing_color(in->xml, in->looks);
    } else if (in_drawing(in, "noFill")) {
      shape->no_fill = true;
    } else if (in_drawing(in, "ln")) {
      read_line(in, shape);
    }
  }
}

/* The object of an anchor with everything in it. */
static void read_content(Input *in, Shape *shape) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (in_place(in, "cNvPr")) {
      shape->name = keep(in->book, attribute(in->xml, "name"));
    } else if (in_place(in, "spPr")) {
      read_shape(in, shape);
    } else if (in_place(in, "txBody")) {
      read_paragraphs(in->xml, &shape->text);
    } else if (in_drawing(in, "blip")) {
      if (xml_get(in->xml, OFFICE_RELATIONS, "link")) {
        in->book->xlsx_omissions |= OMIT_LINKED_IMAGE;
      }
      const char *id = xml_get(in->xml, OFFICE_RELATIONS, "embed");
      const Relation *relation = xlsx_relation(&in->relations, id);
      shape->picture = relation && !relation->external ? relation->target : NULL;
    } else if (in_drawing(in, "srcRect")) {
      static const char *const sides[4] = {"t", "b", "l", "r"};
      for (int at = 0; at < 4; at++) {
        shape->cut[at] = (double)xml_integer(attribute(in->xml, sides[at]), 0) / 100000;
      }
    } else if (xml_is(in->xml, CHART, "chart")) {
      const char *id = xml_get(in->xml, OFFICE_RELATIONS, "id");
      const Relation *relation = xlsx_relation(&in->relations, id);
      shape->chart = relation && !relation->external ? relation->target : NULL;
    } else if (in_place(in, "nvPicPr") || in_place(in, "nvSpPr") ||
               in_place(in, "nvCxnSpPr") || in_place(in, "nvGraphicFramePr") ||
               in_place(in, "blipFill") || in_drawing(in, "graphic") ||
               in_drawing(in, "graphicData")) {
      read_content(in, shape);
    }
  }
}

static void read_anchor(Input *in) {
  Anchor anchor;
  Shape shape;
  memset(&anchor, 0, sizeof anchor);
  memset(&shape, 0, sizeof shape);
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (in_place(in, "from")) {
      anchor.from = true;
      read_corner(in, &anchor.row, &anchor.column, &anchor.left, &anchor.top);
    } else if (in_place(in, "to")) {
      anchor.to = true;
      read_corner(in, &anchor.last_row, &anchor.last_column, &anchor.right,
                  &anchor.bottom);
    } else if (in_place(in, "pos")) {
      anchor.left = (double)xml_integer(attribute(in->xml, "x"), 0) / UNITS_PER_POINT;
      anchor.top = (double)xml_integer(attribute(in->xml, "y"), 0) / UNITS_PER_POINT;
    } else if (in_place(in, "ext")) {
      anchor.size = true;
      anchor.width = (double)xml_integer(attribute(in->xml, "cx"), 0) / UNITS_PER_POINT;
      anchor.height =
          (double)xml_integer(attribute(in->xml, "cy"), 0) / UNITS_PER_POINT;
    } else if (in_place(in, "grpSp")) {
      in->book->xlsx_omissions |= OMIT_GROUP;
    } else if (in_place(in, "pic") || in_place(in, "sp") || in_place(in, "cxnSp") ||
               in_place(in, "graphicFrame")) {
      read_content(in, &shape);
      shape_add(in->package, in->sheet, in->objects, in->pictures, &shape, &anchor);
      xml_free(&shape.text);
      memset(&shape, 0, sizeof shape);
    }
  }
}

bool xlsx_read_drawing(Package *package, const XlsxLooks *looks, const char *part,
                       int32_t sheet, Drawings *objects, Pictures *pictures) {
  Input in;
  memset(&in, 0, sizeof in);
  in.package = package;
  in.book = package->book;
  in.xml = package->xml;
  in.looks = looks;
  in.sheet = sheet;
  in.objects = objects;
  in.pictures = pictures;
  xlsx_relations(package, part, &in.relations);
  if (package_open(package, part, xlsx_spaces)) {
    while (!in.book->failed && xml_child(in.xml, 1)) {
      if (in_place(&in, "twoCellAnchor") || in_place(&in, "oneCellAnchor") ||
          in_place(&in, "absoluteAnchor")) {
        read_anchor(&in);
      }
    }
  }
  for (int32_t at = 0; at < objects->frame_count && !in.book->failed; at++) {
    XmlText element = {NULL, 0, 0, false};
    const Frame *frame = &objects->frames[at];
    WorkbookObject *object = &objects->items[frame->object];
    if (frame->place &&
        xlsx_read_chart(package, looks, frame->part, frame->place, &element) &&
        !element.failed) {
      object->element = workbook_text(in.book, element.text, element.length);
    } else {
      in.book->xlsx_omissions |= OMIT_CHART;
    }
    xml_free(&element);
  }
  free(in.relations.items);
  return !in.book->failed;
}
