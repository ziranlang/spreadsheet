#include "charts.h"

#include <math.h>
#include <stdio.h>

/* Charts are kept as the elements that .gnumeric files have for them. This describes
 * them in a simple form and writes them from it. */

/* ------------------------------------------------------------------ the simple form */

WorkbookChart *chart_new(Workbook *book) {
  WorkbookChart *chart = workbook_obtain(book, sizeof *chart);
  for (int at = 0; chart && at < 4; at++) {
    WorkbookAxis *axis = &chart->axes[at];
    axis->format = "";
    axis->minimum = axis->maximum = axis->step = NAN;
  }
  return chart;
}

void workbook_chart_free(WorkbookChart *chart) {
  for (int32_t at = 0; chart && at < chart->count; at++) {
    WorkbookPlot *plot = &chart->plots[at];
    for (int32_t i = 0; i < plot->count; i++) {
      free(plot->series[i].points);
    }
    free(plot->series);
  }
  free(chart);
}

WorkbookPlot *chart_add_plot(WorkbookChart *chart, WorkbookChartKind kind) {
  if (chart->count == CHART_PLOTS) {
    return NULL;
  }
  WorkbookPlot *plot = &chart->plots[chart->count++];
  plot->kind = kind;
  plot->gap = 150;
  plot->hole = 0.5;
  return plot;
}

WorkbookSeries *chart_add_series(Workbook *book, WorkbookPlot *plot) {
  void *items = plot->series;
  bool room =
      plot->count < CHART_SERIES &&
      workbook_grow(book, &items, &plot->room, plot->count, sizeof(WorkbookSeries));
  plot->series = items;
  if (!room) {
    return NULL;
  }
  WorkbookSeries *series = &plot->series[plot->count++];
  memset(series, 0, sizeof *series);
  return series;
}

void chart_add_point(Workbook *book, WorkbookSeries *series, int32_t index,
                     uint32_t color) {
  void *items = series->points;
  bool room = series->point_count < 1 << 16 &&
              workbook_grow(book, &items, &series->point_room, series->point_count,
                            sizeof(WorkbookPoint));
  series->points = items;
  if (room) {
    WorkbookPoint point = {index, color};
    series->points[series->point_count++] = point;
  }
}

/* -------------------------------------------------------------------- .gnumeric names
 */

static const struct {
  const char *type;
  WorkbookChartKind kind;
} plot_types[] = {{"GogBarColPlot", CHART_COLUMNS}, {"GogBarColPlot", CHART_BARS},
                  {"GogLinePlot", CHART_LINES},     {"GogAreaPlot", CHART_AREAS},
                  {"GogPiePlot", CHART_PIE},        {"GogRingPlot", CHART_RING},
                  {"GogXYPlot", CHART_SCATTER},     {"GogBubblePlot", CHART_BUBBLES},
                  {"GogRadarPlot", CHART_RADAR},    {"GogRadarAreaPlot", CHART_RADAR},
                  /* Private types keep the series roles through a native round trip. */
                  {"ZiranStockPlot", CHART_STOCK}, {"ZiranSurfacePlot", CHART_SURFACE},
                  {"ZiranSurface3DPlot", CHART_SURFACE_3D},
                  {"ZiranWaterfallPlot", CHART_WATERFALL},
                  {"ZiranFunnelPlot", CHART_FUNNEL},
                  {"ZiranHistogramPlot", CHART_HISTOGRAM},
                  {"ZiranParetoPlot", CHART_PARETO},
                  {"ZiranBoxPlot", CHART_BOX},
                  {"ZiranTreeMapPlot", CHART_TREEMAP},
                  {"ZiranSunburstPlot", CHART_SUNBURST},
                  {"ZiranRegionMapPlot", CHART_REGION_MAP}};

static const char *const axis_roles[4] = {"X-Axis", "Y-Axis", "X-Axis", "Y-Axis"};

/* ------------------------------------------------------------------------- writing */

static void put_property(XmlText *out, const char *name, const char *value) {
  xml_put(out, "<property");
  xml_put_attribute(out, "name", name);
  xml_put(out, ">");
  xml_put_text(out, value, strlen(value));
  xml_put(out, "</property>");
}

static void put_flag(XmlText *out, const char *name, bool value) {
  put_property(out, name, value ? "TRUE" : "FALSE");
}

static void put_amount(XmlText *out, const char *name, double value) {
  char text[FORMULA_NUMBER_TEXT];
  formula_number_text(value, text);
  put_property(out, name, text);
}

