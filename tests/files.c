/* Prints a workbook as plain text and saves it again.
 *
 *   files <document> [saved copy] [gnumeric|ods]
 *
 * The saved copy is read again and has to print the same. */

#include "../store.h"

#include <assert.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *text;
  size_t length, room;
} Print;

static void put(Print *out, const char *text, size_t length) {
  if (out->length + length + 1 > out->room) {
    out->room = 2 * (out->length + length + 512);
    out->text = realloc(out->text, out->room);
  }
  for (size_t at = 0; at < length; at++) {
    out->text[out->length++] = text[at] == '\n' ? '\x01' : text[at];
  }
  out->text[out->length] = 0;
}

static void put_text(Print *out, const char *text) {
  put(out, text ? text : "-", strlen(text ? text : "-"));
}

static void put_line(Print *out, const char *format, double a, double b, double c,
                     double d) {
  char text[256];
  snprintf(text, sizeof text, format, a, b, c, d);
  size_t before = out->length;
  put_text(out, text);
  if (text[strlen(text) - 1] == '\n') {
    out->text[out->length - 1] = '\n';
  }
  (void)before;
}

static void end_line(Print *out) {
  put_text(out, "\n");
  out->text[out->length - 1] = '\n';
}

static void put_look(Print *out, const WorkbookLook *look) {
  char text[512];
  snprintf(text, sizeof text,
           "%s|%s|%g|%08x %08x %08x|%d%d %d%d%d%d%d %d%d u%d p%d s%d a%d v%d i%d r%d",
           look->format, look->font, look->size, look->ink, look->fill,
           look->pattern_color, look->has_ink, look->has_fill, look->bold, look->italic,
           look->strike, look->wrap, look->shrink, look->unlocked, look->hidden,
           look->underline, look->pattern, look->script, look->align, look->vertical,
           look->indent, look->rotation);
  put_text(out, text);
  for (int side = 0; side < WORKBOOK_BORDERS; side++) {
    if (look->borders[side].style) {
      snprintf(text, sizeof text, " b%d:%d:%08x", side, look->borders[side].style,
               look->borders[side].color);
      put_text(out, text);
    }
  }
  if (look->rules) {
    put_text(out, " ");
    put_text(out, look->rules);
  }
}

static void put_sizes(Print *out, const char *what, const Sizes *sizes) {
  for (int32_t at = 0; sizes && at < sizes->count; at++) {
    const Size *size = &sizes->items[at];
    put_text(out, what);
    put_line(out, " %g-%g %g", size->first, size->last, size->points, 0);
    put_line(out, " hidden %g fixed %g closed %g level %g\n", size->hidden, size->fixed,
             size->collapsed, size->level);
  }
}

static char *print_book(Workbook *book) {
  Print out = {NULL, 0, 0};
  put_line(&out, "book 1904 %g iterate %g %g %g\n", book->from_1904, book->iterate,
           book->iterations, book->tolerance);
  put_text(&out, book->before);
  put_text(&out, book->after);
  end_line(&out);
  for (int32_t at = 0; book->names && at < book->names->count; at++) {
    const Name *name = &book->names->items[at];
    int32_t home = -1;
    for (int32_t i = 0; i < book->sheet_count; i++) {
      home = book->sheets[i]->id == name->sheet ? i : home;
    }
    put_text(&out, "name ");
    put_text(&out, name->name);
    put_line(&out, " %g %g %g ", home, name->formula->row, name->formula->column, 0);
    put_text(&out, name->formula->tree->tree->text);
    end_line(&out);
  }
  for (int32_t at = 0; at < book->sheet_count; at++) {
    const Sheet *sheet = book->sheets[at];
    int32_t rows, columns;
    workbook_extent(book, at, &rows, &columns);
    put_text(&out, "sheet ");
    put_text(&out, sheet->name);
    put_line(&out, " %g %g %g", rows, columns, sheet->visible, 0);
    put_line(&out, " %g %g %g %g ", sheet->row_size, sheet->column_size, sheet->zoom,
             0);
    put_line(&out, "%.0f %.0f ", sheet->tab_color, sheet->tab_text, 0, 0);
    put_text(&out, sheet->attributes);
    put_text(&out, sheet->before);
    put_text(&out, sheet->after);
    end_line(&out);
    put_sizes(&out, "row", sheet->rows);
    put_sizes(&out, "column", sheet->columns);
    for (int32_t i = 0; sheet->merges && i < sheet->merges->count; i++) {
      const WorkbookArea *area = workbook_merge_at(sheet->merges, i);
      put_line(&out, "merge %g %g %g %g\n", area->top, area->left, area->bottom,
               area->right);
    }
    for (int32_t i = 0; sheet->objects && i < sheet->objects->count; i++) {
      const WorkbookObject *object = &sheet->objects->items[i];
      put_line(&out, "object %g at %g %g ", object->kind, object->area.top,
               object->area.left, 0);
      put_line(&out, "%g %g value %g ", object->area.bottom, object->area.right,
               object->value, 0);
      put_text(&out, object->label);
      put_text(&out, " ");
      put_text(&out, object->source);
      put_text(&out, " ");
      put_text(&out, object->element);
      end_line(&out);
    }
    Cursor cursor = workbook_cursor(&sheet->cells, NULL);
    for (const Cell *cell; (cell = workbook_next(&cursor));) {
      size_t length;
      put_line(&out, "cell %g %g ", cursor.row, cursor.column, 0, 0);
      const char *text =
          workbook_cell_text(book, at, cursor.row, cursor.column, &length);
      put(&out, text, length);
      put_text(&out, " -> ");
      text = workbook_cell_display(book, at, cursor.row, cursor.column, &length);
      put(&out, text, length);
      if (cell->part) {
        put_line(&out, " part %g %g of %g %g", cell->part->row, cell->part->column,
                 cell->part->rows, cell->part->columns);
      }
      if (cell->marks) {
        put_text(&out, cell->marks);
      }
      end_line(&out);
    }
    int32_t row = 0;
    for (int32_t i = 0; sheet->looks && i < sheet->looks->count; i++) {
      const Band *band = &sheet->looks->bands[i];
      int32_t column = 0;
      for (int32_t run = 0; band->line && run < band->line->count; run++) {
        if (band->line->runs[run].look) {
          put_line(&out, "look %g %g %g %g ", row, column, band->last,
                   band->line->runs[run].last);
          put_look(&out, band->line->runs[run].look);
          end_line(&out);
        }
        column = band->line->runs[run].last + 1;
      }
      row = band->last + 1;
    }
  }
  return out.text;
}

