/* Runs a file of steps on documents and compares what cells show.
 *
 *   new                     starts an empty document
 *   open NAME               reads a file next to the steps
 *   save gnumeric|ods       saves and reopens, optionally to a named file after a tab
 *   omissions<TAB>names    checks active import warnings
 *   refuse xlsx|gnumeric    checks that an unsafe save returns no bytes
 *   set A1<TAB>=B1+1        types into a cell. The other changes are
 *                           rows|columns AT COUNT, where a negative COUNT deletes,
 *                           rename OLD<TAB>NEW, duplicate NAME<TAB>NEW, drop NAME and
 *                           copy A1:B2<TAB>D4
 *   hide A1:A2              hides the rows of the range
 *   undo                    takes the last change back
 *   A1<TAB>12               compares the text a cell shows
 *   text A1<TAB>=B1+1       compares the text for editing
 *   rule, link, chart, filter and breaks compare what other parts refer to
 *
 * A cell of another sheet is written as Name!A1. */

#include "../store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LINE = 4096, STEPS = 256 };

typedef struct {
  Workbook *book;
  WorkbookStep *steps[STEPS];
  int step_count;
  int32_t sheet;
  WorkbookArea area;
  char folder[1024];
} State;

/* Noon on 15 May 2026. */
static double noon(void *state) {
  (void)state;
  return 46157.5;
}

static const WorkbookHost host = {NULL, noon, NULL, NULL, NULL};

static int32_t sheet_called(const State *state, const char *name, size_t length) {
  for (int32_t at = 0; at < workbook_sheet_count(state->book); at++) {
    const char *own = workbook_sheet_name(state->book, at);
    if (strlen(own) == length && !strncmp(own, name, length)) {
      return at;
    }
  }
  return -1;
}

static const char *read_place(const char *text, int32_t *row, int32_t *column) {
  *row = *column = 0;
  for (; *text >= 'A' && *text <= 'Z'; text++) {
    *column = *column * 26 + *text - 'A' + 1;
  }
  for (; *text >= '0' && *text <= '9'; text++) {
    *row = *row * 10 + *text - '0';
  }
  --*row;
  --*column;
  return *row >= 0 && *column >= 0 ? text : NULL;
}

/* Reads Name!A1:B2 into the state. */
static bool find_area(State *state, const char *text) {
  const char *mark = strrchr(text, '!');
  state->sheet = mark ? sheet_called(state, text, (size_t)(mark - text)) : 0;
  text = read_place(mark ? mark + 1 : text, &state->area.top, &state->area.left);
  state->area.bottom = state->area.top;
  state->area.right = state->area.left;
  if (text && *text == ':') {
    text = read_place(text + 1, &state->area.bottom, &state->area.right);
  }
  return text && !*text && state->sheet >= 0;
}

static void close_book(State *state) {
  while (state->step_count) {
    workbook_step_free(state->book, state->steps[--state->step_count]);
  }
  workbook_free(state->book);
  state->book = NULL;
}

static bool open_file(State *state, const char *name) {
  char path[2048];
  snprintf(path, sizeof path, "%s/%s", state->folder, name);
  FILE *file = fopen(path, "rb");
  if (!file) {
    return false;
  }
  size_t length = 0, room = 1 << 24;
  unsigned char *bytes = malloc(room);
  length = bytes ? fread(bytes, 1, room, file) : 0;
  fclose(file);
  const char *problem = NULL;
  close_book(state);
  state->book = workbook_open(&host, bytes, length, &problem);
  free(bytes);
  if (!state->book) {
    printf("%s: %s\n", name, problem);
  }
  return state->book != NULL;
}

static bool save_file(State *state, const char *format, const char *name) {
  size_t length = 0;
  unsigned char *bytes = workbook_save(
      state->book, !strcmp(format, "ods") ? WORKBOOK_ODS : WORKBOOK_GNUMERIC, &length);
  if (bytes && name) {
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", state->folder, name);
    FILE *file = strchr(name, '/') ? NULL : fopen(path, "wb");
    bool written = file && fwrite(bytes, 1, length, file) == length;
    free(bytes);
    return file && !fclose(file) && written && open_file(state, name);
  }
  close_book(state);
  state->book = bytes ? workbook_open(&host, bytes, length, NULL) : NULL;
  free(bytes);
  return state->book != NULL;
}

