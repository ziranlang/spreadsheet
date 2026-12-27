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
  bool choice[XML_DEPTH + 1];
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

/* ECMA-376 part 1 §20.1.7, CT_GroupTransform2D and CT_Transform2D.
 * Child coordinates stay in EMUs until mapped into sheet points. */
typedef struct {
  double x, y, w, h, child_x, child_y, child_w, child_h;
  double degrees;
  bool offset, extent, origin, flip_x, flip_y, unsupported, linked;
} Transform;

static void read_transform(Input *in, Transform *t) {
  XmlReader *xml = in->xml;
  int depth = xml->depth;
  const char *horizontal = attribute(xml, "flipH"), *vertical = attribute(xml, "flipV");
  t->flip_x = xml_true(horizontal, false);
  t->flip_y = xml_true(vertical, false);
  if ((horizontal && !t->flip_x && strcmp(horizontal, "0") &&
       strcmp(horizontal, "false")) ||
      (vertical && !t->flip_y && strcmp(vertical, "0") && strcmp(vertical, "false"))) {
    t->unsupported = true;
  }
  const char *angle = attribute(xml, "rot");
  int64_t rotation = angle ? xml_integer(angle, INT64_MIN) : 0;
  if (rotation < INT32_MIN || rotation > INT32_MAX) {
    t->unsupported = true;
  }
  rotation %= 21600000;
  if (rotation == 10800000 || rotation == -10800000) {
    t->flip_x = !t->flip_x;
    t->flip_y = !t->flip_y;
  } else {
    t->degrees = rotation / 60000.0;
  }
  while (xml_child(xml, depth)) {
    bool size = in_drawing(in, "ext") || in_drawing(in, "chExt");
    int64_t a = xml_integer(attribute(xml, size ? "cx" : "x"), INT64_MIN);
    int64_t b = xml_integer(attribute(xml, size ? "cy" : "y"), INT64_MIN);
    if (a == INT64_MIN || b == INT64_MIN) {
      t->unsupported = true;
    } else if (in_drawing(in, "off")) {
      t->offset = true;
      t->x = a;
      t->y = b;
    } else if (in_drawing(in, "ext")) {
      t->extent = a >= 0 && b >= 0;
      t->unsupported |= !t->extent;
      t->w = a;
      t->h = b;
    } else if (in_drawing(in, "chOff")) {
      t->origin = true;
      t->child_x = a;
      t->child_y = b;
    } else if (in_drawing(in, "chExt")) {
      t->child_w = a;
      t->child_h = b;
    }
  }
}

