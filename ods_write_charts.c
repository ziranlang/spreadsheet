#include "ods.h"

#include <stdio.h>

/* Writes the charts of .ods files, section 11. */

/* Constants of a chart stand in a table of its own, one column for each. */
typedef struct {
  Value *values;
  int32_t count;
} Column;

typedef struct {
  OdsOutput *out;
  OdsNewStyles styles;
  const WorkbookChart *chart;
  int32_t sheet;
  Column *columns;
  int32_t column_count, column_room, rows;
  /* Values and their texts. */
  char **texts;
  int32_t text_count, text_room;
} Output;

static const XmlText nothing = {NULL, 0, 0, false};

/* 19.15.3. Bars that lie are columns of a chart that is turned. */
static const char *const classes[CHART_KINDS] = {
    "chart:bar",  "chart:bar",     "chart:line",   "chart:area", "chart:circle",
    "chart:ring", "chart:scatter", "chart:bubble", "chart:radar",
    "chart:stock", "chart:surface", "chart:surface"};

/* The number of the style with these words about a chart and its drawing. */
static void put_style(Output *of, XmlText *to, const XmlText *words,
                      const XmlText *drawing, const char *format) {
  XmlText elements = nothing, attributes = nothing;
  if (format && *format) {
    ods_put_format(&attributes, &of->styles, ods_new_format(&of->styles, format));
  }
  if (words && words->length) {
    xml_put(&elements, "<style:chart-properties");
    xml_put(&elements, words->text);
    xml_put(&elements, "/>");
  }
  if (drawing && drawing->length) {
    xml_put(&elements, "<style:graphic-properties");
    xml_put(&elements, drawing->text);
    xml_put(&elements, "/>");
  }
  int32_t number =
      ods_new_style(&of->styles, ODS_CHARTS, attributes.text ? attributes.text : "",
                    elements.text ? elements.text : "");
  ods_put_style(to, "chart:style-name", &of->styles, ODS_CHARTS, number);
  to->failed = to->failed || elements.failed || attributes.failed ||
               (words && words->failed) || (drawing && drawing->failed);
  xml_free(&elements);
  xml_free(&attributes);
}

static void put_flag(XmlText *out, const char *name, bool value) {
  xml_put_attribute(out, name, value ? "true" : "false");
}

static char *keep_text(Output *of, const char *text, size_t length) {
  void *items = of->texts;
  char *copy = malloc(length + 1);
  if (!copy || !workbook_grow(of->out->book, &items, &of->text_room, of->text_count,
                              sizeof copy)) {
    free(copy);
    return NULL;
  }
  memcpy(copy, text, length);
  copy[length] = 0;
  of->texts = items;
  return of->texts[of->text_count++] = copy;
}

/* The values of a formula as a column of the chart's own table. */
static bool add_column(Output *of, const char *formula) {
  Value value = workbook_chart_value(of->out->book, of->sheet, formula);
  const Value *items = &value;
  int64_t count = 1;
  if (value.kind == FORMULA_MATRIX) {
    items = value.as.matrix->values;
    count = (int64_t)value.as.matrix->rows * value.as.matrix->columns;
  }
  count = count < 65536 ? count : 65536;
  void *columns = of->columns;
  Column column = {workbook_obtain(of->out->book, (size_t)count * sizeof(Value)),
                   (int32_t)count};
  if (!column.values || of->column_count >= 255 ||
      !workbook_grow(of->out->book, &columns, &of->column_room, of->column_count,
                     sizeof column)) {
    free(column.values);
    return false;
  }
  for (int64_t at = 0; at < count; at++) {
    column.values[at] = items[at];
    if (items[at].kind == FORMULA_TEXT) {
      column.values[at].as.text = keep_text(of, items[at].as.text, items[at].length);
      column.values[at].kind = column.values[at].as.text ? FORMULA_TEXT : FORMULA_EMPTY;
    }
  }
  of->columns = columns;
  of->columns[of->column_count++] = column;
  of->rows = column.count > of->rows ? column.count : of->rows;
  return true;
}

