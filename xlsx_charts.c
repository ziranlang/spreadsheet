#include "charts.h"
#include "xlsx.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

/* Charts of .xlsx files, ECMA-376 part 1, 21.2. Stock series use HLC or OHLC order.
 * Surface plots retain the series grid and wireframe flag. */

typedef struct {
  Workbook *book;
  XmlReader *xml;
  const XlsxLooks *looks;
  WorkbookChart *chart;
  /* The axes that each plot names. */
  int64_t ids[CHART_PLOTS][2];
  XmlText text;
} Input;

static bool named(const Input *in, const char *name) {
  return xml_is(in->xml, CHART, name);
}

static const char *value_of(const Input *in) {
  return xml_get(in->xml, XML_NONE, "val");
}

/* Strict chart percentages include the percent sign. Transitional files may
 * instead store the same number of percentage points as a bare integer. */
static double percentage(const Input *in, double otherwise) {
  const char *value = value_of(in);
  size_t length = value ? strlen(value) : 0;
  if (length && value[length - 1] == '%') {
    length--;
  }
  FormulaTyped typed;
  FormulaCalendar calendar = {1900, false};
  return length && formula_read_number(value, length, calendar, &typed) &&
                 !typed.format[0]
             ? typed.value
             : otherwise;
}

static bool flag_of(const Input *in) {
  return xml_true(value_of(in), true);
}

static bool says(const Input *in, const char *word) {
  const char *value = value_of(in);
  return value && !strcmp(value, word);
}

/* ------------------------------------------------------------------------- formulas */

/* 21.2.2.24: the values that were there when the file was saved, as an array. Missing
 * ones are #N/A. */
static int64_t read_cache(Input *in, XmlText *out) {
  int depth = in->xml->depth;
  int64_t next = 0;
  while (xml_child(in->xml, depth)) {
    if (!named(in, "pt")) {
      continue;
    }
    int64_t at = xml_integer(xml_get(in->xml, XML_NONE, "idx"), next);
    int point = in->xml->depth;
    while (xml_child(in->xml, point)) {
      size_t length;
      const char *text = named(in, "v") ? xml_content(in->xml, &length) : NULL;
      if (!text || at < next || at > 100000) {
        continue;
      }
      for (; next < at; next++) {
        xml_put(out, next ? ",#N/A" : "#N/A");
      }
      xml_put(out, next++ ? "," : "");
      double number = xml_number(text, NAN);
      if (number == number) {
        char word[FORMULA_NUMBER_TEXT];
        formula_number_text(number, word);
        xml_put(out, word);
      } else {
        put_quoted(out, text, length);
      }
    }
  }
  return next;
}

/* The formula inside of c:cat, c:val or c:tx. A formula nobody can read, such as one
 * of another file, gives way to the values that were saved with it. */
static const char *read_source(Input *in) {
  XmlText formula = {NULL, 0, 0, false}, cache = {NULL, 0, 0, false};
  const char *result = NULL;
  int64_t count = 1;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "rich")) {
      read_paragraphs(in->xml, &cache);
      XmlText quoted = {NULL, 0, 0, false};
      put_quoted(&quoted, cache.text ? cache.text : "", cache.length);
      xml_free(&cache);
      cache = quoted;
      continue;
    }
    if (named(in, "strLit") || named(in, "numLit")) {
      count = read_cache(in, &cache);
      continue;
    }
    if (named(in, "v")) {
      size_t length;
      const char *text = xml_content(in->xml, &length);
      put_quoted(&cache, text ? text : "", text ? length : 0);
      continue;
    }
    int inner = in->xml->depth;
    while (xml_child(in->xml, inner)) {
      size_t length;
      if (named(in, "f")) {
        const char *text = xml_content(in->xml, &length);
        formula.length = 0;
        xml_put(&formula, "=");
        xlsx_plain_formula(&formula, text ? text : "", text ? length : 0);
      } else if (named(in, "strCache") || named(in, "numCache")) {
        count = read_cache(in, &cache);
      }
    }
  }
  FormulaTree *tree =
      formula.length > 1 ? formula_parse(formula.text, formula.length) : NULL;
  if (tree) {
    result = workbook_text(in->book, formula.text, formula.length);
    formula_tree_free(tree);
  } else if (cache.length) {
    in->text.length = 0;
    xml_put(&in->text, count > 1 ? "={" : "=");
    xml_put_bytes(&in->text, cache.text, cache.length);
    xml_put(&in->text, count > 1 ? "}" : "");
    result = workbook_text(in->book, in->text.text, in->text.length);
  }
  xml_free(&formula);
  xml_free(&cache);
  return result;
}