/* Ends <data>, which stood at START. An empty one is left out. */
static void end_data(XmlText *out, size_t start) {
  if (!out->failed && out->length == start + sizeof "<data>" - 1) {
    out->length = start;
  } else {
    xml_put(out, "</data>");
  }
}

/* The formulas of a chart have no sign in front. */
static void put_dimension(XmlText *out, int id, const char *type, const char *formula) {
  if (formula && *formula == '=') {
    XmlText text = {NULL, 0, 0, false};
    gnumeric_formula(&text, formula + 1, strlen(formula + 1));
    xml_put(out, "<dimension");
    xml_put_integer(out, "id", id);
    xml_put_attribute(out, "type", type);
    xml_put(out, ">");
    xml_put_text(out, text.text ? text.text : "", text.length);
    xml_put(out, "</dimension>");
    out->failed = out->failed || text.failed;
    xml_free(&text);
  }
}

static void put_ink(XmlText *out, const char *name, uint32_t color) {
  char text[24];
  snprintf(text, sizeof text, "%X:%X:%X:%X", (unsigned)(color >> 24),
           (unsigned)(color >> 16 & 255), (unsigned)(color >> 8 & 255),
           (unsigned)(color & 255));
  xml_put_attribute(out, name, text);
}

static void put_line_style(XmlText *out, const char *name, bool drawn, double width,
                           uint32_t color) {
  xml_put(out, "<");
  xml_put(out, name);
  xml_put(out,
          drawn ? " dash=\"solid\" auto-dash=\"0\"" : " dash=\"none\" auto-dash=\"0\"");
  if (width > 0) {
    xml_put(out, " auto-width=\"0\"");
    xml_put_number(out, "width", width);
  } else {
    xml_put(out, " auto-width=\"1\"");
  }
  if (color) {
    xml_put(out, " auto-color=\"0\"");
    put_ink(out, "color", color);
  } else {
    xml_put(out, " auto-color=\"1\"");
  }
  xml_put(out, "/>");
}

static void put_fill_style(XmlText *out, uint32_t color) {
  xml_put(out, color ? "<fill type=\"pattern\" auto-type=\"0\" is-auto=\"0\" "
                       "auto-fore=\"0\"><pattern type=\"solid\""
                     : "<fill type=\"pattern\" auto-type=\"1\" is-auto=\"1\" "
                       "auto-fore=\"1\"><pattern type=\"solid\"");
  put_ink(out, "fore", color ? color : 0xff);
  put_ink(out, "back", color ? color : 0xffffffff);
  xml_put(out, color ? " auto-pattern=\"0\"/></fill>" : " auto-pattern=\"1\"/></fill>");
}

static bool uses_lines(WorkbookChartKind kind) {
  return kind == CHART_LINES || kind == CHART_SCATTER || kind == CHART_RADAR;
}

static void put_series(XmlText *out, const WorkbookPlot *plot,
                       const WorkbookSeries *series, int32_t number) {
  char id[16];
  snprintf(id, sizeof id, "%d", (int)number);
  xml_put(out, "<GogObject role=\"Series\">");
  put_property(out, "id", id);
  put_property(out, "interpolation", series->smooth ? "cspline" : "linear");
  xml_put(out, "<property name=\"style\" type=\"GogStyle\">");
  if (uses_lines(plot->kind) && !plot->filled) {
    put_line_style(out, "line", series->line, series->width, series->color);
    if (series->markers) {
      xml_put(out, "<marker auto-shape=\"1\" auto-outline=\"1\" auto-fill=\"1\" "
                   "size=\"5\"/>");
    } else {
      xml_put(out, "<marker auto-shape=\"0\" shape=\"none\" auto-outline=\"1\" "
                   "auto-fill=\"1\" size=\"5\"/>");
    }
  } else {
    put_line_style(out, "outline", series->line, series->width, 0);
    put_fill_style(out, series->color);
  }
  xml_put(out, "</property>");
  size_t data = out->length;
  xml_put(out, "<data>");
  bool places = plot->kind == CHART_SCATTER || plot->kind == CHART_BUBBLES;
  put_dimension(out, -1, "GnmGODataScalar", series->name);
  put_dimension(out, 0, "GnmGODataVector", places ? series->x : series->labels);
  put_dimension(out, 1, "GnmGODataVector", series->values);
  put_dimension(out, 2, "GnmGODataVector",
                plot->kind == CHART_BUBBLES ? series->sizes : NULL);
  end_data(out, data);
  for (int32_t at = 0; at < series->point_count; at++) {
    snprintf(id, sizeof id, "%d", (int)at + 1);
    xml_put(out, "<GogObject role=\"Point\">");
    put_property(out, "id", id);
    snprintf(id, sizeof id, "%d", (int)series->points[at].index);
    put_property(out, "index", id);
    xml_put(out, "<property name=\"style\" type=\"GogStyle\">");
    put_line_style(out, "outline", false, 0, 0);
    put_fill_style(out, series->points[at].color);
    xml_put(out, "</property></GogObject>");
  }
  if (series->trend) {
    xml_put(out, "<GogObject role=\"Trend line\" type=\"GogLinRegCurve\">");
    put_property(out, "id", "1");
    xml_put(out, "</GogObject>");
  }
  if (series->show_values) {
    xml_put(out, "<GogObject role=\"Data labels\">");
    put_property(out, "id", "1");
    put_property(out, "offset", "3");
    put_property(out, "format", "%1");
    xml_put(out, "</GogObject>");
  }
  xml_put(out, "</GogObject>");
}

