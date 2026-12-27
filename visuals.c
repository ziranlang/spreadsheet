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

static const char *extended_set(const char *set) {
  static const char *const extra[] = {"3Stars", "3Triangles", "5Boxes", "NoIcons"};
  for (int i = 0; i < 4; i++) {
    if (same_text(set, extra[i])) return extra[i];
  }
  return xlsx_icon_set(set);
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
  const char *set, *extension_id;
  const char *icons[5];
  int icon_ids[5];
  bool auto_low, auto_high, middle, rtl;
  uint32_t negative;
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
  int depth = xml->depth, colors = 0, icons = 0;
  bool custom = false;
  v->kind = kind;
  v->priority = priority;
  v->hide = !xml_true(attr_visual(xml, "showValue"), !v->hide);
  if (kind == BAR) {
    const char *axis = attr_visual(xml, "axisPosition");
    if (axis && !same_text(axis, "automatic") && !same_text(axis, "middle")) return false;
    v->middle = same_text(axis, "middle");
    v->rtl = same_text(attr_visual(xml, "direction"), "rightToLeft");
    v->negative = xml_integer(attr_visual(xml, "negativeRgba"), 0);
    v->auto_low = xml_true(attr_visual(xml, "autoLow"), false);
    v->auto_high = xml_true(attr_visual(xml, "autoHigh"), false);
  }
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
    custom = space != MAIN && xml_true(attr_visual(xml, "custom"), false);
    v->set = space == MAIN ? xlsx_icon_set(set) : extended_set(set);
    if (!v->set || same_text(v->set, "NoIcons")) return false;
    if (custom) v->reverse = false;
  }
  while (xml_child(xml, depth)) {
    if (xml_is(xml, space, "cfvo") && !icons && v->count < 5) {
      int i = v->count++, t = 0;
      const char *type = attr_visual(xml, "type");
      if (space == X14 && kind == BAR && same_text(type, "autoMin")) {
        v->auto_low = true;
        type = "min";
      } else if (space == X14 && kind == BAR && same_text(type, "autoMax")) {
        v->auto_high = true;
        type = "max";
      }
      while (type && t <= EXPRESSION && strcmp(type, limits[t])) {
        t++;
      }
      if (!type || t > EXPRESSION) {
        return false;
      }
      v->type[i] = t;
      v->inclusive[i] = xml_true(attr_visual(xml, "gte"), true);
      const char *val = attr_visual(xml, "val");
      if (space == X14) val = attr_visual(xml, "value");
      if (space == X14 && !val && t >= NUMBER) {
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
    } else if (custom && icons < 5 && xml_is(xml, space, "cfIcon")) {
      const char *set = extended_set(attr_visual(xml, "iconSet"));
      int64_t id = xml_integer(attr_visual(xml, "iconId"), -1);
      if (!set || id < 0 || id >= (same_text(set, "NoIcons") ? 1 : set[0] - '0')) return false;
      v->icons[icons] = set;
      v->icon_ids[icons++] = (int)id;
    } else if (space == X14 && kind == BAR && xml_is(xml, space, "negativeFillColor")) {
      v->negative = xlsx_color(package, looks, 0);
    } else if (space == X14 && kind == BAR && xml_is(xml, space, "axisColor")) {
      continue;
    } else if (kind != ICON && colors < 3 &&
               xml_is(xml, space, space == X14 && kind == BAR ? "fillColor" : "color")) {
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
  if (kind == BAR && !colors && v->colors[0]) colors = 1;
  if (custom) return v->count >= 3 && icons == v->count;
  if (kind == ICON  ? (colors || v->count != v->set[0] - '0')
      : kind == BAR ? (colors != 1 || v->count != 2)
                    : (colors < 2 || colors != v->count)) {
    return false;
  }
  return true;
}

/* MS-XLSX puts xm:sqref after the rules. Delay attaching until it is known. */
void xlsx_extended_visuals(Package *package, XlsxLooks *looks, Sheet *sheet) {
  XmlReader *xml = package->xml;
  int depth = xml->depth;
  Visual *pending = NULL;
  while (xml_child(xml, depth)) {
    if (xml_is(xml, X14, "cfRule")) {
      const char *type = attr_visual(xml, "type");
      int64_t priority = xml_integer(attr_visual(xml, "priority"), 0);
      int kind = same_text(type, "iconSet") ? ICON : same_text(type, "colorScale") ? SCALE
                       : same_text(type, "dataBar") ? BAR : -1;
      Visual rule = {.sheet = -1, .next = pending};
      /* Excel stores the positive fill and priority in the base rule. */
      const char *id = attr_visual(xml, "id");
      if (kind == BAR && id) {
        for (Visual *base = sheet->visuals; base; base = base->next) {
          if (base->kind == BAR && same_text(base->extension_id, id)) {
            priority = base->priority;
            rule.extension_id = base->extension_id;
            rule.colors[0] = base->colors[0];
            rule.hide = base->hide;
            break;
          }
        }
      }
      if (kind < 0 || priority <= 0 || !xml_child(xml, depth + 1) ||
          !xml_is(xml, X14, kinds[kind])) continue;
      if (read_visual(package->loader, xml, package, looks, &rule, X14, kind, priority) &&
          loader_room(package->loader, sizeof rule)) {
        pending = allocate_visual(package->book, 0);
        if (!pending) return;
        *pending = rule;
      }
    } else if (pending && xml_is(xml, EXCEL_MAIN, "sqref")) {
      size_t length;
      const char *areas = xml_content(xml, &length);
      for (; areas && pending; pending = pending->next) {
        if (!attach_visual(package->loader, sheet, areas, pending)) return;
        /* Keep one rule through ODS, where the order reverses on reload. */
        if (pending->extension_id) {
          Visual *merged = sheet->visuals;
          for (Visual **link = &merged->next; *link; link = &(*link)->next) {
            Visual *base = *link;
            if (base->extension_id == pending->extension_id && base->ranges == merged->ranges &&
                !memcmp(base->areas, merged->areas, base->ranges * sizeof *base->areas)) {
              *link = base->next;
              break;
            }
          }
        }
      }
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
        if (!parse_visual(package->loader, sheet, xml, package, looks, areas, k, order)) return false;
        if (k == BAR) {
          while (xml->depth >= depth) {
            XmlEvent event = xml_next(xml);
            if (event == XML_FAILED || event == XML_END) return false;
            if (event == XML_OPEN && xml_is(xml, X14, "id")) {
              size_t length;
              const char *id = xml_content(xml, &length);
              if (id) sheet->visuals->extension_id = workbook_text(package->book, id, length);
            }
          }
        }
        return true;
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
      if (v->icons[0]) xml_put_attribute(out, "custom", "1");
    }
    if (v->kind == BAR) {
      if (v->negative) xml_put_integer(out, "negativeRgba", v->negative);
      if (v->auto_low) xml_put_attribute(out, "autoLow", "1");
      if (v->auto_high) xml_put_attribute(out, "autoHigh", "1");
      if (v->middle) xml_put_attribute(out, "axisPosition", "middle");
      if (v->rtl) xml_put_attribute(out, "direction", "rightToLeft");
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
    for (int i = 0; i < v->count && v->icons[i]; i++) {
      xml_put(out, "<zv:cfIcon");
      xml_put_attribute(out, "iconSet", v->icons[i]);
      xml_put_integer(out, "iconId", v->icon_ids[i]);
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
      x = v->auto_low ? fmin(0, lo) : lo;
      break;
    case HIGH:
      x = v->auto_high ? fmax(0, hi) : hi;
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
      if (v->icons[i]) {
        if (!same_text(v->icons[i], "NoIcons")) result.icon_set = v->icons[i];
        result.icon = v->icon_ids[i];
      } else {
        result.icon_set = v->set;
        result.icon = v->reverse ? v->count - 1 - i : i;
      }
      result.hide_value |= v->hide;
    }
    if (v->kind == BAR && !result.bar_color) {
      double zero = fraction(0, t[0], t[1]), end = fraction(x, t[0], t[1]);
      double base = v->min_length / 100, extent = v->max_length / 100 - base;
      if (v->middle) {
        zero = 0.5;
        double span = fmax(fabs(t[0]), fabs(t[1]));
        end = span ? 0.5 + 0.5 * fmax(-1, fmin(1, x / span)) : zero;
      }
      result.bar_color = x < 0 && v->negative ? v->negative : v->colors[0];
      result.hide_value |= v->hide;
      result.bar_start = zero;
      result.bar_end = zero + (end - zero) * extent +
                       (x < 0   ? -zero
                        : x > 0 ? 1 - zero
                                : 0) *
                           base;
      if (v->rtl) {
        result.bar_start = 1 - result.bar_start;
        result.bar_end = 1 - result.bar_end;
      }
    }
  }
  return result;
}