/* Adds the address of the cells that FORMULA names. Constants and what a formula
 * calculates become cells of the chart's own table. */
static void put_source(Output *of, XmlText *to, const char *name, const char *formula) {
  XmlText areas = nothing;
  if (!formula) {
    return;
  }
  if (ods_put_areas(&areas, formula, strlen(formula))) {
    xml_put_attribute(to, name, areas.text);
  } else if (add_column(of, formula)) {
    const WorkbookArea first = {1, of->column_count, 1, of->column_count};
    const WorkbookArea last = {of->columns[of->column_count - 1].count,
                               of->column_count, 0, 0};
    const WorkbookArea end = {last.top, last.left, last.top, last.left};
    areas.length = 0;
    xml_put(&areas, "local-table.");
    put_area(&areas, &first);
    if (last.top > 1) {
      xml_put(&areas, ":.");
      put_area(&areas, &end);
    }
    xml_put_attribute(to, name, areas.text ? areas.text : "");
  }
  to->failed = to->failed || areas.failed;
  xml_free(&areas);
}

/* What a title shows, as a text of its own. */
static char *title_text(Output *of, const char *formula) {
  Workbook *book = of->out->book;
  Value value = workbook_chart_value(book, of->sheet, formula);
  if (value.kind == FORMULA_MATRIX) {
    value = value.as.matrix->rows && value.as.matrix->columns
                ? value.as.matrix->values[0]
                : empty_value();
  }
  if (value.kind == FORMULA_NUMBER) {
    char number[FORMULA_NUMBER_TEXT];
    formula_number_text(value.as.number, number);
    return keep_text(of, number, strlen(number));
  }
  return value.kind == FORMULA_TEXT ? keep_text(of, value.as.text, value.length)
                                    : keep_text(of, "", 0);
}

static void put_title(Output *of, XmlText *to, const char *formula) {
  XmlText areas = nothing;
  const char *text = formula ? title_text(of, formula) : NULL;
  if (!text) {
    return;
  }
  const OdsText lines = {text, strlen(text), NULL, NULL, NULL};
  xml_put(to, "<chart:title");
  if (ods_put_areas(&areas, formula, strlen(formula))) {
    xml_put_attribute(to, "table:cell-range", areas.text);
  }
  xml_put(to, ">");
  ods_put_text(of->out->book, to, &lines, NULL);
  xml_put(to, "</chart:title>");
  to->failed = to->failed || areas.failed;
  xml_free(&areas);
}

/* The style of a part that isn't filled, with lines of a COLOR or without any. */
static void put_lines(Output *of, XmlText *to, const char *color) {
  XmlText drawing = nothing;
  xml_put_attribute(&drawing, "draw:stroke", color ? "solid" : "none");
  if (color) {
    xml_put_attribute(&drawing, "svg:stroke-color", color);
  }
  xml_put(&drawing, " draw:fill=\"none\"");
  put_style(of, to, NULL, &drawing, NULL);
  xml_free(&drawing);
}

/* -------------------------------------------------------------------- axes and series
 */

static const char *axis_name(int at) {
  static const char *const names[4] = {"primary-x", "primary-y", "secondary-x",
                                       "secondary-y"};
  return names[at];
}