static void put_label(XmlText *out, const char *role, const char *formula) {
  if (formula) {
    xml_put(out, "<GogObject");
    xml_put_attribute(out, "role", role);
    xml_put(out, ">");
    put_property(out, "id", "1");
    xml_put(out, "<data>");
    put_dimension(out, 0, "GnmGODataScalar", formula);
    xml_put(out, "</data></GogObject>");
  }
}

static void put_limit(XmlText *out, int id, double value, bool logarithmic) {
  if (value == value && (!logarithmic || value > 0 || id == 2)) {
    char text[FORMULA_NUMBER_TEXT + 1] = "=";
    formula_number_text(value, text + 1);
    put_dimension(out, id, "GnmGODataScalar", text);
  }
}

static void put_axis(XmlText *out, const WorkbookAxis *axis, const char *role,
                     bool second, bool high) {
  xml_put(out, "<GogObject");
  xml_put_attribute(out, "role", role);
  xml_put(out, ">");
  put_property(out, "id", second ? "2" : "1");
  if (axis->format && *axis->format) {
    put_property(out, "assigned-format-string-XL", axis->format);
  }
  if (axis->logarithmic) {
    put_property(out, "map-name", "Log");
  }
  if (axis->reversed) {
    put_flag(out, "invert-axis", true);
  }
  put_property(out, "pos-str", high ? "high" : "low");
  if (axis->hidden) {
    put_flag(out, "invisible", true);
  }
  size_t data = out->length;
  xml_put(out, "<data>");
  put_limit(out, 0, axis->minimum, axis->logarithmic);
  put_limit(out, 1, axis->maximum, axis->logarithmic);
  put_limit(out, 2, axis->step, axis->logarithmic);
  end_data(out, data);
  if (axis->grid) {
    xml_put(out, "<GogObject role=\"MajorGrid\">");
    put_property(out, "id", "1");
    xml_put(out, "</GogObject>");
  }
  put_label(out, "Label", axis->title);
  xml_put(out, "</GogObject>");
}

static void put_plot(XmlText *out, const WorkbookChart *chart, const WorkbookPlot *plot,
                     int32_t *number) {
  WorkbookChartKind kind = plot->kind;
  xml_put(out, "<GogObject role=\"Plot\"");
  const char *type = "GogRadarAreaPlot";
  for (size_t at = 0; at < sizeof plot_types / sizeof *plot_types; at++) {
    if (plot_types[at].kind == kind && !(kind == CHART_RADAR && plot->filled)) {
      type = plot_types[at].type;
      break;
    }
  }
  xml_put_attribute(out, "type", type);
  xml_put(out, ">");
  put_property(out, "id", "1");
  if (kind == CHART_BARS) {
    put_flag(out, "horizontal", true);
  }
  if (kind == CHART_COLUMNS || kind == CHART_BARS) {
    put_amount(out, "overlap-percentage", plot->overlap);
    put_amount(out, "gap-percentage", plot->gap);
  }
  if (plot->grouping && (kind <= CHART_AREAS)) {
    put_property(out, "type",
                 plot->grouping == CHART_STACKED ? "stacked" : "as_percentage");
  }
  if (kind == CHART_RADAR) {
    put_property(out, "radial-axis", "1");
    put_property(out, "circ-axis", "1");
  } else if (kind == CHART_PIE || kind == CHART_RING) {
    put_amount(out, "initial-angle", plot->angle);
    if (kind == CHART_RING) {
      put_amount(out, "center-size", plot->hole);
    }
  } else {
    put_property(out, "x-axis", plot->second && chart->axes[2].present ? "2" : "1");
    put_property(out, "y-axis", plot->second && chart->axes[3].present ? "2" : "1");
  }
  if (kind == CHART_SURFACE || kind == CHART_SURFACE_3D) {
    put_flag(out, "ziran-filled", plot->filled);
  }
  if (kind == CHART_HISTOGRAM || kind == CHART_PARETO) {
    if (plot->has_underflow) put_amount(out, "underflow", plot->underflow);
    if (plot->has_overflow) put_amount(out, "overflow", plot->overflow);
    if (plot->aggregate) put_flag(out, "aggregate", true);
    put_amount(out, "bin-width", plot->bin_width);
    put_amount(out, "bin-count", plot->bin_count);
    put_flag(out, "left-closed", plot->left_closed);
  }
  if (kind == CHART_REGION_MAP && plot->geography) put_property(out, "geography", plot->geography);
  if (kind == CHART_BOX) put_flag(out, "inclusive-quartiles", plot->inclusive_quartiles);
  put_flag(out, "vary-style-by-element", plot->varied);
  for (int32_t at = 0; at < plot->count; at++) {
    put_series(out, plot, &plot->series[at], ++*number);
  }
  xml_put(out, "</GogObject>");
}

