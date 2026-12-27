#include "xlsx.h"

/* ECMA-376 Part 1, 18.3.1: cfRule, cfvo, colorScale, dataBar and iconSet.
 * The same grammar is used in our save extension. */
enum { SCALE, BAR, ICON };

enum { LOW, HIGH, NUMBER, PERCENT, PERCENTILE, EXPRESSION };

static const char *const kinds[] = {"colorScale", "dataBar", "iconSet"};
static const char *const limits[] = {"min",     "max",        "num",
                                     "percent", "percentile", "formula"};
static const char *const sets[] = {"3Arrows",         "3ArrowsGray",     "3Flags",
                                   "3TrafficLights1", "3TrafficLights2", "3Signs",
                                   "3Symbols",        "3Symbols2",       "4Arrows",
                                   "4ArrowsGray",     "4RedToBlack",     "4Rating",
                                   "4TrafficLights",  "5Arrows",         "5ArrowsGray",
                                   "5Rating",         "5Quarters",       NULL};
const char *xlsx_icon_set(const char *set) {
  for (int i = 0; set && sets[i]; i++) {
    if (!strcmp(sets[i], set)) return sets[i];
  }
  return NULL;
}

typedef struct Visual Visual;

struct Visual {
  Visual *next;
  int64_t priority;
  int kind, count, type[5];
  const char *formula[5];
  bool valid;
  double value[5], min_length, max_length;
  bool inclusive[5], reverse, hide;
  const char *set;
  uint32_t colors[3];
  /* The thresholds are shared by all ranges of a rule. */
  uint64_t generation;
  int32_t sheet;
  double threshold[5];
  int32_t ranges;
  WorkbookArea *areas;
};

static Visual *allocate_visual(Workbook *book, int32_t ranges) {
  Visual *v = formula_allocate(&book->visual_storage,
                               sizeof *v + sizeof(WorkbookArea) * ranges);
  if (!v) {
    book->failed = true;
    return NULL;
  }
  *v = (Visual){0};
  v->sheet = -1;
  v->areas = (WorkbookArea *)(v + 1);
  return v;
}

static void shift_visuals(Workbook *book, Sheet *sheet, const FormulaEdit *edit,
                          bool local) {
  Visual **tail = &sheet->visuals;
  for (Visual *old = sheet->visuals; old; old = old->next) {
    Visual *v = allocate_visual(book, local ? old->ranges : 0);
    if (!v) {
      return;
    }
    *v = *old;
    v->sheet = -1;
    if (local) {
      v->areas = (WorkbookArea *)(v + 1);
      v->ranges = 0;
      for (int i = 0; i < old->ranges; i++) {
        WorkbookArea a = old->areas[i];
        if (edit->rows
                ? workbook_shift_ends(edit, WORKBOOK_ROWS, &a.top, &a.bottom)
                : workbook_shift_ends(edit, WORKBOOK_COLUMNS, &a.left, &a.right)) {
          v->areas[v->ranges++] = a;
        }
      }
    }
    if (v->ranges) {
      for (int i = 0; i < v->count; i++) {
        const char *text = v->formula[i];
        if (!text) {
          continue;
        }
        FormulaTree *tree = formula_parse(text, strlen(text));
        if (!tree) {
          book->failed = true;
          return;
        }
        FormulaText next = {.arena = &book->visual_storage};
        if (formula_shift(tree, edit, local, &next)) {
          v->formula[i] = next.text;
        }
        formula_tree_free(tree);
        if (next.failed) {
          book->failed = true;
          return;
        }
      }
      *tail = v;
      tail = &v->next;
    }
  }
  *tail = NULL;
}

void workbook_shift_visuals(Workbook *book, Sheet *sheet, const FormulaEdit *edit) {
  shift_visuals(book, sheet, edit, true);
  for (int32_t i = 0; i < book->sheet_count && !book->failed; i++) {
    Sheet *other = book->sheets[i];
    if (other == sheet) {
      continue;
    }
    bool references = false;
    for (Visual *v = other->visuals; v && !references; v = v->next) {
      for (int j = 0; j < v->count; j++) {
        references |= v->formula[j] && strchr(v->formula[j], '!');
      }
    }
    if (references && (other = workbook_edit(book, i))) {
      shift_visuals(book, other, edit, false);
    }
  }
}

static const char *attr_visual(XmlReader *xml, const char *name) {
  return xml_get(xml, XML_NONE, name);
}

static bool attach_visual(Loader *loader, Sheet *sheet, const char *areas, const Visual *rule) {
  int ranges = 0;
  WorkbookArea a;
  for (const char *p = areas; (p = next_area(p, &a));) {
    ranges++;
  }
  if (!ranges || !loader_room(loader, sizeof(Visual) + ranges * sizeof a)) {
    return false;
  }
  Visual *v = allocate_visual(loader->book, ranges);
  if (!v) {
    return false;
  }
  *v = *rule;
  v->areas = (WorkbookArea *)(v + 1);
  for (const char *p = areas; (p = next_area(p, &a));) {
    v->areas[v->ranges++] = a;
  }
  v->next = sheet->visuals;
  sheet->visuals = v;
  return true;
}