/* AT is the place in WorkbookChart.axes. Bars have their categories at the side. */
static void put_axis(Output *of, XmlText *to, int at, const char *labels) {
  const WorkbookChart *chart = of->chart;
  const WorkbookAxis *axis = &chart->axes[at];
  WorkbookChartKind kind = chart->plots[0].kind;
  bool turned = kind == CHART_BARS;
  int across = turned ? at % 2 : !(at % 2);
  /* These go against the clock unless an axis is turned around. */
  bool round = across ? kind == CHART_RADAR : kind == CHART_PIE || kind == CHART_RING;
  XmlText words = nothing, drawing = nothing;
  const WorkbookPlot *bars = NULL;
  for (int32_t i = 0; i < chart->count && !bars; i++) {
    const WorkbookPlot *plot = &chart->plots[i];
    bars = plot->kind == CHART_COLUMNS || plot->kind == CHART_BARS ? plot : NULL;
  }
  put_flag(&words, "chart:display-label", !axis->hidden);
  put_flag(&words, "chart:visible", axis->present && !axis->hidden);
  if (axis->logarithmic) {
    xml_put(&words, " chart:logarithmic=\"true\"");
  }
  if (!isnan(axis->minimum)) {
    xml_put_number(&words, "chart:minimum", axis->minimum);
  }
  if (!isnan(axis->maximum)) {
    xml_put_number(&words, "chart:maximum", axis->maximum);
  }
  if (!isnan(axis->step)) {
    xml_put_number(&words, "chart:interval-major", axis->step);
  }
  put_flag(&words, "chart:reverse-direction", axis->reversed || round);
  if (!across && bars) {
    xml_put_integer(&words, "chart:gap-width", (int64_t)bars->gap);
    xml_put_integer(&words, "chart:overlap", (int64_t)bars->overlap);
  }
  put_flag(&words, "chart:link-data-style-to-source", !axis->format || !*axis->format);
  xml_put(&drawing, " svg:stroke-color=\"#b3b3b3\"");
  xml_put(to, "<chart:axis");
  xml_put_attribute(to, "chart:dimension", across ? "x" : "y");
  xml_put_attribute(to, "chart:name", axis_name(at / 2 * 2 + !across));
  put_style(of, to, &words, &drawing, axis->format);
  xml_put(to, ">");
  put_title(of, to, axis->title);
  if (across && at < 2 && labels) {
    xml_put(to, "<chart:categories");
    put_source(of, to, "table:cell-range-address", labels);
    xml_put(to, "/>");
  }
  if (axis->grid) {
    xml_put(to, "<chart:grid chart:class=\"major\"");
    put_lines(of, to, "#d9d9d9");
    xml_put(to, "/>");
  }
  xml_put(to, "</chart:axis>\n");
  xml_free(&words);
  xml_free(&drawing);
}

/* Series without a color of their own take the next of the palette that draws the
 * chart. Other programs don't have it, so they get one of these, and auto-color, a word
 * of Gnumeric, tells that it wasn't chosen. */
static uint32_t automatic_color(int32_t number) {
  static const uint32_t colors[] = {0x4254fbff, 0xffb422ff, 0xfa4f58ff, 0x0dbeffff,
                                    0x22bf75ff, 0xfa83b4ff, 0xff7511ff, 0x7b5bd6ff};
  return colors[(uint32_t)number % (sizeof colors / sizeof *colors)];
}

static void put_series_style(Output *of, XmlText *to, const WorkbookPlot *plot,
                             const WorkbookSeries *series, int32_t number) {
  bool slices = plot->kind == CHART_PIE || plot->kind == CHART_RING;
  bool points = plot->kind == CHART_SCATTER || plot->kind == CHART_LINES;
  bool drawn = points || (plot->kind == CHART_RADAR && !plot->filled);
  XmlText words = nothing, drawing = nothing;
  if (drawn) {
    xml_put_attribute(&words, "chart:symbol-type",
                      series->markers ? "automatic" : "none");
    xml_put_attribute(&words, "chart:interpolation",
                      series->smooth ? "cubic-spline" : "none");
    xml_put_attribute(&drawing, "draw:stroke", series->line ? "solid" : "none");
    ods_put_length(&drawing, "svg:stroke-width", series->width > 0 ? series->width : 2);
    xml_put(&drawing, series->width > 0 ? "" : " gnm:auto-width=\"true\"");
  } else {
    xml_put_attribute(&drawing, "draw:stroke", "none");
  }
  if (series->color || !slices) {
    uint32_t color = series->color ? series->color : automatic_color(number);
    ods_put_color(&drawing, drawn ? "svg:stroke-color" : "draw:fill-color", color);
    if (drawn) {
      ods_put_color(&drawing, "draw:fill-color", color);
    } else {
      xml_put(&drawing, " draw:fill=\"solid\"");
    }
    xml_put(&drawing, series->color ? "" : " gnm:auto-color=\"true\"");
  }
  xml_put_attribute(&words, "chart:data-label-number",
                    series->show_values ? "value" : "none");
  put_style(of, to, &words, &drawing, NULL);
  xml_free(&words);
  xml_free(&drawing);
}