void gnumeric_put_place(XmlText *out, const char *name, const double parts[4]) {
  if (name && *name) {
    xml_put_attribute(out, "Name", name);
  }
  XmlText offsets = {NULL, 0, 0, false};
  for (int at = 0; at < 4; at++) {
    char text[FORMULA_NUMBER_TEXT];
    formula_number_text(floor(parts[at] * 100000 + 0.5) / 100000, text);
    xml_put(&offsets, at ? " " : "");
    xml_put(&offsets, text);
  }
  xml_put_attribute(out, "ObjectOffset", offsets.text ? offsets.text : "0 0 0 0");
  xml_put(out, " Direction=\"17\" Print=\"1\"");
  out->failed = out->failed || offsets.failed;
  xml_free(&offsets);
}

void gnumeric_put_chart(XmlText *out, const WorkbookChart *chart, const char *place) {
  static const char *const sides[] = {"", "top", "bottom", "left", "right"};
  xml_put(out, "<gnm:SheetObjectGraph");
  xml_put(out, place);
  xml_put(out, "><GogObject type=\"GogGraph\"><GogObject role=\"Chart\">");
  put_property(out, "id", "1");
  put_label(out, "Title", chart->title);
  bool radar = chart->count && chart->plots[0].kind == CHART_RADAR;
  bool round = chart->count && (chart->plots[0].kind == CHART_PIE ||
                                chart->plots[0].kind == CHART_RING);
  if (radar) {
    put_axis(out, &chart->axes[0], "Circular-Axis", false, false);
    put_axis(out, &chart->axes[1], "Radial-Axis", false, false);
  }
  for (int at = 0; at < 4 && !radar && !round; at++) {
    if (chart->axes[at].present || at < 2) {
      put_axis(out, &chart->axes[at], axis_roles[at], at > 1, at == 3);
    }
  }
  int32_t number = 0;
  for (int32_t at = 0; at < chart->count; at++) {
    put_plot(out, chart, &chart->plots[at], &number);
  }
  if (chart->legend) {
    xml_put(out, "<GogObject role=\"Legend\">");
    put_property(out, "id", "1");
    put_property(out, "compass", sides[chart->legend]);
    xml_put(out, "</GogObject>");
  }
  xml_put(out, "</GogObject></GogObject></gnm:SheetObjectGraph>");
}

/* ------------------------------------------------------------------------- reading */

typedef struct {
  Workbook *book;
  XmlReader *xml;
  WorkbookChart *chart;
  WorkbookPlot *plot;
  WorkbookSeries *series;
  WorkbookAxis *axis;
  bool unknown;
} Input;

static bool is_name(const Input *in, const char *name) {
  return xml_is(in->xml, XML_NONE, name);
}

static const char *attribute(const Input *in, const char *name) {
  return xml_get(in->xml, XML_NONE, name);
}

/* Reads a color such as 9C:31:63:FF. */
static uint32_t read_ink(const char *text) {
  uint32_t color = 0;
  int parts = 0;
  while (text && *text && parts < 4) {
    uint32_t part = 0;
    for (; *text && *text != ':'; text++) {
      int digit = *text >= '0' && *text <= '9'   ? *text - '0'
                  : *text >= 'A' && *text <= 'F' ? *text - 'A' + 10
                  : *text >= 'a' && *text <= 'f' ? *text - 'a' + 10
                                                 : 0;
      part = (part << 4 | (uint32_t)digit) & 255;
    }
    color = color << 8 | part;
    parts++;
    text += *text == ':';
  }
  return parts == 3 ? color << 8 | 255 : color;
}

static bool chosen(const Input *in, const char *name) {
  return !xml_true(attribute(in, name), true);
}

