#include "ods.h"

#include <math.h>
#include <stdio.h>

/* Charts of .ods files, section 11. Surface projection and wireframe use private attributes. */

/* A cell of the table that a chart may bring along, 11.9. */
typedef struct {
  int32_t row, column;
  const char *text;
  bool number;
} Local;

typedef struct {
  Workbook *book;
  XmlReader *xml;
  OdsLooks looks;
  WorkbookChart *chart;
  /* Of the whole chart. */
  WorkbookChartKind kind;
  bool filled;
  const char *labels;
  OdsChart plot;
  /* The names of the axes, two of x and two of y. */
  const char *names[2][2];
  Local *cells;
  int32_t cell_count, cell_room;
} Input;

static const char *keep(const Input *in, const char *text) {
  return text ? workbook_text(in->book, text, strlen(text)) : NULL;
}

static bool named(const Input *in, const char *name) {
  return xml_is(in->xml, CHART, name);
}

static const char *word(const Input *in, const char *name) {
  return xml_get(in->xml, CHART, name);
}

static const OdsStyle *style_of(const Input *in) {
  static const OdsStyle plain = {.chart = {.minimum = NAN,
                                           .maximum = NAN,
                                           .step = NAN,
                                           .gap = NAN,
                                           .overlap = NAN,
                                           .hole = NAN,
                                           .angle = NAN}};
  const OdsStyle *style = ods_style(&in->looks, ODS_CHARTS, word(in, "style-name"));
  return style ? style : &plain;
}

/* 19.15.3 */
static bool kind_of(const char *name, WorkbookChartKind *kind) {
  static const struct {
    const char *name;
    WorkbookChartKind kind;
  } kinds[] = {{"bar", CHART_COLUMNS},     {"gantt", CHART_BARS},
               {"line", CHART_LINES},      {"area", CHART_AREAS},
               {"circle", CHART_PIE},      {"ring", CHART_RING},
               {"scatter", CHART_SCATTER}, {"bubble", CHART_BUBBLES},
               {"radar", CHART_RADAR},     {"filled-radar", CHART_RADAR},
               {"stock", CHART_STOCK},     {"surface", CHART_SURFACE}};

  const char *colon = name ? strchr(name, ':') : NULL;
  for (size_t at = 0; colon && at < sizeof kinds / sizeof *kinds; at++) {
    if (!strcmp(colon + 1, kinds[at].name)) {
      *kind = kinds[at].kind;
      return true;
    }
  }
  return false;
}

/* ------------------------------------------------------------------------- formulas */

static void read_local(Input *in) {
  int depth = in->xml->depth, inner;
  int32_t row = 0;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (xml_is(in->xml, TABLE, "table-header-rows") ||
        xml_is(in->xml, TABLE, "table-rows")) {
      inner = in->xml->depth;
    } else {
      continue;
    }
    while (xml_child(in->xml, inner)) {
      int line = in->xml->depth;
      int32_t column = 0;
      while (row < 65536 && xml_child(in->xml, line)) {
        const char *type = xml_get(in->xml, OFFICE, "value-type");
        const char *number = keep(in, xml_get(in->xml, OFFICE, "value"));
        XmlText text = {NULL, 0, 0, false};
        Local cell = {row, column++, NULL, type && !strcmp(type, "float") && number};
        ods_read_lines(&in->looks, in->xml, &text);
        cell.text = cell.number ? number : text.failed ? NULL : keep(in, text.text);
        xml_free(&text);
        void *items = in->cells;
        if (cell.text && workbook_grow(in->book, &items, &in->cell_room, in->cell_count,
                                       sizeof cell)) {
          in->cells = items;
          in->cells[in->cell_count++] = cell;
        }
      }
      row++;
    }
  }
}

/* The cells of an area in the chart's own table as an array. */
static void put_local(const Input *in, const WorkbookArea *area, XmlText *out) {
  int32_t at = 0, count = 0;
  int32_t bottom = area->bottom < 65536 ? area->bottom : 65535;
  bool one = area->top == bottom && area->left == area->right;
  xml_put(out, one ? "=" : "={");
  for (int32_t row = area->top; row <= bottom; row++) {
    for (int32_t column = area->left; column <= area->right && column < 256; column++) {
      const Local *cell = NULL;
      /* They stand in the order of the table. */
      for (; at < in->cell_count && !cell; at++) {
        const Local *next = &in->cells[at];
        if (next->row > row || (next->row == row && next->column > column)) {
          break;
        }
        cell = next->row == row && next->column == column ? next : NULL;
      }
      char number[FORMULA_NUMBER_TEXT];
      double value = cell && cell->number ? xml_number(cell->text, NAN) : NAN;
      xml_put(out, count++ ? "," : "");
      if (isfinite(value)) {
        formula_number_text(value, number);
        xml_put(out, number);
      } else if (cell && !cell->number) {
        put_quoted(out, cell->text, strlen(cell->text));
      } else {
        xml_put(out, "#N/A");
      }
    }
  }
  xml_put(out, one ? "" : "}");
}