static void put_point(Output *of, XmlText *to, uint32_t color, bool drawn,
                      int32_t repeated) {
  if (repeated <= 0) {
    return;
  }
  xml_put(to, "<chart:data-point");
  if (color) {
    XmlText drawing = nothing;
    xml_put(&drawing, " draw:fill=\"solid\"");
    ods_put_color(&drawing, "draw:fill-color", color);
    if (drawn) {
      ods_put_color(&drawing, "svg:stroke-color", color);
    }
    put_style(of, to, NULL, &drawing, NULL);
    xml_free(&drawing);
  }
  if (repeated > 1) {
    xml_put_integer(to, "chart:repeated", repeated);
  }
  xml_put(to, "/>");
}

static void put_series(Output *of, XmlText *to, const WorkbookPlot *plot,
                       const WorkbookSeries *series, const char *labels,
                       int32_t number) {
  bool bubbles = plot->kind == CHART_BUBBLES;
  bool points = plot->kind == CHART_SCATTER || bubbles;
  XmlText areas = nothing;
  xml_put(to, "<chart:series");
  xml_put_attribute(to, "chart:class",
                    plot->kind == CHART_RADAR && plot->filled ? "chart:filled-radar"
                    : plot->kind == CHART_RING                ? "chart:circle"
                                                              : classes[plot->kind]);
  if (plot->kind == CHART_SURFACE || plot->kind == CHART_SURFACE_3D) {
    xml_put_attribute(to, "xmlns:zv", VISUAL_NAMESPACE);
    xml_put_attribute(to, "zv:projection", plot->kind == CHART_SURFACE_3D ? "3d" : "2d");
    xml_put_attribute(to, "zv:wireframe", plot->filled ? "false" : "true");
  }
  put_series_style(of, to, plot, series, number);
  put_source(of, to, "chart:values-cell-range-address",
             bubbles ? series->sizes : series->values);
  if (series->name && ods_put_areas(&areas, series->name, strlen(series->name))) {
    xml_put_attribute(to, "chart:label-cell-address", areas.text);
  } else if (series->name) {
    const char *text = title_text(of, series->name);
    XmlText label = nothing;
    put_quoted(&label, text ? text : "", text ? strlen(text) : 0);
    xml_put_attribute(to, "loext:label-string", label.text ? label.text : "\"\"");
    to->failed = to->failed || label.failed;
    xml_free(&label);
  }
  bool own = of->chart->axes[3].present || of->chart->axes[2].present;
  xml_put_attribute(to, "chart:attached-axis",
                    plot->second && own ? "secondary-y" : "primary-y");
  xml_put(to, ">");
  if (bubbles || (points && series->x)) {
    xml_put(to, "<chart:domain");
    put_source(of, to, "table:cell-range-address",
               bubbles ? series->values : series->x);
    xml_put(to, "/>");
  }
  if (bubbles && series->x) {
    xml_put(to, "<chart:domain");
    put_source(of, to, "table:cell-range-address", series->x);
    xml_put(to, "/>");
  } else if (!points && series->labels && !same_text(series->labels, labels)) {
    /* Categories of its own. */
    xml_put(to, "<chart:domain");
    put_source(of, to, "table:cell-range-address", series->labels);
    xml_put(to, "/>");
  }
  if (series->trend) {
    xml_put(to, "<chart:regression-curve");
    XmlText words = nothing;
    xml_put(&words, " chart:regression-type=\"linear\"");
    put_style(of, to, &words, NULL, NULL);
    xml_free(&words);
    xml_put(to, "/>");
  }
  int32_t next = 0;
  bool drawn = plot->kind == CHART_LINES || plot->kind == CHART_SCATTER;
  for (int32_t index = 0; series->point_count && index >= 0;) {
    /* They may come in any order. */
    const WorkbookPoint *nearest = NULL;
    for (int32_t at = 0; at < series->point_count; at++) {
      const WorkbookPoint *point = &series->points[at];
      if (point->index >= next && (!nearest || point->index < nearest->index)) {
        nearest = point;
      }
    }
    if (!nearest) {
      break;
    }
    put_point(of, to, 0, drawn, nearest->index - next);
    put_point(of, to, nearest->color, drawn, 1);
    next = nearest->index + 1;
    index = next;
  }
  xml_put(to, "</chart:series>\n");
  to->failed = to->failed || areas.failed;
  xml_free(&areas);
}