/* The looks of a series or point. */
static void read_style(const Input *in, WorkbookSeries *series, WorkbookPoint *point) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    bool line = is_name(in, "line");
    if (series && (line || is_name(in, "outline"))) {
      const char *dash = attribute(in, "dash");
      series->line = chosen(in, "auto-dash") ? !dash || strcmp(dash, "none") : line;
      series->width =
          chosen(in, "auto-width") ? xml_number(attribute(in, "width"), 0) : 0;
      if (line && chosen(in, "auto-color")) {
        series->color = read_ink(attribute(in, "color"));
      }
    } else if (series && is_name(in, "marker")) {
      const char *shape = attribute(in, "shape");
      series->markers = !chosen(in, "auto-shape") || !shape || strcmp(shape, "none");
    } else if (is_name(in, "fill")) {
      const char *type = attribute(in, "type");
      bool own = chosen(in, "auto-type") || chosen(in, "auto-fore");
      bool none = type && !strcmp(type, "none");
      int fill = in->xml->depth;
      while (xml_child(in->xml, fill)) {
        bool solid = is_name(in, "pattern") && own && !none;
        const char *pattern = attribute(in, "type");
        /* A solid area takes the color in front. */
        const char *side =
            pattern && !strcmp(pattern, "solid") && chosen(in, "auto-pattern") ? "back"
                                                                               : "fore";
        uint32_t color = solid ? read_ink(attribute(in, side)) : 0;
        if (series && color) {
          series->color = color;
        } else if (point) {
          point->color = color;
        }
      }
    }
  }
}

/* The line and area of a shape, whose <Style> was just read. */
void gnumeric_read_drawn(XmlReader *xml, Shape *shape) {
  Input in;
  memset(&in, 0, sizeof in);
  in.xml = xml;
  int depth = xml->depth;
  while (xml_child(xml, depth)) {
    if (is_name(&in, "line") || is_name(&in, "outline")) {
      const char *dash = attribute(&in, "dash");
      shape->no_line = dash && !strcmp(dash, "none") && chosen(&in, "auto-dash");
      shape->width =
          chosen(&in, "auto-width") ? xml_number(attribute(&in, "width"), 0) : 0;
      shape->line = chosen(&in, "auto-color") ? read_ink(attribute(&in, "color")) : 0;
    } else if (is_name(&in, "fill")) {
      const char *type = attribute(&in, "type");
      bool own = chosen(&in, "auto-type") || chosen(&in, "auto-fore");
      shape->no_fill = type && !strcmp(type, "none");
      int fill = xml->depth;
      while (xml_child(xml, fill)) {
        if (is_name(&in, "pattern") && own) {
          const char *pattern = attribute(&in, "type");
          shape->fill = read_ink(
              attribute(&in, !pattern || !strcmp(pattern, "solid") ? "back" : "fore"));
        }
      }
    }
  }
}

static uint8_t side_of(const char *text) {
  return !strcmp(text, "top")      ? CHART_TOP
         : !strcmp(text, "bottom") ? CHART_BOTTOM
         : !strcmp(text, "left")   ? CHART_LEFT
                                   : CHART_RIGHT;
}