static double noon(void *state) {
  (void)state;
  return 46379.5;
}

static const char *next_line(const char *text, bool cells) {
  while (cells && *text && strncmp(text, "cell ", 5) && strncmp(text, "\ncell ", 6)) {
    text = strchr(text + 1, '\n');
    text = text ? text : "";
  }
  return text + (*text == '\n');
}

/* OpenDocument writes sheet names and references in one way only, so quotation marks
 * and capitals of a formula can change. */
static bool same_cell(const char *first, const char *second) {
  for (;; first++, second++) {
    first += *first == '\'';
    second += *second == '\'';
    int left = toupper((unsigned char)*first), right = toupper((unsigned char)*second);
    if (left != right || !left) {
      return false;
    }
    if (left == '\n') {
      return true;
    }
  }
}

/* Says where two printed documents differ. CELLS looks only at their cells. */
static int compare(const char *first, const char *second, bool cells) {
  int different = 0;
  for (;;) {
    first = next_line(first, cells);
    second = next_line(second, cells);
    size_t length = strcspn(first, "\n"), other = strcspn(second, "\n");
    if (cells && same_cell(first, second)) {
      first += length;
      second += other;
      continue;
    }
    if (!length && !other && !*first && !*second) {
      return different != 0;
    }
    if (length != other || memcmp(first, second, length)) {
      size_t at = 0;
      while (at < length && at < other && first[at] == second[at]) {
        at++;
      }
      /* The start of the line and what is around the difference. */
      size_t from = at > 60 ? at - 60 : 0;
      if (++different <= 3) {
        fprintf(stderr, "the saved copy differs: %.*s\n  %.*s\n  %.*s\n",
                length < 30 ? (int)length : 30, first,
                length - from < 160 ? (int)(length - from) : 160, first + from,
                other - from < 160 ? (int)(other - from) : 160, second + from);
      }
      if (different > 3) {
        return 1;
      }
    }
    first += length;
    second += other;
  }
}

static void show_omission(void *state, const char *name, size_t length) {
  fwrite(name, 1, length, state);
  fputc('\n', state);
}

static void plot_label(void *state, const FormulaValue *value, const char *text, size_t length) {
  (void)state;
  (void)value;
  printf("%.*s\n", (int)length, text);
}

static void plot_value(void *state, const FormulaValue *value, const char *text, size_t length) {
  (void)state;
  (void)text;
  (void)length;
  if (value->kind == FORMULA_NUMBER) printf(" %.15g", value->as.number);
  else printf(" -");
}