/* 21.2.2.210. AUTOMATIC tells that the title has no words of its own. */
static const char *read_title(Input *in, bool *automatic) {
  const char *title = NULL;
  int depth = in->xml->depth;
  *automatic = true;
  while (xml_child(in->xml, depth)) {
    if (named(in, "tx")) {
      title = read_source(in);
      *automatic = title == NULL;
    }
  }
  return title;
}

/* --------------------------------------------------------------------------- series */

/* What c:spPr says. LINE is -1 for none, 0 without a word about it. */
typedef struct {
  uint32_t fill, ink;
  int line;
  double width;
} Brush;

/* A color, or the first one of a gradient. */
static uint32_t read_fill(Input *in) {
  if (xml_is(in->xml, DRAWING, "solidFill")) {
    return xlsx_drawing_color(in->xml, in->looks);
  }
  uint32_t color = 0;
  bool gradient = xml_is(in->xml, DRAWING, "gradFill");
  bool pattern = xml_is(in->xml, DRAWING, "pattFill");
  int depth = in->xml->depth;
  while ((gradient || pattern) && xml_child(in->xml, depth)) {
    if (pattern && xml_is(in->xml, DRAWING, "fgClr")) {
      color = xlsx_drawing_color(in->xml, in->looks);
    }
    int list = in->xml->depth;
    while (gradient && xml_child(in->xml, list)) {
      uint32_t stop = xlsx_drawing_color(in->xml, in->looks);
      color = color ? color : stop;
    }
  }
  return color;
}

static Brush read_paint(Input *in) {
  Brush paint = {0, 0, 0, 0};
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (!xml_is(in->xml, DRAWING, "ln")) {
      uint32_t color = read_fill(in);
      paint.fill = color ? color : paint.fill;
      continue;
    }
    paint.width = (double)xml_integer(xml_get(in->xml, XML_NONE, "w"), 0) / 12700;
    int line = in->xml->depth;
    while (xml_child(in->xml, line)) {
      if (xml_is(in->xml, DRAWING, "noFill")) {
        paint.line = -1;
        continue;
      }
      uint32_t color = read_fill(in);
      if (color) {
        paint.ink = color;
        paint.line = 1;
      }
    }
  }
  return paint;
}

typedef struct {
  /* Words of the whole group: whether its series have markers and lines, and show their
   * values. */
  bool markers, lines, values;
} Group;

static void read_labels(Input *in, bool *shown) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "showVal") || named(in, "showPercent")) {
      *shown = *shown || flag_of(in);
    }
  }
}

static void read_series(Input *in, WorkbookPlot *plot, const Group *group) {
  WorkbookSeries *series = chart_add_series(in->book, plot);
  if (!series) {
    return;
  }
  bool drawn = plot->kind == CHART_LINES || plot->kind == CHART_SCATTER ||
               (plot->kind == CHART_RADAR && !plot->filled);
  series->line = drawn && group->lines;
  series->markers = drawn && group->markers;
  series->show_values = group->values;
  bool refused = false;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "tx")) {
      series->name = read_source(in);
    } else if (named(in, "cat")) {
      series->labels = read_source(in);
    } else if (named(in, "xVal")) {
      series->x = read_source(in);
    } else if (named(in, "val") || named(in, "yVal")) {
      series->values = read_source(in);
    } else if (named(in, "bubbleSize")) {
      series->sizes = read_source(in);
    } else if (named(in, "smooth")) {
      series->smooth = flag_of(in);
    } else if (named(in, "spPr")) {
      Brush paint = read_paint(in);
      series->color = drawn ? paint.ink : paint.fill;
      series->line = paint.line ? paint.line > 0 : series->line;
      refused = paint.line < 0;
      series->width = paint.width;
    } else if (named(in, "trendline")) {
      int trend = in->xml->depth;
      while (xml_child(in->xml, trend)) {
        series->trend =
            series->trend || (named(in, "trendlineType") && says(in, "linear"));
      }
    } else if (named(in, "marker") || named(in, "dPt") || named(in, "dLbls")) {
      bool marker = named(in, "marker"), labels = named(in, "dLbls");
      if (labels) {
        series->show_values = false;
        read_labels(in, &series->show_values);
        continue;
      }
      int64_t index = -1;
      int item = in->xml->depth;
      while (xml_child(in->xml, item)) {
        if (marker && named(in, "symbol")) {
          series->markers = !says(in, "none");
        } else if (!marker && named(in, "idx")) {
          index = xml_integer(value_of(in), -1);
        } else if (!marker && named(in, "spPr")) {
          Brush paint = read_paint(in);
          uint32_t color = drawn ? paint.ink : paint.fill;
          if (index >= 0 && index < 1 << 20 && color) {
            chart_add_point(in->book, series, (int32_t)index, color);
          }
        }
      }
    }
  }
  /* Points of a group with markers only that have none still show their line. */
  series->line = series->line || (drawn && !series->markers && !refused);
}