static void put_plots(Output *of, XmlText *to) {
  const WorkbookChart *chart = of->chart;
  const WorkbookPlot *first = &chart->plots[0];
  const char *labels = NULL;
  XmlText words = nothing;
  for (int32_t at = 0; at < chart->count && !labels; at++) {
    for (int32_t i = 0; i < chart->plots[at].count && !labels; i++) {
      labels = chart->plots[at].series[i].labels;
    }
  }
  if (first->kind == CHART_BARS) {
    xml_put(&words, " chart:vertical=\"true\"");
  }
  if (first->grouping != CHART_PLAIN) {
    xml_put(&words, first->grouping == CHART_STACKED ? " chart:stacked=\"true\""
                                                     : " chart:percentage=\"true\"");
  }
  if (first->kind == CHART_PIE || first->kind == CHART_RING) {
    /* The angle counts from the right, against the clock. */
    xml_put_number(&words, "chart:angle-offset", fmod(450 - first->angle, 360));
    if (first->kind == CHART_RING) {
      char hole[16];
      snprintf(hole, sizeof hole, "%d%%", (int)floor(first->hole * 100 + 0.5));
      xml_put_attribute(&words, "chart:hole-size", hole);
    }
  }
  xml_put(&words, " chart:include-hidden-cells=\"false\" "
                  "chart:treat-empty-cells=\"leave-gap\"");
  xml_put(to, "<chart:plot-area");
  put_style(of, to, &words, NULL, NULL);
  xml_put(to, ">\n");
  xml_free(&words);
  for (int at = 0; at < 4; at++) {
    if (at < 2 || chart->axes[at].present) {
      put_axis(of, to, at, labels);
    }
  }
  int32_t number = 0;
  for (int32_t at = 0; at < chart->count; at++) {
    for (int32_t i = 0; i < chart->plots[at].count; i++) {
      put_series(of, to, &chart->plots[at], &chart->plots[at].series[i], labels,
                 number++);
    }
  }
  /* LibreOffice paints it gray when nothing is said. */
  xml_put(to, "<chart:wall");
  put_lines(of, to, NULL);
  xml_put(to, "/></chart:plot-area>\n");
}

static void put_table(const Output *of, XmlText *to) {
  if (!of->column_count) {
    return;
  }
  xml_put(to, "<table:table table:name=\"local-table\"><table:table-header-columns>"
              "<table:table-column/></table:table-header-columns><table:table-columns>"
              "<table:table-column");
  xml_put_integer(to, "table:number-columns-repeated", of->column_count);
  xml_put(to, "/></table:table-columns>\n");
  for (int32_t row = -1; row < of->rows; row++) {
    xml_put(to, row < 0    ? "<table:table-header-rows>"
                : row == 0 ? "<table:table-rows>"
                           : "");
    xml_put(to, "<table:table-row><table:table-cell><text:p/></table:table-cell>");
    for (int32_t at = 0; at < of->column_count; at++) {
      const Column *column = &of->columns[at];
      const Value *value =
          row >= 0 && row < column->count ? &column->values[row] : NULL;
      xml_put(to, "<table:table-cell");
      if (value && (value->kind == FORMULA_NUMBER || value->kind == FORMULA_LOGICAL)) {
        double number =
            value->kind == FORMULA_NUMBER ? value->as.number : value->as.logical;
        char text[FORMULA_NUMBER_TEXT];
        formula_number_text(number, text);
        xml_put(to, " office:value-type=\"float\"");
        xml_put_attribute(to, "office:value", text);
        xml_put(to, "><text:p>");
        xml_put(to, text);
        xml_put(to, "</text:p></table:table-cell>");
      } else if (value && value->kind == FORMULA_TEXT) {
        const OdsText text = {value->as.text, value->length, NULL, NULL, NULL};
        xml_put(to, " office:value-type=\"string\">");
        ods_put_text(of->out->book, to, &text, NULL);
        xml_put(to, "</table:table-cell>");
      } else {
        xml_put(to, "><text:p/></table:table-cell>");
      }
    }
    xml_put(to, "</table:table-row>\n");
    xml_put(to, row < 0 ? "</table:table-header-rows>\n" : "");
  }
  xml_put(to, "</table:table-rows></table:table>\n");
}