/* Turns an address into a formula. The chart's own table stands behind the plots, so
 * this comes last. */
static const char *finish_source(const Input *in, const char *address) {
  const char *text = address, *result = NULL;
  XmlText formula = {NULL, 0, 0, false}, sheet = formula;
  WorkbookArea area;
  if (!address) {
    return NULL;
  }
  if (address[0] == '=') {
    return address;
  }
  if (ods_next_area(&text, &area, &sheet) && sheet.text &&
      !strcmp(sheet.text, "local-table")) {
    put_local(in, &area, &formula);
  } else {
    xml_put(&formula, "=");
    if (!ods_read_areas(in->book, &formula, address)) {
      formula.length = 0;
    }
  }
  FormulaTree *tree =
      formula.length ? formula_parse(formula.text, formula.length) : NULL;
  if (tree && !formula.failed) {
    result = workbook_text(in->book, formula.text, formula.length);
  }
  if (tree) {
    formula_tree_free(tree);
  }
  xml_free(&formula);
  xml_free(&sheet);
  return result;
}

static const char *read_title(Input *in) {
  XmlText text = {NULL, 0, 0, false}, quoted = text;
  const char *title = NULL, *place = keep(in, xml_get(in->xml, TABLE, "cell-range"));
  ods_read_lines(&in->looks, in->xml, &text);
  xml_put(&quoted, "=");
  put_quoted(&quoted, text.text ? text.text : "", text.length);
  if (text.length && !text.failed && !quoted.failed) {
    title = workbook_text(in->book, quoted.text, quoted.length);
  }
  xml_free(&text);
  xml_free(&quoted);
  return place ? place : title;
}

/* --------------------------------------------------------------------- axes and series
 */

static void read_axis(Input *in) {
  const char *dimension = word(in, "dimension");
  int across = dimension && !strcmp(dimension, "x");
  if (!across && (!dimension || strcmp(dimension, "y") != 0)) {
    return;
  }
  const OdsStyle *style = style_of(in);
  const OdsChart *words = &style->chart;
  int second = in->names[!across][0] != NULL;
  if (in->names[!across][1]) {
    return;
  }
  const char *name = word(in, "name");
  in->names[!across][second] = keep(in, name ? name : "");
  /* The categories of horizontal bars go up. */
  bool upright = in->kind == CHART_BARS ? across : !across;
  WorkbookAxis *axis = &in->chart->axes[second * 2 + upright];
  axis->present = true;
  axis->minimum = words->minimum;
  axis->maximum = words->maximum;
  axis->step = words->logarithmic > 0 ? NAN : words->step;
  axis->logarithmic = words->logarithmic > 0;
  /* LibreOffice turns charts around a center against the clock and calls it reversed
   * when they go with it. */
  axis->reversed = words->reversed > 0 && in->kind != CHART_RADAR;
  axis->hidden = words->shown < 0;
  const char *format = words->linked > 0 ? NULL : ods_format(&in->looks, style->data);
  if (format && strcmp(format, "General") != 0) {
    axis->format = format;
  }
  /* LibreOffice keeps the space between bars here. */
  in->plot.gap = isnan(words->gap) ? in->plot.gap : words->gap;
  in->plot.overlap = isnan(words->overlap) ? in->plot.overlap : words->overlap;
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    if (named(in, "title")) {
      axis->title = read_title(in);
    } else if (named(in, "grid")) {
      const char *class = word(in, "class");
      axis->grid = axis->grid || !class || !strcmp(class, "major");
    } else if (named(in, "categories")) {
      const char *cells = xml_get(in->xml, TABLE, "cell-range-address");
      in->labels = in->labels ? in->labels : keep(in, cells);
    }
  }
}