/* ----------------------------------------------------------------------------- plots
 */

static const struct {
  const char *name;
  WorkbookChartKind kind;
} plot_kinds[] = {{"barChart", CHART_COLUMNS},     {"bar3DChart", CHART_COLUMNS},
                  {"lineChart", CHART_LINES},      {"line3DChart", CHART_LINES},
                  {"areaChart", CHART_AREAS},      {"area3DChart", CHART_AREAS},
                  {"pieChart", CHART_PIE},         {"pie3DChart", CHART_PIE},
                  {"ofPieChart", CHART_PIE},       {"doughnutChart", CHART_RING},
                  {"scatterChart", CHART_SCATTER}, {"bubbleChart", CHART_BUBBLES},
                  {"radarChart", CHART_RADAR}, {"stockChart", CHART_STOCK},
                  {"surfaceChart", CHART_SURFACE}, {"surface3DChart", CHART_SURFACE_3D}};

static void read_plot(Input *in, WorkbookChartKind kind) {
  int32_t at = in->chart->count;
  WorkbookPlot *plot = chart_add_plot(in->chart, kind);
  if (!plot) {
    return;
  }
  bool surface = kind == CHART_SURFACE || kind == CHART_SURFACE_3D;
  plot->filled = surface;
  Group group = {kind == CHART_SCATTER, true, false};
  int64_t *ids = in->ids[at];
  int id = 0, depth = in->xml->depth;
  ids[0] = ids[1] = -1;
  plot->varied = kind == CHART_PIE || kind == CHART_RING;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (surface && named(in, "wireframe")) {
      plot->filled = !flag_of(in);
    } else if (named(in, "barDir")) {
      plot->kind = says(in, "bar") ? CHART_BARS : CHART_COLUMNS;
    } else if (named(in, "grouping")) {
      plot->grouping = says(in, "stacked")          ? CHART_STACKED
                       : says(in, "percentStacked") ? CHART_PERCENT
                                                    : CHART_PLAIN;
    } else if (named(in, "varyColors")) {
      plot->varied = flag_of(in);
    } else if (named(in, "scatterStyle")) {
      group.lines = !says(in, "marker") && !says(in, "none");
      group.markers = !says(in, "line") && !says(in, "smooth") && !says(in, "none");
    } else if (named(in, "radarStyle")) {
      plot->filled = says(in, "filled");
      group.markers = says(in, "marker");
    } else if (named(in, "marker")) {
      /* Stands behind the series, whose own word counts more. */
      for (int32_t i = 0; i < plot->count && flag_of(in); i++) {
        plot->series[i].markers = plot->series[i].markers || !group.markers;
      }
    } else if (named(in, "dLbls")) {
      read_labels(in, &group.values);
      for (int32_t i = 0; i < plot->count && group.values; i++) {
        plot->series[i].show_values = true;
      }
    } else if (named(in, "ser")) {
      read_series(in, plot, &group);
    } else if (named(in, "gapWidth")) {
      plot->gap = percentage(in, 150);
    } else if (named(in, "overlap")) {
      plot->overlap = percentage(in, 0);
    } else if (named(in, "firstSliceAng")) {
      plot->angle = xml_number(value_of(in), 0);
    } else if (named(in, "holeSize")) {
      plot->hole = percentage(in, 50) / 100;
    } else if (named(in, "axId") && id < 2) {
      ids[id++] = xml_integer(value_of(in), -1);
    }
  }
  if (kind == CHART_STOCK || surface) {
    bool valid = surface ? plot->count >= 2 : plot->count == 3 || plot->count == 4;
    for (int32_t i = 0; i < plot->count; i++) {
      if (!plot->series[i].values) valid = false;
    }
    if (!valid) {
      in->book->xlsx_omissions |= OMIT_CHART;
      for (int32_t i = 0; i < plot->count; i++) free(plot->series[i].points);
      free(plot->series);
      memset(plot, 0, sizeof *plot);
      in->chart->count--;
    }
  }
}