static void read_shape(Input *in, Shape *shape, Transform *t) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (in_drawing(in, "xfrm")) {
      read_transform(in, t);
      shape->flip_across = t->flip_x;
      shape->flip_down = t->flip_y;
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

/* AlternateContent can wrap the anchor or frame. Enter only the ChartEx
 * choice, then resume at the original depth, skipping the fallback. */
static bool drawing_child(Input *in, int depth) {
  XmlReader *xml = in->xml;
  if (in->choice[depth]) {
    if (xml_child(xml, depth + 2)) return true;
    in->choice[depth] = false;
  }
  while (xml_child(xml, depth)) {
    if (!xml_is(xml, COMPAT, "AlternateContent")) return true;
    while (xml->depth > depth) {
      XmlEvent event = xml_next(xml);
      if (event == XML_FAILED || event == XML_END) return false;
      if (event != XML_OPEN) continue;
      if (xml->depth == depth + 2 && xml_is(xml, COMPAT, "Choice")) {
        const char *requires = attribute(xml, "Requires");
        if (xml_prefix_is(xml, requires, CHART_EX)) {
          if (xml_child(xml, depth + 2)) {
            in->choice[depth] = true;
            return true;
          }
          continue;
        }
      }
      if (xml_is(xml, CHART_EX, "chart") || xml_is(xml, CHART, "chart")) {
        in->book->xlsx_omissions |= OMIT_CHART;
      }
    }
  }
  return false;
}

static void read_content(Input *in, Shape *shape, Transform *t) {
  int depth = in->xml->depth;
  while (drawing_child(in, depth)) {
    if (in_place(in, "cNvPr")) {
      shape->name = keep(in->book, attribute(in->xml, "name"));
    } else if (in_place(in, "spPr")) {
      read_shape(in, shape, t);
    } else if (in_place(in, "xfrm")) {
      read_transform(in, t);
    } else if (in_place(in, "txBody")) {
      read_paragraphs(in->xml, &shape->text);
    } else if (in_drawing(in, "blip")) {
      /* §20.1.8.13 blip. Resolve only package image relationships.
       * An embedded image can coexist with a live external link. */
      const char *link = xml_get(in->xml, OFFICE_RELATIONS, "link");
      const char *embed = xml_get(in->xml, OFFICE_RELATIONS, "embed");
      t->linked = link != NULL;
      const Relation *relation = xlsx_relation(&in->relations, embed ? embed : link);
      if (relation && !relation->external && !strcmp(relation->type, "image")) {
        shape->picture = relation->target;
      }
      if (link && (embed || !shape->picture)) {
        in->book->xlsx_omissions |= OMIT_LINKED_IMAGE;
      }
    } else if (in_drawing(in, "tile")) {
      t->unsupported = true;
    } else if (in_drawing(in, "srcRect")) {
      static const char *const sides[4] = {"t", "b", "l", "r"};
      for (int at = 0; at < 4; at++) {
        const char *side = attribute(in->xml, sides[at]);
        int64_t value = side ? xml_integer(side, INT64_MIN) : 0;
        t->unsupported |= value < INT32_MIN || value > INT32_MAX;
        shape->cut[at] = (double)value / 100000;
      }
    } else if (xml_is(in->xml, CHART_EX, "chart")) {
      const Relation *relation = xlsx_relation(&in->relations, xml_get(in->xml, OFFICE_RELATIONS, "id"));
      if (relation && !relation->external && !strcmp(relation->type, "chartEx")) {
        shape->chart = relation->target;
      }
      in->book->xlsx_omissions |= OMIT_CHART;
    } else if (xml_is(in->xml, CHART, "chart")) {
      const char *id = xml_get(in->xml, OFFICE_RELATIONS, "id");
      const Relation *relation = xlsx_relation(&in->relations, id);
      if (relation && !relation->external && !strcmp(relation->type, "chart")) {
        shape->chart = relation->target;
      } else {
        in->book->xlsx_omissions |= OMIT_CHART;
      }
    } else if (in_place(in, "nvPicPr") || in_place(in, "nvSpPr") ||
               in_place(in, "nvCxnSpPr") || in_place(in, "nvGraphicFramePr") ||
               in_place(in, "blipFill") || in_drawing(in, "graphic") ||
               in_drawing(in, "graphicData")) {
      read_content(in, shape, t);
    }
  }
}

/* A signed scale composes each group's reflection around its own center
 * with that of its parent. The outer rectangle comes from the sheet anchor. */
typedef struct {
  double x, y, sx, sy;
} Mapping;

static Mapping rectangle(const Mapping *parent, const Transform *t) {
  Mapping box = {parent->x + t->x * parent->sx, parent->y + t->y * parent->sy,
                 t->w * parent->sx, t->h * parent->sy};
  if (t->flip_x) {
    box.x += box.sx;
    box.sx = -box.sx;
  }
  if (t->flip_y) {
    box.y += box.sy;
    box.sy = -box.sy;
  }
  return box;
}

static bool is_object(Input *in) {
  return in_place(in, "pic") || in_place(in, "sp") || in_place(in, "cxnSp") ||
         in_place(in, "graphicFrame");
}

static void anchor_box(Input *in, const Anchor *anchor, Transform *t) {
  t->x = anchor->left;
  t->y = anchor->top;
  if (anchor->from) {
    t->x += workbook_distance(in->book, in->sheet, false, 0, anchor->column);
    t->y += workbook_distance(in->book, in->sheet, true, 0, anchor->row);
  }
  t->w = anchor->to
             ? workbook_distance(in->book, in->sheet, false, 0, anchor->last_column) +
                   anchor->right - t->x
             : anchor->width;
  t->h = anchor->to
             ? workbook_distance(in->book, in->sheet, true, 0, anchor->last_row) +
                   anchor->bottom - t->y
             : anchor->height;
  t->offset = t->extent = anchor->size || (anchor->from && anchor->to);
}

static void read_object(Input *in, const Anchor *anchor, const Mapping *parent) {
  Shape shape = {0};
  Transform t = {0};
  Anchor child = {0};
  bool picture = in_place(in, "pic");
  read_content(in, &shape, &t);
  int before = in->objects->count;
  if (parent) {
    Mapping box = rectangle(parent, &t);
    child.size = true;
    child.left = box.x + fmin(0, box.sx);
    child.top = box.y + fmin(0, box.sy);
    child.width = fabs(box.sx);
    child.height = fabs(box.sy);
    shape.flip_across = signbit(box.sx);
    shape.flip_down = signbit(box.sy);
    anchor = &child;
    if (!t.offset || !t.extent || t.unsupported || (!picture && t.degrees) ||
        !isfinite(child.left + child.top + child.width + child.height)) {
      anchor = NULL;
    }
  }
  bool transformed = picture && (t.degrees || shape.flip_across || shape.flip_down);
  if (picture && t.unsupported) {
    anchor = NULL;
  } else if (transformed && anchor && shape.picture) {
    // A reflection outside a rotation reverses the sense of that rotation.
    if (parent && (signbit(parent->sx) != signbit(parent->sy))) {
      t.degrees = -t.degrees;
    }
    anchor_box(in, anchor, &t);
    child = (Anchor){
        .size = t.extent, .left = t.x, .top = t.y, .width = t.w, .height = t.h};
    shape.rendered =
        picture_transform(in->package, in->pictures, &shape, &child, t.degrees);
    anchor = shape.rendered ? &child : NULL;
  }
  if (anchor && (!picture || shape.picture)) {
    shape_add(in->package, in->sheet, in->objects, in->pictures, &shape, anchor);
  }
  if (before == in->objects->count) {
    if (picture && (transformed || t.unsupported)) {
      in->book->xlsx_omissions |= OMIT_PICTURE_TRANSFORM;
    }
    if (parent) {
      in->book->xlsx_omissions |= OMIT_GROUP;
    }
    if (t.linked) {
      in->book->xlsx_omissions |= OMIT_LINKED_IMAGE;
    }
  }
  xml_free(&shape.text);
}

static void read_group(Input *in, const Mapping *parent, const Anchor *anchor) {
  int depth = in->xml->depth;
  int before = in->objects->count;
  Mapping map = {0};
  bool valid = false;
  while (drawing_child(in, depth)) {
    if (in_place(in, "grpSpPr")) {
      Transform t = {0};
      while (xml_child(in->xml, depth + 1)) {
        if (in_drawing(in, "xfrm")) {
          read_transform(in, &t);
        }
      }
      if (anchor) {
        anchor_box(in, anchor, &t);
      }
      valid = t.offset && t.extent && t.origin && !t.unsupported && !t.degrees && t.child_w > 0 &&
              t.child_h > 0 && t.w > 0 && t.h > 0;
      if (valid) {
        map = rectangle(parent, &t);
        map.sx /= t.child_w;
        map.sy /= t.child_h;
        map.x -= t.child_x * map.sx;
        map.y -= t.child_y * map.sy;
      }
    } else if (valid && in_place(in, "grpSp")) {
      read_group(in, &map, NULL);
    } else if (valid && is_object(in)) {
      read_object(in, NULL, &map);
    } else if (!in_place(in, "nvGrpSpPr")) {
      in->book->xlsx_omissions |= OMIT_GROUP;
    }
  }
  if (before == in->objects->count) {
    in->book->xlsx_omissions |= OMIT_GROUP;
  }
}

static void read_anchor(Input *in) {
  Anchor anchor;
  memset(&anchor, 0, sizeof anchor);
  int depth = in->xml->depth;
  while (drawing_child(in, depth)) {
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
      Mapping sheet = {0, 0, 1, 1};
      read_group(in, &sheet, &anchor);
    } else if (is_object(in)) {
      read_object(in, &anchor, NULL);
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
    while (!in.book->failed && drawing_child(&in, 1)) {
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