void ods_write_chart(OdsOutput *out, int32_t sheet, const WorkbookChart *chart,
                     const char *name, double width, double height) {
  for (int i = 0; i < chart->count; i++) {
    if (chart->plots[i].kind == CHART_WATERFALL) {
      out->zip.failed = 1;
      return;
    }
  }
  static const char *const sides[] = {NULL, "top", "bottom", "start", "end"};
  Output of;
  XmlText body = nothing, text = nothing;
  char part[48];
  memset(&of, 0, sizeof of);
  of.out = out;
  of.styles.book = out->book;
  of.chart = chart;
  of.sheet = sheet;
  xml_put(&body, "<chart:chart");
  ods_put_length(&body, "svg:width", width);
  ods_put_length(&body, "svg:height", height);
  xml_put_attribute(&body, "chart:class",
                    chart->plots[0].kind == CHART_RADAR && chart->plots[0].filled
                        ? "chart:filled-radar"
                        : classes[chart->plots[0].kind]);
  XmlText drawing = nothing;
  xml_put(&drawing, " draw:stroke=\"solid\" svg:stroke-color=\"#d9d9d9\" "
                    "draw:fill=\"solid\" draw:fill-color=\"#ffffff\"");
  put_style(&of, &body, NULL, &drawing, NULL);
  xml_free(&drawing);
  xml_put(&body, ">\n");
  put_title(&of, &body, chart->title);
  if (chart->legend) {
    xml_put(&body, "<chart:legend");
    xml_put_attribute(&body, "chart:legend-position", sides[chart->legend]);
    put_lines(&of, &body, NULL);
    xml_put(&body, "/>\n");
  }
  put_plots(&of, &body);
  put_table(&of, &body);
  xml_put(&body, "</chart:chart>");
  xml_put(&text,
          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<office:document-content");
  ods_put_spaces(&text);
  xml_put(&text, "><office:automatic-styles>\n");
  xml_put(&text, of.styles.formats.text ? of.styles.formats.text : "");
  xml_put(&text, of.styles.styles.text ? of.styles.styles.text : "");
  xml_put(&text, "</office:automatic-styles>\n<office:body><office:chart>\n");
  xml_put(&text, body.text ? body.text : "");
  xml_put(&text, "</office:chart></office:body></office:document-content>\n");
  if (body.failed || text.failed || of.styles.styles.failed ||
      of.styles.formats.failed) {
    out->book->failed = true;
  } else {
    snprintf(part, sizeof part, "%s/", name);
    xml_put(&out->manifest, "<manifest:file-entry");
    xml_put_attribute(&out->manifest, "manifest:full-path", part);
    xml_put(&out->manifest,
            " manifest:media-type=\"application/vnd.oasis.opendocument.chart\"/>\n");
    snprintf(part, sizeof part, "%s/content.xml", name);
    ods_add_part(out, part, "text/xml", text.text, text.length, true);
  }
  xml_free(&body);
  xml_free(&text);
  ods_free_styles(&of.styles);
  for (int32_t at = 0; at < of.column_count; at++) {
    free(of.columns[at].values);
  }
  for (int32_t at = 0; at < of.text_count; at++) {
    free(of.texts[at]);
  }
  free(of.columns);
  free(of.texts);
}