/* ------------------------------------------------------------------------------ axes
 */

static void read_axis(Input *in) {
  WorkbookAxis axis = in->chart->axes[0];
  axis.present = true;
  axis.title = NULL;
  axis.format = "";
  axis.minimum = axis.maximum = axis.step = NAN;
  axis.logarithmic = axis.reversed = axis.hidden = axis.grid = false;
  int64_t id = -1;
  bool upright = false, category = !named(in, "valAx"), automatic;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "axId")) {
      id = xml_integer(value_of(in), -1);
    } else if (named(in, "delete")) {
      axis.hidden = flag_of(in);
    } else if (named(in, "axPos")) {
      upright = says(in, "l") || says(in, "r");
    } else if (named(in, "majorGridlines")) {
      axis.grid = true;
    } else if (named(in, "majorUnit")) {
      axis.step = xml_number(value_of(in), NAN);
    } else if (named(in, "title")) {
      axis.title = read_title(in, &automatic);
    } else if (named(in, "numFmt")) {
      const char *code = xml_get(in->xml, XML_NONE, "formatCode");
      bool linked = xml_true(xml_get(in->xml, XML_NONE, "sourceLinked"), false);
      if (code && !linked && strcmp(code, "General") != 0) {
        axis.format = workbook_text(in->book, code, strlen(code));
      }
    } else if (named(in, "scaling")) {
      int scaling = in->xml->depth;
      while (xml_child(in->xml, scaling)) {
        if (named(in, "logBase")) {
          axis.logarithmic = true;
        } else if (named(in, "orientation")) {
          axis.reversed = says(in, "maxMin");
        } else if (named(in, "min")) {
          axis.minimum = xml_number(value_of(in), NAN);
        } else if (named(in, "max")) {
          axis.maximum = xml_number(value_of(in), NAN);
        }
      }
    }
  }
  axis.format = axis.format ? axis.format : "";
  axis.step = axis.logarithmic ? NAN : axis.step;
  bool used = false;
  for (int32_t at = 0; at < in->chart->count; at++) {
    used = used || id == in->ids[at][0] || id == in->ids[at][1];
  }
  const int64_t *first = in->ids[0];
  bool second = id != first[0] && id != first[1];
  /* Some programs write the side of an axis wrong, so it only counts where both axes
   * have values. */
  WorkbookChartKind kind = in->chart->plots[0].kind;
  if (kind == CHART_BARS) {
    upright = category;
  } else if (kind != CHART_SCATTER && kind != CHART_BUBBLES) {
    upright = !category;
  }
  int at = (second ? 2 : 0) + upright;
  if (used && !in->chart->axes[at].present) {
    in->chart->axes[at] = axis;
  }
}

static void read_plots(Input *in) {
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (named(in, "valAx") || named(in, "catAx") || named(in, "dateAx")) {
      read_axis(in);
      continue;
    }
    for (size_t at = 0; at < sizeof plot_kinds / sizeof *plot_kinds; at++) {
      if (named(in, plot_kinds[at].name)) {
        read_plot(in, plot_kinds[at].kind);
        break;
      }
    }
  }
  /* Both may share one axis, such as the one with the categories. */
  const int64_t *first = in->ids[0];
  for (int32_t at = 1; at < in->chart->count; at++) {
    const int64_t *ids = in->ids[at];
    bool own = (ids[0] != first[0] && ids[0] != first[1]) ||
               (ids[1] != first[0] && ids[1] != first[1]);
    in->chart->plots[at].second =
        own && (in->chart->axes[3].present || in->chart->axes[2].present);
  }
}