static bool read_visual(Loader *loader, XmlReader *xml, Package *package, XlsxLooks *looks,
                        Visual *v, int space, int kind, int64_t priority) {
  int depth = xml->depth, colors = 0;
  v->kind = kind;
  v->priority = priority;
  v->hide = !xml_true(attr_visual(xml, "showValue"), true);
  v->reverse = xml_true(attr_visual(xml, "reverse"), false);
  v->min_length = xml_number(attr_visual(xml, "minLength"), 10);
  v->max_length = xml_number(attr_visual(xml, "maxLength"), 90);
  if (!(v->min_length >= 0 && v->min_length <= v->max_length && v->max_length <= 100)) {
    return false;
  }
  if (kind == ICON) {
    const char *set = attr_visual(xml, "iconSet");
    if (!set) {
      set = "3TrafficLights1";
    }
    if (space == X14 && xml_true(attr_visual(xml, "custom"), false)) return false;
    v->set = space != MAIN && !strcmp(set, "3Stars") ? "3Stars" : xlsx_icon_set(set);
    if (space == X14 && strcmp(set, "3Stars")) return false;
    if (!v->set) {
      return false;
    }
  }
  while (xml_child(xml, depth)) {
    if (xml_is(xml, space, "cfvo") && v->count < 5) {
      int i = v->count++, t = 0;
      const char *type = attr_visual(xml, "type");
      while (type && t <= EXPRESSION && strcmp(type, limits[t])) {
        t++;
      }
      if (!type || t > EXPRESSION) {
        return false;
      }
      v->type[i] = t;
      v->inclusive[i] = xml_true(attr_visual(xml, "gte"), true);
      const char *val = attr_visual(xml, "val");
      if (space == X14 && t >= NUMBER) {
        size_t length;
        if (!xml_child(xml, depth + 1) || !xml_is(xml, EXCEL_MAIN, "f")) return false;
        val = xml_content(xml, &length);
      }
      if (t == EXPRESSION) {
        if (!val || !*val) {
          return false;
        }
        XmlText text = {0};
        xml_put(&text, "=");
        val += *val == '=';
        if (package) {
          xlsx_plain_formula(&text, val, strlen(val));
        } else {
          xml_put(&text, val);
        }
        FormulaTree *tree = text.failed ? NULL : formula_parse(text.text, text.length);
        if (tree && loader_room(loader, text.length + 1)) {
          char *saved =
              formula_allocate(&loader->book->visual_storage, text.length + 1);
          if (saved) {
            v->formula[i] = memcpy(saved, text.text, text.length + 1);
          } else {
            loader->book->failed = true;
          }
        }
        formula_tree_free(tree);
        xml_free(&text);
        if (!v->formula[i]) {
          return false;
        }
        continue;
      }
      double x = t < NUMBER ? 0 : xml_number(val, NAN);
      if (!isfinite(x) || (t > NUMBER && (x < 0 || x > 100))) {
        return false;
      }
      v->value[i] = x;
    } else if (kind != ICON && xml_is(xml, space, "color") && colors < 3) {
      int64_t c = package ? (int64_t)xlsx_color(package, looks, 0)
                          : xml_integer(attr_visual(xml, "rgba"), 0);
      if (c <= 0 || c > UINT32_MAX) {
        return false;
      }
      v->colors[colors++] = (uint32_t)c;
    } else {
      return false;
    }
  }
  if (kind == ICON  ? (colors || v->count != v->set[0] - '0')
      : kind == BAR ? (colors != 1 || v->count != 2)
                    : (colors < 2 || colors != v->count)) {
    return false;
  }
  return true;
}

/* MS-XLSX puts xm:sqref after the rules. Delay attaching until it is known. */
void xlsx_extended_icons(Package *package, Sheet *sheet) {
  XmlReader *xml = package->xml;
  int depth = xml->depth;
  Visual rule = {.sheet = -1};
  bool ready = false;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, X14, "cfRule")) {
      const char *type = attr_visual(xml, "type");
      int64_t priority = xml_integer(attr_visual(xml, "priority"), 0);
      if (ready || !type || strcmp(type, "iconSet") || priority <= 0 ||
          !xml_child(xml, depth + 1) || !xml_is(xml, X14, "iconSet") ||
          !read_visual(package->loader, xml, package, NULL, &rule, X14, ICON, priority)) return;
      ready = true;
    } else if (ready && xml_is(xml, EXCEL_MAIN, "sqref")) {
      size_t length;
      const char *areas = xml_content(xml, &length);
      if (areas) attach_visual(package->loader, sheet, areas, &rule);
      return;
    }
  }
}