int main(int count, char **args) {
  WorkbookHost host = {NULL, noon, NULL, NULL, NULL};
  FILE *file = count > 1 ? fopen(args[1], "rb") : NULL;
  const char *problem;
  if (!file) {
    return 2;
  }
  fseek(file, 0, SEEK_END);
  size_t length = (size_t)ftell(file);
  rewind(file);
  unsigned char *bytes = malloc(length ? length : 1);
  if (fread(bytes, 1, length, file) != length) {
    return 2;
  }
  fclose(file);
  Workbook *book = workbook_open(&host, bytes, length, &problem);
  free(bytes);
  if (!book) {
    printf("refused: %s\n", problem);
    return count == 3 && !strcmp(args[2], "--refuse-gnumeric");
  }
  if (count == 3 && (!strcmp(args[2], "--plot-values") || !strcmp(args[2], "--plot-labels") ||
                     !strcmp(args[2], "--geography") || !strcmp(args[2], "--binning"))) {
    for (int at = 0; at < workbook_object_count(book, 0); at++) {
      WorkbookChart *chart = workbook_chart(book, workbook_object(book, 0, at));
      if (!chart) continue;
      for (int p = 0; p < chart->count; p++) {
        WorkbookPlot *plot = chart->plots + p;
        for (int i = 0; i < plot->count; i++) {
          WorkbookSeries *row = plot->series + i;
          if (!strcmp(args[2], "--geography")) {
            if (plot->geography) puts(plot->geography);
            continue;
          }
          if (!strcmp(args[2], "--plot-labels")) {
            if (row->labels) workbook_chart_values(book, 0, row->labels, plot_label, NULL);
            continue;
          }
          if (!strcmp(args[2], "--binning")) {
            if (plot->has_underflow) printf("%g ", plot->underflow);
            if (plot->has_overflow) printf("%g ", plot->overflow);
            printf("%g %d %d\n", plot->bin_width, plot->bin_count, plot->aggregate);
            continue;
          }
          if (row->point_count && plot->kind == CHART_WATERFALL && row->labels) {
            printf("%s\n", row->labels);
          }
          printf("%d %d", plot->kind, row->point_count);
          workbook_chart_values(book, 0, row->values, plot_value, NULL);
          puts("");
        }
      }
      workbook_chart_free(chart);
    }
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--visuals")) {
    for (int col = 0; col < 8; col++) {
      for (int row = 0; row < 13; row++) {
        WorkbookVisual v = workbook_visual(book, 0, row, col);
        if (v.icon_set) printf("%c%d %s %d\n", 'A' + col, row + 1, v.icon_set, v.icon);
        if (v.bar_color) printf("%c%d %08x %.4g %.4g\n", 'A' + col, row + 1,
                                v.bar_color, v.bar_start, v.bar_end);
      }
    }
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--ratings")) {
    for (int i = 0; i < 3; i++) {
      WorkbookVisual v = workbook_visual(book, 0, i, 0);
      printf("%s %d %d %08x\n", v.icon_set ? v.icon_set : "-", v.icon, v.hide_value, v.fill);
    }
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--stars")) {
    for (int i = 0; i < 3; i++) {
      WorkbookVisual v = workbook_visual(book, 0, i, 0);
      assert(v.icon_set && !strcmp(v.icon_set, "3Stars") && v.icon == (i + 2) % 3);
    }
    assert(workbook_set_cell(book, 0, 2, 0, "20", 2));
    assert(workbook_visual(book, 0, 2, 0).icon == 2);
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--waterfall")) {
    assert(workbook_object_count(book, 0) == 1);
    WorkbookChart *chart = workbook_chart(book, workbook_object(book, 0, 0));
    assert(chart && chart->count == 1 && chart->plots[0].kind == CHART_WATERFALL);
    assert(chart->plots[0].count == 1);
    WorkbookSeries *series = chart->plots[0].series;
    assert(series->values && strstr(series->values, "$A$1:$A$3"));
    assert(series->labels && strstr(series->labels, "$B$1:$B$3"));
    workbook_chart_free(chart);
    size_t size;
    assert(!workbook_save(book, WORKBOOK_ODS, &size));
    assert(!workbook_save(book, WORKBOOK_GNUMERIC, &size));
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--omissions")) {
    workbook_import_omissions(book, show_omission, stdout);
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--refuse-chart-exports")) {
    WorkbookFormat formats[] = {WORKBOOK_XLSX, WORKBOOK_ODS, WORKBOOK_GNUMERIC};
    for (int i = 0; i < 3; i++) {
      bytes = workbook_save(book, formats[i], &length);
      assert(!bytes && !length);
    }
    workbook_free(book);
    return 0;
  }
  if (count == 3 && !strcmp(args[2], "--refuse-gnumeric")) {
    bytes = workbook_save(book, WORKBOOK_GNUMERIC, &length);
    bool refused = !bytes && !length;
    free(bytes);
    workbook_free(book);
    if (refused) puts("refused gnumeric");
    return !refused;
  }
  char *text = print_book(book);
  fputs(text, stdout);
  int failed = 0;
  if (count > 2) {
    bool ods = count > 3 && !strcmp(args[3], "ods");
    /* A .ods file can't say everything, but its cells are the same and saving it once
       more changes nothing. */
    for (int turn = 0; turn <= ods && !failed; turn++) {
      bytes = workbook_save(book, ods ? WORKBOOK_ODS : WORKBOOK_GNUMERIC, &length);
      /* The first copy stays to be looked at. */
      if (!turn && bytes) {
        file = fopen(args[2], "wb");
        failed = !file || fwrite(bytes, 1, length, file) != length;
        if (file && fclose(file)) failed = 1;
      }
      if (!bytes || failed) {
        fprintf(stderr, "not saved\n");
        free(bytes);
        failed = 1;
        break;
      }
      Workbook *again = workbook_open(&host, bytes, length, &problem);
      char *second = again ? print_book(again) : NULL;
      if (!second) {
        fprintf(stderr, "the saved copy doesn't open: %s\n", problem);
        failed = 1;
      } else {
        failed = compare(text, second, ods && !turn);
      }
      free(bytes);
      free(text);
      workbook_free(book);
      text = second;
      book = again;
    }
  }
  free(text);
  workbook_free(book);
  return failed;
}