/* Series of one kind on the same axis stand in one plot. */
static WorkbookPlot *plot_of(Input *in, WorkbookChartKind kind, bool filled,
                             bool second) {
  for (int32_t at = 0; at < in->chart->count; at++) {
    WorkbookPlot *plot = &in->chart->plots[at];
    if (plot->kind == kind && plot->filled == filled && plot->second == second) {
      return plot;
    }
  }
  WorkbookPlot *plot = chart_add_plot(in->chart, kind);
  if (plot) {
    plot->filled = filled;
    plot->second = second;
    plot->grouping = in->plot.percent > 0   ? CHART_PERCENT
                     : in->plot.stacked > 0 ? CHART_STACKED
                                            : CHART_PLAIN;
    plot->varied = kind == CHART_PIE || kind == CHART_RING;
  }
  return plot;
}

static uint32_t color_of(const OdsStyle *style, bool drawn) {
  return drawn ? style->line : style->fill;
}

static void read_series(Input *in) {
  WorkbookChartKind kind = in->kind;
  const char *class = word(in, "class"), *axis = word(in, "attached-axis");
  const char *name = in->names[1][1], *other = in->names[0][1];
  bool filled = in->filled;
  if (kind_of(class, &kind)) {
    /* The parts of a ring chart are called circles, those of a bar chart bars. */
    kind = in->kind == CHART_RING && kind == CHART_PIE       ? CHART_RING
           : in->kind == CHART_BARS && kind == CHART_COLUMNS ? CHART_BARS
                                                             : kind;
    filled = strstr(class, "filled") != NULL;
  }
  if (kind == CHART_SURFACE) {
    const char *projection = xml_get(in->xml, VISUAL_XML, "projection");
    if (projection && !strcmp(projection, "3d")) kind = CHART_SURFACE_3D;
    filled = !xml_true(xml_get(in->xml, VISUAL_XML, "wireframe"), false);
  }
  bool second = axis && ((name && *name && !strcmp(axis, name)) ||
                         (other && *other && !strcmp(axis, other)));
  WorkbookPlot *plot = plot_of(in, kind, filled, second);
  WorkbookSeries *series = plot ? chart_add_series(in->book, plot) : NULL;
  if (!series) {
    return;
  }
  const OdsStyle *style = style_of(in);
  const OdsChart *words = &style->chart;
  bool drawn =
      kind == CHART_LINES || kind == CHART_SCATTER || (kind == CHART_RADAR && !filled);
  bool bubbles = kind == CHART_BUBBLES, points = kind == CHART_SCATTER || bubbles;
  int markers = words->markers ? words->markers : in->plot.markers;
  int smooth = words->smooth ? words->smooth : in->plot.smooth;
  int lines = words->lines ? words->lines : in->plot.lines;
  series->line = drawn && !style->no_line && lines >= 0;
  series->markers = drawn && markers > 0;
  series->smooth = drawn && smooth > 0;
  series->color = color_of(style, drawn);
  series->width = drawn ? style->width : 0;
  series->show_values = (words->values ? words->values : in->plot.values) > 0;
  const char *values = word(in, "values-cell-range-address");
  *(bubbles ? &series->sizes : &series->values) = keep(in, values);
  series->labels = points ? NULL : in->labels;
  series->name = keep(in, word(in, "label-cell-address"));
  const char *label = xml_get(in->xml, LOEXT, "label-string");
  if (!series->name && label) {
    XmlText text = {NULL, 0, 0, false};
    xml_put(&text, "=");
    xml_put(&text, label);
    series->name = keep(in, text.text);
    xml_free(&text);
  }
  int depth = in->xml->depth, domains = 0;
  int32_t point = 0;
  while (xml_child(in->xml, depth)) {
    if (named(in, "domain")) {
      const char *cells = keep(in, xml_get(in->xml, TABLE, "cell-range-address"));
      if (bubbles && !domains) {
        series->values = cells;
      } else if (points) {
        series->x = series->x ? series->x : cells;
      } else {
        series->labels = series->labels ? series->labels : cells;
      }
      domains++;
    } else if (named(in, "data-point")) {
      int64_t count = xml_integer(word(in, "repeated"), 1);
      const OdsStyle *own = style_of(in);
      uint32_t color = color_of(own, drawn);
      for (int64_t i = 0; color && i < count && i < 4096 && point + i < 1 << 20; i++) {
        chart_add_point(in->book, series, (int32_t)(point + i), color);
      }
      point += count > 0 && count < 1 << 20 ? (int32_t)count : 0;
      point = point < 1 << 20 ? point : 1 << 20;
    } else if (named(in, "regression-curve")) {
      series->trend = series->trend || style_of(in)->chart.linear >= 0;
    }
  }
  /* 11.11: later series take these from the first one. */
  const WorkbookSeries *first = &in->chart->plots[0].series[0];
  if (points && !series->x && first != series) {
    series->x = first->x;
  }
}