static void read_chart(Input *in) {
  bool titled = false, automatic = false;
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (named(in, "title")) {
      in->chart->title = read_title(in, &automatic);
      titled = true;
    } else if (named(in, "autoTitleDeleted")) {
      titled = titled && !flag_of(in);
    } else if (named(in, "plotArea")) {
      read_plots(in);
    } else if (named(in, "legend")) {
      in->chart->legend = CHART_RIGHT;
      int legend = in->xml->depth;
      while (xml_child(in->xml, legend)) {
        if (named(in, "legendPos")) {
          in->chart->legend = says(in, "t")   ? CHART_TOP
                              : says(in, "b") ? CHART_BOTTOM
                              : says(in, "l") ? CHART_LEFT
                                              : CHART_RIGHT;
        }
      }
    }
  }
  /* The title of a chart with one series is the name of the series. */
  if (titled && automatic && in->chart->count == 1 && in->chart->plots[0].count == 1) {
    in->chart->title = in->chart->plots[0].series[0].name;
  }
}

/* MS-ODRAWXML 5.22. All sheets and defined names exist before drawings
 * load. Prefer live ranges, including Excel's hidden _xlchart names. */
static const char *chart_range(Input *in, const char *text, size_t length) {
  Workbook *book = in->book;
  for (int i = 0; book->names && i < book->names->count; i++) {
    const Name *name = &book->names->items[i];
    if (name->sheet < 0 && same_text(name->name, text) && name->formula) {
      const FormulaTree *tree = name->formula->tree->tree;
      text = tree->text + 1;
      length = tree->length - 1;
      break;
    }
  }
  if (!length || length >= FORMULA_TEXT_LIMIT || strstr(text, "#REF!") || strchr(text, '[')) return NULL;
  XmlText formula = {0};
  xml_put(&formula, "=");
  xlsx_plain_formula(&formula, text, length);
  FormulaTree *tree = formula.failed ? NULL : formula_parse(formula.text, formula.length);
  bool valid = tree && tree->reference_count > 0;
  for (int i = 0; valid && i < tree->reference_count; i++) {
    const FormulaReference *ref = &tree->references[i];
    if (ref->sheet_length && workbook_find_sheet(book, tree->strings + ref->sheet, ref->sheet_length) < 0)
      valid = false;
  }
  const char *result = valid ? workbook_text(book, formula.text, formula.length) : NULL;
  formula_tree_free(tree);
  xml_free(&formula);
  return result;
}

/* Keep sparse indexes, text (including numeric-looking labels), and trailing
 * gaps. Only numeric literals and escaped strings enter the array formula. */
typedef struct {
  XmlText literals;
  size_t *ends;
  int rows, levels;
} Dimension;

static bool chart_level(Input *in, Dimension *dim, bool numeric) {
  XmlReader *xml = in->xml;
  int depth = xml->depth;
  int64_t count = xml_integer(xml_get(xml, XML_NONE, "ptCount"), -1), next = 0;
  if (count <= 0 || count > CHART_VALUES / (dim->levels + 1) ||
      dim->levels >= 64 || (dim->levels && (numeric || count != dim->rows))) return false;
  size_t *ends = realloc(dim->ends, sizeof(*ends) * count * (dim->levels + 1));
  if (!ends) return false;
  dim->ends = ends;
  dim->rows = (int)count;
  ends += count * dim->levels++;
  XmlText *cache = &dim->literals;
  while (xml_child(xml, depth)) {
    int64_t index = xml_integer(xml_get(xml, XML_NONE, "idx"), -1);
    if (!xml_is(xml, CHART_EX, "pt") || index < next || index >= count) return false;
    while (next < index) ends[next++] = cache->length;
    size_t length;
    const char *value = xml_content(xml, &length);
    if (!value || length >= FORMULA_TEXT_LIMIT) return false;
    if (numeric) {
      double number = xml_number(value, NAN);
      if (!isfinite(number)) return false;
      char literal[FORMULA_NUMBER_TEXT];
      formula_number_text(number, literal);
      xml_put(cache, literal);
    } else {
      put_quoted(cache, value, length);
    }
    if (cache->failed || cache->length >= FORMULA_TEXT_LIMIT) return false;
    ends[next++] = cache->length;
  }
  if (!next) return false;
  while (next < count) ends[next++] = cache->length;
  return true;
}