static bool parse_visual(Loader *loader, Sheet *sheet, XmlReader *xml, Package *package,
                         XlsxLooks *looks, const char *areas, int kind, int64_t priority) {
  Visual rule = {.sheet = -1};
  /* ODS supplies sqref in the current element's transient attribute storage. */
  if (!package && areas) areas = workbook_text(loader->book, areas, strlen(areas));
  return read_visual(loader, xml, package, looks, &rule, package ? MAIN : VISUAL_XML,
                     kind, priority) && attach_visual(loader, sheet, areas, &rule);
}

bool xlsx_visual(Package *package, XlsxLooks *looks, Sheet *sheet, const char *areas,
                 const char *type, int64_t order) {
  XmlReader *xml = package->xml;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    for (int k = 0; k < 3; k++) {
      if (!strcmp(type, kinds[k]) && xml_is(xml, MAIN, type)) {
        return parse_visual(package->loader, sheet, xml, package, looks, areas, k,
                            order);
      }
    }
  }
  return false;
}

void read_visuals(Loader *loader, Sheet *sheet, XmlReader *xml) {
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    for (int k = 0; k < 3; k++) {
      if (xml_is(xml, VISUAL_XML, kinds[k])) {
        parse_visual(loader, sheet, xml, NULL, NULL, attr_visual(xml, "sqref"), k,
                     xml_integer(attr_visual(xml, "priority"), 0));
        break;
      }
    }
  }
}

void put_visuals(XmlText *out, const Sheet *sheet) {
  if (!sheet->visuals) {
    return;
  }
  xml_put(out, "<zv:visuals xmlns:zv=\"" VISUAL_NAMESPACE "\">");
  for (Visual *v = sheet->visuals; v; v = v->next) {
    xml_put(out, "<zv:");
    xml_put(out, kinds[v->kind]);
    xml_put(out, " sqref=\"");
    for (int i = 0; i < v->ranges; i++) {
      if (i) {
        xml_put(out, " ");
      }
      put_area(out, &v->areas[i]);
    }
    xml_put(out, "\"");
    xml_put_integer(out, "priority", v->priority);
    if (v->hide) {
      xml_put_attribute(out, "showValue", "0");
    }
    if (v->reverse) {
      xml_put_attribute(out, "reverse", "1");
    }
    if (v->set) {
      xml_put_attribute(out, "iconSet", v->set);
    }
    if (v->kind == BAR) {
      xml_put_number(out, "minLength", v->min_length);
      xml_put_number(out, "maxLength", v->max_length);
    }
    xml_put(out, ">");
    for (int i = 0; i < v->count; i++) {
      xml_put(out, "<zv:cfvo");
      xml_put_attribute(out, "type", limits[v->type[i]]);
      if (v->formula[i]) {
        xml_put_attribute(out, "val", v->formula[i] + 1);
      } else {
        xml_put_number(out, "val", v->value[i]);
      }
      if (!v->inclusive[i]) {
        xml_put_attribute(out, "gte", "0");
      }
      xml_put(out, "/>");
    }
    for (int i = 0; i < 3 && v->colors[i]; i++) {
      xml_put(out, "<zv:color");
      xml_put_integer(out, "rgba", v->colors[i]);
      xml_put(out, "/>");
    }
    xml_put(out, "</zv:");
    xml_put(out, kinds[v->kind]);
    xml_put(out, ">");
  }
  xml_put(out, "</zv:visuals>");
}

static int visual_compare(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return (x > y) - (x < y);
}

static bool covered(const Visual *v, int n, int32_t row, int32_t col) {
  for (int i = 0; i < n; i++) {
    WorkbookArea a = v->areas[i];
    if (row >= a.top && row <= a.bottom && col >= a.left && col <= a.right) {
      return true;
    }
  }
  return false;
}