static bool change(State *state, const char *command, const char *left,
                   const char *right) {
  Workbook *book = state->book;
  if (state->step_count == STEPS) {
    return false;
  }
  state->steps[state->step_count++] = workbook_snapshot(book);
  if (!strcmp(command, "hide")) {
    return find_area(state, left) &&
           workbook_hide(book, state->sheet, true, state->area.top, state->area.bottom,
                         true);
  }
  if (!strcmp(command, "set")) {
    return find_area(state, left) &&
           workbook_set_cell(book, state->sheet, state->area.top, state->area.left,
                             right, strlen(right));
  }
  if (!strcmp(command, "rows") || !strcmp(command, "columns")) {
    bool rows = *command == 'r';
    char *end = NULL;
    int32_t at = (int32_t)strtol(left, &end, 10) - 1, count = (int32_t)atoi(end);
    return count > 0 ? workbook_insert(book, 0, rows, at, count)
                     : workbook_delete(book, 0, rows, at, -count);
  }
  if (!strcmp(command, "copy") && find_area(state, left)) {
    WorkbookClip *clip = workbook_copy(book, state->sheet, &state->area);
    bool good =
        clip && find_area(state, right) &&
        workbook_paste(book, state->sheet, state->area.top, state->area.left, clip);
    workbook_clip_free(clip);
    return good;
  }
  int32_t sheet = sheet_called(state, left, strlen(left));
  return sheet >= 0 &&
         (!strcmp(command, "rename") ? workbook_rename_sheet(book, sheet, right)
          : !strcmp(command, "duplicate")
              ? workbook_duplicate_sheet(book, sheet, right)
              : !strcmp(command, "drop") && workbook_delete_sheet(book, sheet));
}

static bool undo(State *state) {
  if (!state->step_count) {
    return false;
  }
  WorkbookStep *step = state->steps[--state->step_count];
  bool good = workbook_restore(state->book, step);
  workbook_step_free(state->book, step);
  return good;
}

static bool compare(State *state, const char *place, const char *wanted, bool typed) {
  size_t length = 0;
  if (!find_area(state, place)) {
    return false;
  }
  const char *shown =
      typed ? workbook_cell_text(state->book, state->sheet, state->area.top,
                                 state->area.left, &length)
            : workbook_cell_display(state->book, state->sheet, state->area.top,
                                    state->area.left, &length);
  bool good = length == strlen(wanted) && !strncmp(shown, wanted, length);
  if (!good) {
    printf("%s shows %.*s, not %s\n", place, (int)length, shown, wanted);
  }
  return good;
}

/* Appends what stands between START and END in TEXT each time, after a space. */
static void gather(char *out, size_t size, const char *text, const char *start,
                   const char *end) {
  while (text && (text = strstr(text, start))) {
    text += strlen(start);
    const char *stop = strstr(text, end);
    if (!stop) {
      return;
    }
    size_t used = strlen(out);
    snprintf(out + used, size - used, "%s%.*s", used ? " " : "", (int)(stop - text),
             text);
    text = stop;
  }
}

/* What the elements at a cell or of a sheet refer to:
 *
 *   rule CELL     the first formula of its condition or check, as this cell sees it
 *   link CELL     where its link in the document leads
 *   chart SHEET   the names, labels and values of its first chart
 *   filter SHEET  the areas of its filters
 *   breaks SHEET  the places of its page breaks */