static void read_plots(Input *in) {
  const OdsStyle *style = style_of(in);
  in->plot = style->chart;
  if (in->plot.vertical > 0 && in->kind == CHART_COLUMNS) {
    in->kind = CHART_BARS;
  }
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (named(in, "axis")) {
      read_axis(in);
    } else if (named(in, "series")) {
      read_series(in);
    }
  }
  for (int32_t at = 0; at < in->chart->count; at++) {
    WorkbookPlot *plot = &in->chart->plots[at];
    plot->second =
        plot->second && (in->chart->axes[3].present || in->chart->axes[2].present);
    plot->gap = isnan(in->plot.gap) ? plot->gap : in->plot.gap;
    plot->overlap = isnan(in->plot.overlap) ? plot->overlap : in->plot.overlap;
    plot->hole = isnan(in->plot.hole) ? plot->hole : in->plot.hole / 100;
    /* Here the first piece starts so far from the right, against the clock. */
    if (!isnan(in->plot.angle)) {
      plot->angle = fmod(450 - in->plot.angle, 360);
    }
  }
}

static void read_chart(Input *in) {
  if (!kind_of(word(in, "class"), &in->kind)) {
    return;
  }
  in->filled = !strcmp(word(in, "class"), "chart:filled-radar");
  int depth = in->xml->depth;
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (named(in, "title") || named(in, "subtitle")) {
      const char *title = read_title(in);
      in->chart->title = in->chart->title ? in->chart->title : title;
    } else if (named(in, "legend")) {
      const char *side = word(in, "legend-position");
      side = side ? side : "end";
      in->chart->legend = !strncmp(side, "top", 3)      ? CHART_TOP
                          : !strncmp(side, "bottom", 6) ? CHART_BOTTOM
                          : !strncmp(side, "start", 5)  ? CHART_LEFT
                                                        : CHART_RIGHT;
    } else if (named(in, "plot-area")) {
      read_plots(in);
    } else if (xml_is(in->xml, TABLE, "table")) {
      read_local(in);
    }
  }
}

static void finish_chart(Input *in) {
  WorkbookChart *chart = in->chart;
  chart->title = finish_source(in, chart->title);
  for (int32_t at = 0; at < 4; at++) {
    chart->axes[at].title = finish_source(in, chart->axes[at].title);
  }
  for (int32_t at = 0; at < chart->count; at++) {
    for (int32_t i = 0; i < chart->plots[at].count; i++) {
      WorkbookSeries *series = &chart->plots[at].series[i];
      const char **sources[] = {&series->name, &series->labels, &series->x,
                                &series->values, &series->sizes};
      for (size_t part = 0; part < sizeof sources / sizeof *sources; part++) {
        *sources[part] = finish_source(in, *sources[part]);
      }
    }
  }
}

bool ods_read_chart(Package *package, const char *part, const char *place,
                    XmlText *out) {
  Input *in = workbook_obtain(package->book, sizeof *in);
  if (!in) {
    return false;
  }
  in->book = in->looks.book = package->book;
  in->xml = package->xml;
  in->chart = chart_new(in->book);
  bool good = in->chart && package_open(package, part, ods_spaces);
  while (good && !in->book->failed && xml_child(in->xml, 1)) {
    if (xml_is(in->xml, OFFICE, "automatic-styles")) {
      ods_read_styles(&in->looks, in->xml);
    } else if (xml_is(in->xml, OFFICE, "body")) {
      while (xml_child(in->xml, 2)) {
        while (xml_is(in->xml, OFFICE, "chart") && xml_child(in->xml, 3)) {
          if (named(in, "chart")) {
            read_chart(in);
          }
        }
      }
    }
  }
  good = good && in->chart->count;
  if (good) {
    finish_chart(in);
    good = !in->book->failed;
  }
  if (good) {
    gnumeric_put_chart(out, in->chart, place);
  }
  if (in->chart) {
    workbook_chart_free(in->chart);
  }
  ods_free_looks(&in->looks);
  free(in->cells);
  free(in);
  return good;
}