/* One <property>, whose name says what TEXT means. ROLE is the one of its object. */
static void read_property(Input *in, const char *role, const char *name,
                          const char *text) {
  bool yes = xml_true(text, false);
  double number = xml_number(text, 0);
  WorkbookPlot *plot = in->plot;
  if (!strcmp(role, "Plot") && plot) {
    if (!strcmp(name, "horizontal") && yes) {
      plot->kind = plot->kind == CHART_COLUMNS ? CHART_BARS : plot->kind;
    } else if (!strcmp(name, "type")) {
      plot->grouping = !strcmp(text, "stacked")         ? CHART_STACKED
                       : !strcmp(text, "as_percentage") ? CHART_PERCENT
                                                        : CHART_PLAIN;
    } else if (!strcmp(name, "y-axis") || !strcmp(name, "x-axis")) {
      plot->second = plot->second || number > 1;
    } else if (!strcmp(name, "ziran-filled") &&
               (plot->kind == CHART_SURFACE || plot->kind == CHART_SURFACE_3D)) {
      plot->filled = yes;
    } else if (!strcmp(name, "geography") && plot->kind == CHART_REGION_MAP) {
      plot->geography = workbook_text(in->book, text, strlen(text));
    } else if (!strcmp(name, "underflow")) {
      plot->has_underflow = true;
      plot->underflow = number;
    } else if (!strcmp(name, "overflow")) {
      plot->has_overflow = true;
      plot->overflow = number;
    } else if (!strcmp(name, "aggregate")) {
      plot->aggregate = yes;
    } else if (!strcmp(name, "bin-width")) {
      plot->bin_width = number;
    } else if (!strcmp(name, "bin-count") && number > 0 && number <= CHART_VALUES) {
      plot->bin_count = (int32_t)number;
    } else if (!strcmp(name, "left-closed")) {
      plot->left_closed = yes;
    } else if (!strcmp(name, "inclusive-quartiles")) {
      plot->inclusive_quartiles = yes;
    } else if (!strcmp(name, "vary-style-by-element")) {
      plot->varied = yes;
    } else if (!strcmp(name, "overlap-percentage")) {
      plot->overlap = number;
    } else if (!strcmp(name, "gap-percentage")) {
      plot->gap = number;
    } else if (!strcmp(name, "initial-angle")) {
      plot->angle = number;
    } else if (!strcmp(name, "center-size")) {
      plot->hole = number > 1 ? number / 100 : number;
    }
  } else if (!strcmp(role, "Series") && in->series) {
    if (!strcmp(name, "interpolation")) {
      in->series->smooth = strstr(text, "spline") != NULL;
    }
  } else if (!strcmp(role, "Data labels") && in->series) {
    /* %1 stands for the value. */
    if (!strcmp(name, "format")) {
      in->series->show_values = strstr(text, "%1") != NULL;
    }
  } else if (!strcmp(role, "Legend")) {
    if (!strcmp(name, "compass")) {
      in->chart->legend = side_of(text);
    }
  } else if (in->axis) {
    WorkbookAxis *axis = in->axis;
    if (!strcmp(name, "assigned-format-string-XL")) {
      axis->format = workbook_text(in->book, text, strlen(text));
    } else if (!strcmp(name, "map-name")) {
      axis->logarithmic = !strcmp(text, "Log");
    } else if (!strcmp(name, "invert-axis")) {
      axis->reversed = yes;
    } else if (!strcmp(name, "invisible")) {
      axis->hidden = yes;
    }
  }
}

static const char *kept_formula(Input *in, const char *text, size_t length) {
  XmlText formula = {NULL, 0, 0, false};
  xml_put(&formula, "=");
  XmlText decoded = {0};
  gnumeric_plain_formula(text, length, &decoded);
  if (!decoded.failed) xml_put_bytes(&formula, decoded.text, decoded.length);
  const char *kept = formula.failed || decoded.failed || formula.length > FORMULA_TEXT_LIMIT
                         ? NULL
                         : workbook_text(in->book, formula.text, formula.length);
  xml_free(&decoded);
  xml_free(&formula);
  return kept;
}

/* <data> holds the formulas of an object by number. */
static void read_data(Input *in, const char *role) {
  int depth = in->xml->depth;
  while (xml_child(in->xml, depth)) {
    int64_t id = xml_integer(attribute(in, "id"), -2);
    const char *type = attribute(in, "type");
    bool sheet = type && !strncmp(type, "GnmGOData", 9);
    size_t length = 0;
    const char *text = xml_content(in->xml, &length);
    if (!text || !length) {
      continue;
    }
    const char *formula = sheet ? kept_formula(in, text, length) : NULL;
    if (!strcmp(role, "Series") && in->series && in->plot) {
      bool places = in->plot->kind == CHART_SCATTER || in->plot->kind == CHART_BUBBLES;
      WorkbookSeries *series = in->series;
      const char **target = id == -1            ? &series->name
                            : id == 0 && places ? &series->x
                            : id == 0           ? &series->labels
                            : id == 1           ? &series->values
                                                : &series->sizes;
      *target = id <= 2 && id >= -1 ? formula : *target;
    } else if (!strcmp(role, "Title") && !id) {
      in->chart->title = formula;
    } else if (in->axis && !strcmp(role, "Label") && !id) {
      in->axis->title = formula;
    } else if (in->axis && strstr(role, "-Axis") && id >= 0 && id <= 2) {
      double number = xml_number(text, NAN);
      /* Steps of such an axis count powers of ten. */
      number = in->axis->logarithmic && id == 2 ? NAN : number;
      *(id == 0   ? &in->axis->minimum
        : id == 1 ? &in->axis->maximum
                  : &in->axis->step) = number;
    }
  }
}

static void start_plot(Input *in, const char *type) {
  in->plot = NULL;
  for (size_t at = 0; type && at < sizeof plot_types / sizeof *plot_types; at++) {
    if (!strcmp(plot_types[at].type, type)) {
      in->plot = chart_add_plot(in->chart, plot_types[at].kind);
      if (in->plot) {
        in->plot->filled = !strcmp(type, "GogRadarAreaPlot");
        in->plot->varied = in->plot->kind == CHART_PIE || in->plot->kind == CHART_RING;
      }
      return;
    }
  }
  in->unknown = true;
}