static bool refers(State *state, const char *kind, const char *place,
                   const char *wanted) {
  Workbook *book = state->book;
  char found[LINE] = "";
  if (!strcmp(kind, "rule") || !strcmp(kind, "link")) {
    if (!find_area(state, place)) {
      return false;
    }
    const WorkbookLook *look =
        workbook_look(book, state->sheet, state->area.top, state->area.left);
    if (*kind == 'l') {
      gather(found, sizeof found, look->rules, "target=\"", "\"");
    } else {
      char text[LINE] = "=";
      size_t used = 1;
      gather(text + 1, sizeof text - 1, look->rules, "<gnm:Expression0>", "<");
      for (const char *at = text + 1; *at; at++) {
        bool more = !strncmp(at, "&gt;", 4), less = !strncmp(at, "&lt;", 4);
        text[used++] = more ? '>' : less ? '<' : *at;
        at += more || less ? 3 : 0;
      }
      text[used] = 0;
      FormulaTree *tree = formula_parse(text, used);
      FormulaText out;
      memset(&out, 0, sizeof out);
      out.arena = &book->arena;
      if (tree) {
        formula_wrap(tree, state->area.top, state->area.left, 1048576, 16384, &out);
        snprintf(found, sizeof found, "%.*s", (int)out.length - 1, out.text + 1);
      }
      formula_tree_free(tree);
    }
  } else {
    int32_t at = sheet_called(state, place, strlen(place));
    if (at < 0) {
      return false;
    }
    if (!strcmp(kind, "chart")) {
      for (int32_t i = 0; i < workbook_object_count(book, at) && !*found; i++) {
        const WorkbookObject *object = workbook_object(book, at, i);
        if (object->kind == WORKBOOK_CHART) {
          gather(found, sizeof found, object->element, "GnmGODataVector\">", "<");
        }
      }
    } else {
      const char *start = *kind == 'f' ? "Area=\"" : " pos=\"";
      gather(found, sizeof found, book->sheets[at]->before, start, "\"");
      gather(found, sizeof found, book->sheets[at]->after, start, "\"");
    }
  }
  if (strcmp(found, wanted)) {
    printf("%s %s is %s\n", kind, place, found);
    return false;
  }
  return true;
}

static void collect_function(void *state, const char *name, size_t length) {
  char *list = state;
  size_t used = strlen(list);
  if (used + length + 2 >= LINE) {
    return;
  }
  if (used) {
    list[used++] = ' ';
  }
  memcpy(list + used, name, length);
  list[used + length] = 0;
}

static bool run_step(State *state, char *line) {
  char *value = strchr(line, '\t');
  if (value) {
    *value++ = 0;
  }
  char *space = strchr(line, ' ');
  if (space) {
    *space++ = 0;
  }
  if (!strcmp(line, "new")) {
    close_book(state);
    state->book = workbook_create(&host);
    return state->book != NULL;
  }
  if (!strcmp(line, "open") && space) {
    return open_file(state, space);
  }
  if (!state->book) {
    return false;
  }
  if (!strcmp(line, "omissions")) {
    char list[LINE] = "";
    workbook_import_omissions(state->book, collect_function, list);
    return !strcmp(list, value ? value : "");
  }
  if (!strcmp(line, "unsupported")) {
    char list[LINE] = "";
    return workbook_unsupported_functions(state->book, collect_function, list) &&
           !strcmp(list, value ? value : "");
  }
  if (!strcmp(line, "undo")) {
    return undo(state);
  }
  if (!space) {
    return value && compare(state, line, value, false);
  }
  if (value && strstr(" rule link chart filter breaks ", line)) {
    return refers(state, line, space, value);
  }
  if (!strcmp(line, "text")) {
    return value && compare(state, space, value, true);
  }
  if (!strcmp(line, "refuse") && (!strcmp(space, "xlsx") || !strcmp(space, "gnumeric"))) {
    size_t length = 0;
    WorkbookFormat kind = !strcmp(space, "xlsx") ? WORKBOOK_XLSX : WORKBOOK_GNUMERIC;
    unsigned char *bytes = workbook_save(state->book, kind, &length);
    bool refused = !bytes && !length;
    free(bytes);
    return refused;
  }
  return !strcmp(line, "save") ? save_file(state, space, value)
                               : change(state, line, space, value ? value : "");
}

int main(int count, char **args) {
  int failed = 0;
  for (int at = 1; at < count; at++) {
    State state;
    memset(&state, 0, sizeof state);
    const char *slash = strrchr(args[at], '/');
    snprintf(state.folder, sizeof state.folder, "%.*s",
             slash ? (int)(slash - args[at]) : 1, slash ? args[at] : ".");
    FILE *file = fopen(args[at], "r");
    char line[LINE], shown[LINE];
    int number = 0, good = 0, total = 0;
    while (file && fgets(line, sizeof line, file)) {
      number++;
      line[strcspn(line, "\n")] = 0;
      if (!*line || *line == '#') {
        continue;
      }
      memcpy(shown, line, sizeof shown);
      total++;
      if (run_step(&state, line)) {
        good++;
      } else {
        printf("%s:%d: %s\n", args[at], number, shown);
      }
    }
    if (file) {
      fclose(file);
    }
    close_book(&state);
    printf("%s: %d of %d\n", args[at], good, total);
    failed += good != total || !total;
  }
  return failed != 0;
}