static bool thresholds(Workbook *book, int32_t sheet, Visual *v) {
  if (v->sheet == sheet && v->generation == book->visual_generation) {
    return v->valid;
  }
  bool sort = false;
  double lo = INFINITY, hi = -INFINITY, *items = NULL;
  int32_t n = 0, room = 0;
  for (int i = 0; i < v->count; i++) {
    sort |= v->type[i] == PERCENTILE;
  }
  for (int i = 0; i < v->ranges; i++) {
    Cursor c = workbook_cursor(&book->sheets[sheet]->cells, &v->areas[i]);
    while (workbook_next(&c)) {
      Value val = workbook_value(book, sheet, c.row, c.column);
      if (val.kind != FORMULA_NUMBER || !isfinite(val.as.number)) {
        continue;
      }
      double x = val.as.number;
      if (x < lo) {
        lo = x;
      }
      if (x > hi) {
        hi = x;
      }
      if (sort && !covered(v, i, c.row, c.column)) {
        if (!workbook_grow(book, (void **)&items, &room, n, sizeof *items)) {
          free(items);
          return false;
        }
        items[n++] = x;
      }
    }
  }
  if (!isfinite(lo) || (sort && !n)) {
    free(items);
    return false;
  }
  if (sort) {
    qsort(items, n, sizeof *items, visual_compare);
  }
  v->valid = true;
  for (int i = 0; i < v->count; i++) {
    double x = v->value[i], p = x / 100;
    switch (v->type[i]) {
    case EXPRESSION: {
      /* One scalar per cfvo, anchored at the first cell of sqref. */
      const char *text = v->formula[i];
      FormulaTree *tree = formula_parse(text, strlen(text));
      if (!tree) {
        free(items);
        return false;
      }
      FormulaArena arena = {0};
      FormulaContext context = {.host = &book->cells,
                                .arena = &arena,
                                .tree = tree,
                                .sheet = sheet,
                                .row = v->areas[0].top,
                                .column = v->areas[0].left,
                                .from_1904 = book->from_1904};
      Value value = workbook_evaluate(book, &context);
      if (value.kind == FORMULA_NUMBER && isfinite(value.as.number)) {
        x = value.as.number;
      } else {
        v->valid = false;
      }
      formula_arena_free(&arena);
      formula_tree_free(tree);
      break;
    }
    case LOW:
      x = lo;
      break;
    case HIGH:
      x = hi;
      break;
    case PERCENT:
      x = (1 - p) * lo + p * hi;
      break;
    case PERCENTILE: {
      double at = p * (n - 1);
      int32_t j = (int32_t)at;
      double f = at - j;
      x = f ? (1 - f) * items[j] + f * items[j + 1] : items[j];
      break;
    }
    }
    v->threshold[i] = x;
  }
  free(items);
  v->sheet = sheet;
  v->generation = book->visual_generation;
  return v->valid;
}

static double fraction(double x, double a, double b) {
  if (x <= a) {
    return 0;
  }
  if (x >= b) {
    return 1;
  }
  return isfinite(b - a) ? (x - a) / (b - a) : (x / 2 - a / 2) / (b / 2 - a / 2);
}

static uint32_t blend_visual(uint32_t a, uint32_t b, double f) {
  uint32_t color = 0;
  for (int i = 0; i < 32; i += 8) {
    color |= (uint32_t)((1 - f) * ((a >> i) & 255) + f * ((b >> i) & 255) + 0.5) << i;
  }
  return color;
}

WorkbookVisual workbook_visual(Workbook *book, int32_t sheet, int32_t row,
                               int32_t col) {
  WorkbookVisual result = {0};
  if (sheet < 0 || sheet >= book->sheet_count || !book->sheets[sheet]->visuals) {
    return result;
  }
  Value value = workbook_value(book, sheet, row, col);
  if (value.kind != FORMULA_NUMBER || !isfinite(value.as.number)) {
    return result;
  }
  double x = value.as.number;
  /* Select winners before scanning any rule's cells. */
  Visual *best[3] = {NULL, NULL, NULL};
  for (Visual *v = book->sheets[sheet]->visuals; v; v = v->next) {
    if ((!best[v->kind] || v->priority < best[v->kind]->priority) &&
        covered(v, v->ranges, row, col)) {
      best[v->kind] = v;
    }
  }
  for (int k = 0; k < 3; k++) {
    Visual *v = best[k];
    if (!v || !thresholds(book, sheet, v)) {
      continue;
    }
    double *t = v->threshold;
    if (v->kind == SCALE && !result.fill) {
      int i = v->count == 3 && x > t[1];
      result.fill =
          blend_visual(v->colors[i], v->colors[i + 1], fraction(x, t[i], t[i + 1]));
    }
    if (v->kind == ICON && !result.icon_set) {
      int i = 0;
      while (i + 1 < v->count &&
             (x > t[i + 1] || (v->inclusive[i + 1] && x == t[i + 1]))) {
        i++;
      }
      result.icon_set = v->set;
      result.icon = v->reverse ? v->count - 1 - i : i;
      result.hide_value |= v->hide;
    }
    if (v->kind == BAR && !result.bar_color) {
      double zero = fraction(0, t[0], t[1]), end = fraction(x, t[0], t[1]);
      double base = v->min_length / 100, extent = v->max_length / 100 - base;
      result.bar_color = v->colors[0];
      result.hide_value |= v->hide;
      result.bar_start = zero;
      result.bar_end = zero + (end - zero) * extent +
                       (x < 0   ? -zero
                        : x > 0 ? 1 - zero
                                : 0) *
                           base;
    }
  }
  return result;
}