/* Stands inside a GogObject. Its role also says what the objects inside it are for. */
static void read_part(Input *in, const char *role) {
  /* Roles are kept because the reader forgets attributes. */
  int depth = in->xml->depth;
  WorkbookPoint point = {-1, 0};
  bool in_plot = !strcmp(role, "Plot"), in_series = !strcmp(role, "Series");
  if (!strcmp(role, "Legend")) {
    in->chart->legend = CHART_RIGHT;
  }
  while (!in->book->failed && xml_child(in->xml, depth)) {
    if (is_name(in, "property")) {
      const char *name = attribute(in, "name");
      name = name ? workbook_text(in->book, name, strlen(name)) : "";
      if (name && !strcmp(name, "style")) {
        if (in_series || !strcmp(role, "Point")) {
          read_style(in, in_series ? in->series : NULL, in_series ? NULL : &point);
        }
        continue;
      }
      size_t length;
      const char *text = xml_content(in->xml, &length);
      if (text && name && !strcmp(role, "Point") && !strcmp(name, "index")) {
        point.index = (int32_t)xml_integer(text, -1);
      } else if (text && name) {
        read_property(in, role, name, text);
      }
    } else if (is_name(in, "data")) {
      read_data(in, role);
    } else if (is_name(in, "GogObject")) {
      const char *next = attribute(in, "role"), *type = attribute(in, "type");
      const char *inner = next ? workbook_text(in->book, next, strlen(next)) : "";
      if (!inner || in->xml->depth > 40) {
        continue;
      }
      WorkbookAxis *outer = in->axis;
      if (!strcmp(inner, "Plot")) {
        start_plot(in, type);
      } else if (!strcmp(inner, "Series") && in_plot && in->plot) {
        in->series = chart_add_series(in->book, in->plot);
      } else if (strstr(inner, "-Axis")) {
        bool x = *inner == 'X' || *inner == 'C';
        int at = (x ? 0 : 1) + (*inner == 'X' || *inner == 'Y' ? 2 : 0) *
                                   (in->chart->axes[x ? 0 : 1].present ? 1 : 0);
        in->axis = &in->chart->axes[at];
        in->axis->present = true;
      } else if (in->axis && !strcmp(inner, "MajorGrid")) {
        in->axis->grid = true;
      } else if (in_series && in->series && type && !strcmp(type, "GogLinRegCurve")) {
        in->series->trend = true;
      }
      read_part(in, inner);
      in->axis = outer;
    }
  }
  if (point.index >= 0 && point.color && in->series) {
    chart_add_point(in->book, in->series, point.index, point.color);
  }
}

WorkbookChart *workbook_chart(Workbook *book, const WorkbookObject *object) {
  if (object->kind != WORKBOOK_CHART || !object->element) {
    return NULL;
  }
  XmlText store = {NULL, 0, 0, false};
  Input in;
  memset(&in, 0, sizeof in);
  in.book = book;
  in.xml = workbook_obtain(book, sizeof *in.xml);
  in.chart = chart_new(book);
  bool good = in.xml && in.chart;
  if (good) {
    gnumeric_open(in.xml, &store, object->element);
    good = xml_child(in.xml, 1);
    while (good && xml_child(in.xml, 2)) {
      if (is_name(&in, "GogObject")) {
        read_part(&in, "Graph");
      }
    }
    good = good && !in.unknown && in.chart->count && !book->failed;
    xml_finish(in.xml);
  }
  xml_free(&store);
  free(in.xml);
  if (!good) {
    workbook_chart_free(in.chart);
    return NULL;
  }
  return in.chart;
}

/* --------------------------------------------------------------- places and values */