/* Interleave the levels in document order to match a worksheet range. */
static const char *dimension_cache(Workbook *book, const Dimension *dim) {
  XmlText formula = {0};
  xml_put(&formula, "={");
  for (int row = 0; row < dim->rows; row++) {
    for (int level = 0; level < dim->levels; level++) {
      int i = level * dim->rows + row;
      size_t start = i ? dim->ends[i - 1] : 0;
      if (i) xml_put(&formula, ",");
      if (start == dim->ends[i]) xml_put(&formula, dim->levels > 1 ? "\"\"" : "#N/A");
      else xml_put_bytes(&formula, dim->literals.text + start, dim->ends[i] - start);
    }
  }
  xml_put(&formula, "}");
  const char *result = !formula.failed && formula.length <= FORMULA_TEXT_LIMIT
      ? workbook_text(book, formula.text, formula.length) : NULL;
  xml_free(&formula);
  return result;
}

static const char *dimension_formula(Input *in) {
  XmlReader *xml = in->xml;
  int depth = xml->depth;
  bool numeric = xml_is(xml, CHART_EX, "numDim");
  const char *result = NULL;
  Dimension dim = {0};
  while (xml_child(xml, depth)) {
    if (xml_is(xml, CHART_EX, "f")) {
      size_t length;
      const char *text = xml_content(xml, &length);
      if (text) result = chart_range(in, text, length);
    } else if (!result && xml_is(xml, CHART_EX, "lvl")) {
      if (!chart_level(in, &dim, numeric)) goto done;
    }
  }
  if (!result && dim.levels) result = dimension_cache(in->book, &dim);
done:
  free(dim.ends);
  xml_free(&dim.literals);
  return result;
}

typedef struct {
  int64_t id;
  const char *values, *labels;
} ChartData;

static bool extended_series(Input *in, ChartData *data, int count) {
  XmlReader *xml = in->xml;
  int depth = xml->depth;
  const char *layout = xml_get(xml, XML_NONE, "layoutId");
  WorkbookPlot *plot = in->chart->count ? in->chart->plots : NULL;
  if (same_text(layout, "paretoLine") && plot && plot->kind == CHART_HISTOGRAM &&
      xml_integer(xml_get(xml, XML_NONE, "ownerIdx"), -1) == 0) {
    plot->kind = CHART_PARETO;
    return xml_skip(xml);
  }
  static const char *const layouts[] = {"waterfall", "funnel", "clusteredColumn",
                                        "paretoLine", "boxWhisker", "treemap", "sunburst", "regionMap"};
  int kind = CHART_WATERFALL;
  while (kind < CHART_KINDS && !same_text(layout, layouts[kind - CHART_WATERFALL])) kind++;
  if (kind == CHART_KINDS || kind == CHART_PARETO ||
      (plot && (kind != CHART_BOX || plot->kind != CHART_BOX))) return false;
  if (!plot) plot = chart_add_plot(in->chart, kind);
  WorkbookSeries *row = plot ? chart_add_series(in->book, plot) : NULL;
  if (!row) return false;
  bool binning = false;
  while (xml->depth >= depth) {
    XmlEvent event = xml_next(xml);
    if (event == XML_FAILED || event == XML_END) return false;
    if (event != XML_OPEN || xml->space != CHART_EX) continue;
    if (xml_is(xml, CHART_EX, "dataId")) {
      int64_t id = xml_integer(value_of(in), -1);
      for (int i = 0; i < count; i++) {
        if (data[i].id == id) {
          row->values = data[i].values;
          row->labels = data[i].labels;
          break;
        }
      }
    } else if (xml_is(xml, CHART_EX, "geography") && kind == CHART_REGION_MAP) {
      plot->geography = xlsx_geography(in->book, xml);
    } else if (xml_is(xml, CHART_EX, "subtotals")) {
      int parent = xml->depth;
      while (xml_child(xml, parent)) {
        int64_t index = xml_integer(value_of(in), -1);
        if (kind != CHART_WATERFALL || !xml_is(xml, CHART_EX, "idx") || index < 0 ||
            index >= CHART_VALUES || row->point_count >= CHART_VALUES) return false;
        chart_add_point(in->book, row, (int32_t)index, 0x728195ff);
      }
    } else if (xml_is(xml, CHART_EX, "visibility")) {
      row->show_values |= xml_true(xml_get(xml, XML_NONE, "value"), false);
    } else if (xml_is(xml, CHART_EX, "statistics")) {
      plot->inclusive_quartiles = same_text(xml_get(xml, XML_NONE, "quartileMethod"), "inclusive");
    } else if (xml_is(xml, CHART_EX, "aggregation")) {
      if (kind != CHART_HISTOGRAM || binning) return false;
      plot->aggregate = true;
    } else if (xml_is(xml, CHART_EX, "binning")) {
      if (kind != CHART_HISTOGRAM || plot->aggregate || binning) return false;
      binning = true;
      const char *low = xml_get(xml, XML_NONE, "underflow");
      const char *high = xml_get(xml, XML_NONE, "overflow");
      if (low && !same_text(low, "auto")) {
        plot->underflow = xml_number(low, NAN);
        if (!isfinite(plot->underflow)) return false;
        plot->has_underflow = true;
      }
      if (high && !same_text(high, "auto")) {
        plot->overflow = xml_number(high, NAN);
        if (!isfinite(plot->overflow)) return false;
        plot->has_overflow = true;
      }
      if (plot->has_underflow && plot->has_overflow && plot->underflow >= plot->overflow) return false;
      plot->left_closed = same_text(xml_get(xml, XML_NONE, "intervalClosed"), "l");
    } else if (xml_is(xml, CHART_EX, "binSize")) {
      plot->bin_width = xml_number(value_of(in), 0);
      if (!isfinite(plot->bin_width) || plot->bin_width <= 0) return false;
    } else if (xml_is(xml, CHART_EX, "binCount")) {
      int64_t n = xml_integer(value_of(in), 0);
      if (n <= 0 || n > CHART_VALUES) return false;
      plot->bin_count = (int32_t)n;
    }
  }
  if (kind == CHART_REGION_MAP && (!plot->geography || !row->labels)) return false;
  return row->values && (kind != CHART_HISTOGRAM || binning || (plot->aggregate && row->labels));
}