void workbook_object_box(const Workbook *book, int32_t sheet,
                         const WorkbookObject *object, double box[4]) {
  /* What an object without a word about it covers. */
  double parts[4] = {0, 0, 1, 1};
  const char *element = object->element ? object->element : "";
  const char *end = strchr(element, '>');
  const char *offset = strstr(element, " ObjectOffset=\"");
  const char *mode = strstr(element, " AnchorMode=\"GNM_SO_ANCHOR_");
  if (offset && offset < end) {
    offset += sizeof " ObjectOffset=\"" - 1;
    for (int at = 0; at < 4; at++) {
      char word[32];
      size_t length = strcspn(offset, " \"");
      snprintf(word, sizeof word, "%.*s", length < 31 ? (int)length : 31, offset);
      parts[at] = xml_number(word, parts[at]);
      offset += length + (offset[length] == ' ');
    }
  }
  char kind =
      mode && mode < end ? mode[sizeof " AnchorMode=\"GNM_SO_ANCHOR_" - 1] : 'T';
  const WorkbookArea *area = &object->area;
  for (int at = 0; at < 2; at++) {
    bool rows = at == 1;
    int32_t first = rows ? area->top : area->left;
    int32_t last = rows ? area->bottom : area->right;
    if (kind == 'A') {
      box[at] = parts[at];
    } else {
      box[at] = workbook_distance(book, sheet, rows, 0, first) +
                parts[at] * workbook_distance(book, sheet, rows, first, first + 1);
    }
    if (kind == 'T') {
      box[at + 2] =
          workbook_distance(book, sheet, rows, 0, last) +
          parts[at + 2] * workbook_distance(book, sheet, rows, last, last + 1);
    } else {
      box[at + 2] = box[at] + parts[at + 2];
    }
  }
}

static bool ask(Workbook *book, int32_t sheet, const char *formula,
                FormulaContext *context) {
  FormulaMark start = {NULL, 0};
  book->failed = false;
  FormulaTree *tree = formula ? formula_parse(formula, strlen(formula)) : NULL;
  formula_release(&book->answers, start);
  formula_tree_free(book->asked);
  book->asked = tree;
  memset(context, 0, sizeof *context);
  context->host = &book->cells;
  context->arena = &book->answers;
  context->tree = tree;
  context->sheet = sheet;
  context->array = true;
  context->from_1904 = book->from_1904;
  return tree != NULL;
}

FormulaValue workbook_chart_value(Workbook *book, int32_t sheet, const char *formula) {
  FormulaContext context;
  return ask(book, sheet, formula, &context) ? workbook_evaluate(book, &context)
                                             : error_value(FORMULA_ERROR_UNSUPPORTED);
}

typedef struct {
  Workbook *book;
  WorkbookChartVisit visit;
  void *state;
  int32_t left;
} Items;

/* One value after the other, by row. Hidden rows and columns stay out, as Excel does
 * unless told otherwise. */
static void visit_area(void *state, const FormulaArea *area) {
  Items *items = state;
  Workbook *book = items->book;
  int32_t rows, columns;
  for (int32_t sheet = area->sheet; sheet >= 0 && sheet <= area->last_sheet; sheet++) {
    workbook_extent(book, sheet, &rows, &columns);
    /* An area may end below the last value, a whole column doesn't. */
    int32_t bottom = area->bottom - area->top >= 65535 ? rows - 1 : area->bottom;
    int32_t right = area->right - area->left >= 255 ? columns - 1 : area->right;
    for (int32_t row = area->top; row <= bottom; row++) {
      bool hidden = workbook_hidden(book, sheet, true, row);
      for (int32_t column = area->left; !hidden && column <= right; column++) {
        if (workbook_hidden(book, sheet, false, column)) {
          continue;
        }
        if (items->left-- <= 0) {
          return;
        }
        size_t length;
        FormulaValue value = workbook_value(book, sheet, row, column);
        const char *text = workbook_cell_display(book, sheet, row, column, &length);
        items->visit(items->state, &value, text, length);
      }
    }
  }
}

void workbook_chart_values(Workbook *book, int32_t sheet, const char *formula,
                           WorkbookChartVisit visit, void *state) {
  FormulaContext context;
  Items items = {book, visit, state, CHART_VALUES};
  if (!ask(book, sheet, formula, &context)) {
    return;
  }
  if (formula_only_areas(&context)) {
    formula_precedents(&context, visit_area, &items);
    return;
  }
  FormulaValue value = workbook_evaluate(book, &context);
  const FormulaMatrix *matrix = value.kind == FORMULA_MATRIX ? value.as.matrix : NULL;
  int64_t count = matrix ? (int64_t)matrix->rows * matrix->columns : 1;
  for (int64_t at = 0; at < count && at < CHART_VALUES; at++) {
    const FormulaValue *item = matrix ? &matrix->values[at] : &value;
    char number[FORMULA_NUMBER_TEXT] = "";
    const char *text = item->kind == FORMULA_TEXT    ? item->as.text
                       : item->kind == FORMULA_ERROR ? formula_error_text(item->error)
                       : item->kind == FORMULA_LOGICAL
                           ? item->as.logical ? "TRUE" : "FALSE"
                           : number;
    if (item->kind == FORMULA_NUMBER) {
      formula_number_text(item->as.number, number);
    }
    visit(state, item, text, item->kind == FORMULA_TEXT ? item->length : strlen(text));
  }
}