static bool read_extended_chart(Input *in) {
  XmlReader *xml = in->xml;
  ChartData data[CHART_SERIES];
  int count = 0;
  while (xml->depth) {
    XmlEvent event = xml_next(xml);
    if (event == XML_FAILED || event == XML_END) return false;
    if (event != XML_OPEN || xml->space != CHART_EX) continue;
    if (xml_is(xml, CHART_EX, "data")) {
      int64_t id = xml_integer(xml_get(xml, XML_NONE, "id"), -1);
      if (count == CHART_SERIES || id < 0) return false;
      ChartData *entry = &data[count++];
      *entry = (ChartData){.id = id};
      int parent = xml->depth;
      while (xml_child(xml, parent)) {
        const char *type = xml_get(xml, XML_NONE, "type");
        if ((same_text(type, "val") || same_text(type, "size") || same_text(type, "colorVal")) && !entry->values) entry->values = dimension_formula(in);
        else if (same_text(type, "cat") && !entry->labels) entry->labels = dimension_formula(in);
        else return false;
      }
    } else if (xml_is(xml, CHART_EX, "title") && xml->depth == 3) {
      int parent = xml->depth;
      while (xml_child(xml, parent)) {
        if (!xml_is(xml, CHART_EX, "tx")) continue;
        size_t length;
        const char *text = xml_content(xml, &length);
        if (text && length) {
          XmlText title = {0};
          xml_put(&title, "=");
          put_quoted(&title, text, length);
          if (!title.failed) in->chart->title = workbook_text(in->book, title.text, title.length);
          xml_free(&title);
        }
      }
    } else if (xml_is(xml, CHART_EX, "series") && !extended_series(in, data, count)) {
      return false;
    }
  }
  return true;
}

bool xlsx_read_chart(Package *package, const XlsxLooks *looks, const char *part,
                     const char *place, XmlText *out) {
  Input in;
  memset(&in, 0, sizeof in);
  in.book = package->book;
  in.xml = package->xml;
  in.looks = looks;
  in.chart = chart_new(in.book);
  bool good = in.chart && package_open(package, part, xlsx_spaces);
  if (good && xml_is(in.xml, CHART_EX, "chartSpace")) {
    in.book->xlsx_omissions |= OMIT_CHART;
    good = read_extended_chart(&in);
    if (!good || !in.chart->count) in.book->omitted_chart_ex = true;
  } else while (good && xml_child(in.xml, 1)) {
    if (named(&in, "chart")) {
      read_chart(&in);
    }
  }
  good = good && in.chart->count && !in.book->failed;
  if (good) {
    gnumeric_put_chart(out, in.chart, place);
  }
  workbook_chart_free(in.chart);
  xml_free(&in.text);
  return good;
}
